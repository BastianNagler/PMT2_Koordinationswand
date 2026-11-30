#include <Arduino.h>
#include <WiFi.h>
#include <Wire.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <esp_task_wdt.h>
#include <LittleFS.h>
#include <cstdint>

#include "GameLogic.h"
#include "SensorState.h"
#include "config.h"
#include "leds.h"
#include "ioExpander.h"
#include "heartbeat.h"
#include "WebInterface.h"
#include "WebLog.h"

/** Global lock-free atomic sensor state container shared across tasks. */
SensorState sensorState;

/** Hardware LED driver controlling parallel WS2812B channels. */
LED_Driver leds;

/** Heartbeat controller managing the visual status LED. */
HeartbeatLED heartbeat;

/** Core game state machine engine. */
GameLogic gameInstance(sensorState, leds);

static void inputTask(void* pvParameters);
static void gameTask(void* pvParameters);
static void webTask(void* pvParameters);
static void ledTask(void* pvParameters);
static void heartbeatTask(void* pvParameters);

static const char* resetReasonToStr(const esp_reset_reason_t reason) {
    switch (reason) {
        case ESP_RST_POWERON:  return "POWERON";
        case ESP_RST_SW:       return "SW_RESET";
        case ESP_RST_PANIC:    return "PANIC";
        case ESP_RST_INT_WDT:  return "INT_WDT";
        case ESP_RST_TASK_WDT: return "TASK_WDT";
        case ESP_RST_WDT:      return "OTHER_WDT";
        case ESP_RST_BROWNOUT: return "BROWNOUT";
        case ESP_RST_USB:      return "USB";
        default:               return "OTHER";
    }
}

static const char* gameStateToStr(const GameState state) {
    switch (state) {
        case IDLE:        return "IDLE";
        case START_ANIM:  return "START_ANIM";
        case PLAYING:     return "PLAYING";
        case RIPPLE_ANIM: return "RIPPLE_ANIM";
        case GAME_OVER:   return "GAME_OVER";
        case COOLDOWN:    return "COOLDOWN";
        default:          return "UNKNOWN";
    }
}

/**
 * Panic handler invoked on unrecoverable CPU fault to illuminate red status indication.
 *
 * @param[in] info System panic metadata structure.
 * @param[in] arg Optional context argument.
 */
static void custom_panic_handler(arduino_panic_info_t* const info, void* const arg) {
    ws2812Write(HEARTBEAT_LED_PIN, 0xFF0000);
}

void setup() {
    delay(500);
    Serial.setTxBufferSize(1024);
    Serial.begin(115200);

    const esp_reset_reason_t resetReason = esp_reset_reason();
    WebLog.printf("[SETUP] Booting cWall ESP32-S3 | Reset=%s (%d) | CPU=%u MHz | Heap=%u/%u B | PSRAM=%u/%u B\n",
                  resetReasonToStr(resetReason), static_cast<int>(resetReason),
                  ESP.getCpuFreqMHz(), ESP.getFreeHeap(), ESP.getHeapSize(),
                  ESP.getFreePsram(), ESP.getPsramSize());
    WebLog.printf("[SETUP] Pins: I2C(SDA=%u, SCL=%u, %lu Hz, RST=%u) IRQ=[%u,%u] S16=%u\n",
                  I2C_SDA_PIN, I2C_SCL_PIN, static_cast<unsigned long>(I2C_FREQ_HZ), IO_EXPANDER_RESET_PIN,
                  IO_EXPANDER_IRQ_PINS[0], IO_EXPANDER_IRQ_PINS[1], SENSOR_16_OVERRIDE_PIN);

    if (!LittleFS.begin(true)) {
        WebLog.print("[ERROR] LittleFS mounting failed at boot\n");
    } else {
        WebLog.print("[SETUP] LittleFS mounted successfully\n");
    }

    recoverI2CBus(I2C_SDA_PIN, I2C_SCL_PIN);

    Wire.begin(I2C_SDA_PIN, I2C_SCL_PIN, I2C_FREQ_HZ);
    Wire.setTimeOut(100);

    set_arduino_panic_handler(custom_panic_handler, nullptr);

    // const esp_task_wdt_config_t twdtConfig = {
    //     .timeout_ms = 5000,
    //     .idle_core_mask = (1 << portNUM_PROCESSORS) - 1,
    //     .trigger_panic = true,
    // };
    // esp_err_t wdtInitErr = esp_task_wdt_reconfigure(&twdtConfig);
    // if (wdtInitErr == ESP_ERR_INVALID_STATE) {
    //     wdtInitErr = esp_task_wdt_init(&twdtConfig);
    // }
    // if (wdtInitErr != ESP_OK) {
    //     WebLog.printf("[ERROR] TWDT initialization failed (0x%X)\n", wdtInitErr);
    // }

    BaseType_t ret;

    ret = xTaskCreatePinnedToCore(inputTask, "Input Task", 4096, nullptr, 4, nullptr, 1);
    if (ret != pdPASS) {
        WebLog.printf("[ERROR] Failed to create Input Task (err: %d)\n", ret);
    }

    ret = xTaskCreatePinnedToCore(gameTask, "Game Task", 4096, nullptr, 3, nullptr, 1);
    if (ret != pdPASS) {
        WebLog.printf("[ERROR] Failed to create Game Task (err: %d)\n", ret);
    }

    ret = xTaskCreatePinnedToCore(ledTask, "LED Task", 4096, nullptr, 2, nullptr, 1);
    if (ret != pdPASS) {
        WebLog.printf("[ERROR] Failed to create LED Task (err: %d)\n", ret);
    }

    ret = xTaskCreatePinnedToCore(heartbeatTask, "Heartbeat Task", 2048, nullptr, 1, nullptr, 1);
    if (ret != pdPASS) {
        WebLog.printf("[ERROR] Failed to create Heartbeat Task (err: %d)\n", ret);
    }

    ret = xTaskCreatePinnedToCore(webTask, "Web Task", 8192, nullptr, 1, nullptr, 0);
    if (ret != pdPASS) {
        WebLog.printf("[ERROR] Failed to create Web Task (err: %d)\n", ret);
    }

    WebLog.print("[SETUP] Initialization completed, all tasks dispatched\n");
}

/**
 * High-priority input polling task scanning I/O expanders and discrete inputs.
 */
static void inputTask(void* pvParameters) {
    WebLog.print("[TASK] Input Task running on Core 1\n");
    static IO_Expander expanders(NUM_IO_EXPANDER, IO_EXPANDER_ADDRESSES, IO_EXPANDER_IRQ_PINS);

    if (!expanders.init()) {
        heartbeat.setError();
    }

    // Hardware errata workaround: PCB trace for sensor box 16 routed directly to discrete GPIO
    pinMode(SENSOR_16_OVERRIDE_PIN, INPUT);

    const esp_err_t wdtErr = esp_task_wdt_add(nullptr);
    if (wdtErr != ESP_OK) {
        WebLog.printf("[WDT] [INFO] Input Task TWDT not active (0x%X)\n", wdtErr);
    }

    bool lastSensor16 = false;

    while (true) {
        if (!expanders.read(sensorState, NUM_FIELDS)) {
            WebLog.print("[ERROR] IO-Expander read fault, initiating bus recovery\n");
            if (expanders.resetAndReinit()) {
                WebLog.print("[IO-EXPANDER] Expanders reset and re-initialized\n");
            } else {
                WebLog.print("[ERROR] Failed to restore expanders after reset\n");
                heartbeat.setError();
            }
        }

        // Apply hardware errata reading for sensor 16
        if (NUM_FIELDS >= 17) {
            const bool s16Pressed = (digitalRead(SENSOR_16_OVERRIDE_PIN) == HIGH);
            if (s16Pressed != lastSensor16) {
                WebLog.printf("[INPUT] Box 16 Override (GPIO %u) -> %s\n",
                              SENSOR_16_OVERRIDE_PIN, s16Pressed ? "PRESSED" : "RELEASED");
                lastSensor16 = s16Pressed;
            }
            sensorState.setPressed(16, s16Pressed);
        }

        esp_task_wdt_reset();
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

/**
 * Core game task calculating transitions and animations at 100 Hz.
 */
static void gameTask(void* pvParameters) {
    WebLog.print("[TASK] Game Task running on Core 1 \n");
    const esp_err_t wdtErr = esp_task_wdt_add(nullptr);
    if (wdtErr != ESP_OK) {
        WebLog.printf("[WDT] [INFO] Game Task TWDT not active (0x%X)\n", wdtErr);
    }

    gameInstance.init();

    while (true) {
        gameInstance.run(millis());

        esp_task_wdt_reset();
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

/**
 * Networking task hosting the SoftAP web server and WebSocket broadcaster.
 */
static void webTask(void* pvParameters) {
    WebLog.print("[TASK] Web Task running on Core 0\n");
    const esp_err_t wdtErr = esp_task_wdt_add(nullptr);
    if (wdtErr != ESP_OK) {
        WebLog.printf("[WDT] [INFO] Web Task TWDT not active (0x%X)\n", wdtErr);
    }

    static GameState lastGameState = IDLE;
    static uint8_t lastScoreP1 = 0;
    static uint8_t lastScoreP2 = 0;

    initWebInterface();

    while (true) {
        const GameState currentState = gameInstance.getGameState();
        const GameMode currentMode = gameInstance.getGameMode();
        const uint8_t scoreP1 = gameInstance.getScoreP1();
        const uint8_t scoreP2 = gameInstance.getScoreP2();

        cleanupWebInterface();
        gameInstance.flushHighscores();

        if (currentState != lastGameState) {
            if (currentState == PLAYING && lastGameState != RIPPLE_ANIM) {
                notifyGameStart((currentMode == SINGLE_PLAYER) ? "single" : "multi");
                lastScoreP1 = 0;
                lastScoreP2 = 0;
            } else if (currentState == GAME_OVER || currentState == COOLDOWN) {
                notifyGameOver();
            }
            lastGameState = currentState;
        }

        if (currentState == PLAYING) {
            if (scoreP1 != lastScoreP1 || scoreP2 != lastScoreP2) {
                updateScore(scoreP1, scoreP2);
                lastScoreP1 = scoreP1;
                lastScoreP2 = scoreP2;
            }
        }

        esp_task_wdt_reset();
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

/**
 * High-priority display task rendering the frame buffer to physical WS2812 strips.
 */
static void ledTask(void* pvParameters) {
    WebLog.print("[TASK] LED Task running on Core 1\n");
    const esp_err_t wdtErr = esp_task_wdt_add(nullptr);
    if (wdtErr != ESP_OK) {
        WebLog.printf("[WDT] [INFO] LED Task TWDT not active (0x%X)\n", wdtErr);
    }

    leds.init();

    while (true) {
        leds.show();

        esp_task_wdt_reset();
        vTaskDelay(pdMS_TO_TICKS(16));
    }
}

/**
 * Low-priority task driving the heartbeat status LED.
 */
static void heartbeatTask(void* pvParameters) {
    WebLog.print("[TASK] Heartbeat Task running on Core 1\n");
    const esp_err_t wdtErr = esp_task_wdt_add(nullptr);
    if (wdtErr != ESP_OK) {
        WebLog.printf("[WDT] [INFO] Heartbeat Task TWDT not active (0x%X)\n", wdtErr);
    }

    while (true) {
        heartbeat.update();
        esp_task_wdt_reset();
        vTaskDelay(pdMS_TO_TICKS(30));
    }
}

void loop() {
    vTaskDelay(pdMS_TO_TICKS(5000));
    uint32_t activeMask = 0;
    for (uint8_t i = 0; i < NUM_FIELDS && i < 32; ++i) {
        if (sensorState.isPressed(i)) {
            activeMask |= (1UL << i);
        }
    }
    WebLog.printf("[SYSTEM] State=%s | Sensors=0x%08lX | Err=%u | Heap=%u B (min=%u B) | AP Stations=%u\n",
                  gameStateToStr(gameInstance.getGameState()),
                  static_cast<unsigned long>(activeMask),
                  heartbeat.getError() ? 1U : 0U,
                  ESP.getFreeHeap(), ESP.getMinFreeHeap(),
                  WiFi.softAPgetStationNum());
}
