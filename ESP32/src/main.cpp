#include <Arduino.h>
#include <WiFi.h>
#include <Wire.h>
#include <esp_system.h>
#include <esp_task_wdt.h>
#include <LittleFS.h>
#include <cstdint>

#include "config.h"
#include "drivers/HeartbeatLed.h"
#include "drivers/IoExpander.h"
#include "drivers/LedDriver.h"
#include "game/GameLogic.h"
#include "game/SensorState.h"
#include "web/WebInterface.h"
#include "web/WebLog.h"

#ifndef CWALL_ENABLE_TWDT
#define CWALL_ENABLE_TWDT 1
#endif

/** Global lock-free atomic sensor state container shared across tasks. */
SensorState sensorState;

/** Hardware LED driver controlling parallel WS2812B channels. */
LedDriver leds;

/** Heartbeat controller managing the visual status LED. */
HeartbeatLed heartbeat;

/** Core game state machine engine. */
GameLogic gameInstance(sensorState, leds);

static StaticSemaphore_t inputReadySemBuf;
static SemaphoreHandle_t inputReadySem = nullptr;

static void inputTask(void *pvParameters);
static void gameTask(void *pvParameters);
static void webTask(void *pvParameters);
static void ledTask(void *pvParameters);
static void heartbeatTask(void *pvParameters);

static const char *resetReasonToStr(const esp_reset_reason_t reason)
{
    switch (reason)
    {
    case ESP_RST_POWERON:
        return "POWERON";
    case ESP_RST_SW:
        return "SW_RESET";
    case ESP_RST_PANIC:
        return "PANIC";
    case ESP_RST_INT_WDT:
        return "INT_WDT";
    case ESP_RST_TASK_WDT:
        return "TASK_WDT";
    case ESP_RST_WDT:
        return "OTHER_WDT";
    case ESP_RST_BROWNOUT:
        return "BROWNOUT";
    case ESP_RST_USB:
        return "USB";
    default:
        return "OTHER";
    }
}

static const char *gameStateToStr(const GameState state)
{
    switch (state)
    {
    case IDLE:
        return "IDLE";
    case START_ANIM:
        return "START_ANIM";
    case PLAYING:
        return "PLAYING";
    case GAME_OVER:
        return "GAME_OVER";
    case COOLDOWN:
        return "COOLDOWN";
    default:
        return "UNKNOWN";
    }
}

void setup()
{
    // Hold SN74AHCT125N level-shifter outputs High-Z (~OE is active-low) until LedDriver::init()
    pinMode(LED_DATA_EN_PIN, OUTPUT);
    digitalWrite(LED_DATA_EN_PIN, HIGH);

    delay(500);
    Serial.setTxBufferSize(4096);
    // HWCDC.cpp underflows tries-- when timeout is 0
    Serial.setTxTimeoutMs(1);
    Serial.begin(115200);
    WebLog.init();

    const esp_reset_reason_t resetReason = esp_reset_reason();
    WebLog.printf("[SETUP] Booting cWall ESP32-S3 | Reset=%s (%d) | CPU=%u MHz | Heap=%u/%u B | PSRAM=%u/%u B\n",
                  resetReasonToStr(resetReason), static_cast<int>(resetReason),
                  ESP.getCpuFreqMHz(), ESP.getFreeHeap(), ESP.getHeapSize(),
                  ESP.getFreePsram(), ESP.getPsramSize());
    WebLog.printf("[SETUP] Pins: I2C(SDA=%u, SCL=%u, %lu Hz, RST=%u) IRQ=[%u,%u]\n",
                  I2C_SDA_PIN, I2C_SCL_PIN, static_cast<unsigned long>(I2C_FREQ_HZ), IO_EXPANDER_RESET_PIN,
                  IO_EXPANDER_IRQ_PINS[0], IO_EXPANDER_IRQ_PINS[1]);

    if (!LittleFS.begin(true))
    {
        WebLog.print("[ERROR] LittleFS mounting failed at boot\n");
    }
    else
    {
        WebLog.print("[SETUP] LittleFS mounted successfully\n");
    }

    recoverI2CBus(I2C_SDA_PIN, I2C_SCL_PIN);

    Wire.begin(I2C_SDA_PIN, I2C_SCL_PIN, I2C_FREQ_HZ);
    Wire.setTimeOut(100);

#if CWALL_ENABLE_TWDT
    const esp_task_wdt_config_t twdtConfig = {
        .timeout_ms = 5000,
        .idle_core_mask = (1U << portNUM_PROCESSORS) - 1U,
        .trigger_panic = true,
    };
    esp_err_t wdtInitErr = esp_task_wdt_reconfigure(&twdtConfig);
    if (wdtInitErr == ESP_ERR_INVALID_STATE)
    {
        wdtInitErr = esp_task_wdt_init(&twdtConfig);
    }
    if (wdtInitErr != ESP_OK)
    {
        WebLog.printf("[ERROR] TWDT initialization failed (0x%X)\n", wdtInitErr);
    }
#else
    const esp_err_t wdtDeinitErr = esp_task_wdt_deinit();
    if (wdtDeinitErr != ESP_OK && wdtDeinitErr != ESP_ERR_INVALID_STATE)
    {
        WebLog.printf("[WDT] TWDT deinit returned 0x%X\n", wdtDeinitErr);
    }
    else
    {
        WebLog.print("[WDT] TWDT disabled for debug build\n");
    }
#endif

    inputReadySem = xSemaphoreCreateBinaryStatic(&inputReadySemBuf);

    BaseType_t ret;

    ret = xTaskCreatePinnedToCore(inputTask, "Input Task", 4096, nullptr, 4, nullptr, 1);
    if (ret != pdPASS)
    {
        WebLog.printf("[ERROR] Failed to create Input Task (err: %d)\n", ret);
    }

    ret = xTaskCreatePinnedToCore(gameTask, "Game Task", 4096, nullptr, 3, nullptr, 1);
    if (ret != pdPASS)
    {
        WebLog.printf("[ERROR] Failed to create Game Task (err: %d)\n", ret);
    }

    ret = xTaskCreatePinnedToCore(ledTask, "LED Task", 4096, nullptr, 2, nullptr, 1);
    if (ret != pdPASS)
    {
        WebLog.printf("[ERROR] Failed to create LED Task (err: %d)\n", ret);
    }

    ret = xTaskCreatePinnedToCore(heartbeatTask, "Heartbeat Task", 2048, nullptr, 1, nullptr, 1);
    if (ret != pdPASS)
    {
        WebLog.printf("[ERROR] Failed to create Heartbeat Task (err: %d)\n", ret);
    }

    ret = xTaskCreatePinnedToCore(webTask, "Web Task", 8192, nullptr, 1, nullptr, 0);
    if (ret != pdPASS)
    {
        WebLog.printf("[ERROR] Failed to create Web Task (err: %d)\n", ret);
    }

    WebLog.print("[SETUP] Initialization completed, all tasks dispatched\n");
}

/**
 * High-priority input polling task scanning I/O expanders and discrete inputs.
 */
static void inputTask(void *pvParameters)
{
    WebLog.print("[TASK] Input Task running on Core 1\n");
    static IoExpander expanders(NUM_IO_EXPANDER, IO_EXPANDER_ADDRESSES, IO_EXPANDER_IRQ_PINS);

    if (!expanders.init(sensorState, NUM_FIELDS))
    {
        heartbeat.setError();
    }
    if (inputReadySem != nullptr)
    {
        xSemaphoreGive(inputReadySem);
    }

#if CWALL_ENABLE_TWDT
    const esp_err_t wdtErr = esp_task_wdt_add(nullptr);
    if (wdtErr != ESP_OK)
    {
        WebLog.printf("[WDT] [INFO] Input Task TWDT not active (0x%X)\n", wdtErr);
    }
#endif

    while (true)
    {
        if (!expanders.read(sensorState, NUM_FIELDS))
        {
            WebLog.print("[ERROR] IO-Expander read fault, initiating bus recovery\n");
            if (expanders.resetAndReinit())
            {
                WebLog.print("[IO-EXPANDER] Expanders reset and re-initialized\n");
                heartbeat.clearError();
            }
            else
            {
                WebLog.print("[ERROR] Failed to restore expanders after reset\n");
                heartbeat.setError();
            }
        }
        else if (heartbeat.getError() && expanders.areAllInitialized())
        {
            heartbeat.clearError();
        }

#if CWALL_ENABLE_TWDT
        esp_task_wdt_reset();
#endif
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

/**
 * Core game task calculating transitions and animations at 100 Hz.
 */
static void gameTask(void *pvParameters)
{
    WebLog.print("[TASK] Game Task running on Core 1\n");
    if (inputReadySem != nullptr)
    {
        xSemaphoreTake(inputReadySem, pdMS_TO_TICKS(500));
    }
    gameInstance.init();

#if CWALL_ENABLE_TWDT
    const esp_err_t wdtErr = esp_task_wdt_add(nullptr);
    if (wdtErr != ESP_OK)
    {
        WebLog.printf("[WDT] [INFO] Game Task TWDT not active (0x%X)\n", wdtErr);
    }
#endif

    while (true)
    {
        gameInstance.run(millis());

#if CWALL_ENABLE_TWDT
        esp_task_wdt_reset();
#endif
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

/**
 * Networking task hosting the SoftAP web server and WebSocket broadcaster.
 */
static void webTask(void *pvParameters)
{
    WebLog.print("[TASK] Web Task running on Core 0\n");
    static WebInterface webInterface(gameInstance, sensorState, leds, heartbeat, WebLog);
    webInterface.init();

#if CWALL_ENABLE_TWDT
    const esp_err_t wdtErr = esp_task_wdt_add(nullptr);
    if (wdtErr != ESP_OK)
    {
        WebLog.printf("[WDT] [INFO] Web Task TWDT not active (0x%X)\n", wdtErr);
    }
#endif

    while (true)
    {
        webInterface.update();

#if CWALL_ENABLE_TWDT
        esp_task_wdt_reset();
#endif
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

/**
 * High-priority display task rendering the frame buffer to physical WS2812 strips.
 */
static void ledTask(void *pvParameters)
{
    WebLog.print("[TASK] LED Task running on Core 1\n");
    leds.init();

#if CWALL_ENABLE_TWDT
    const esp_err_t wdtErr = esp_task_wdt_add(nullptr);
    if (wdtErr != ESP_OK)
    {
        WebLog.printf("[WDT] [INFO] LED Task TWDT not active (0x%X)\n", wdtErr);
    }
#endif

    while (true)
    {
        leds.show();

#if CWALL_ENABLE_TWDT
        esp_task_wdt_reset();
#endif
        vTaskDelay(pdMS_TO_TICKS(16));
    }
}

/**
 * Low-priority task driving the heartbeat status LED.
 */
static void heartbeatTask(void *pvParameters)
{
    WebLog.print("[TASK] Heartbeat Task running on Core 1\n");

#if CWALL_ENABLE_TWDT
    const esp_err_t wdtErr = esp_task_wdt_add(nullptr);
    if (wdtErr != ESP_OK)
    {
        WebLog.printf("[WDT] [INFO] Heartbeat Task TWDT not active (0x%X)\n", wdtErr);
    }
#endif

    while (true)
    {
        heartbeat.update();
#if CWALL_ENABLE_TWDT
        esp_task_wdt_reset();
#endif
        vTaskDelay(pdMS_TO_TICKS(30));
    }
}

void loop()
{
    vTaskDelay(pdMS_TO_TICKS(5000));
    uint32_t activeMask = 0;
    for (uint8_t i = 0; i < NUM_FIELDS && i < 32; ++i)
    {
        if (sensorState.isPressed(i))
        {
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
