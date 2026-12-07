#pragma once

#include <array>
#include <cstdint>
#include <cstddef>

/**
 * @file config.h
 * @brief Global hardware and software configuration constants for cWall.
 */

// ============================================================================
// Software & Grid Dimensions
// ============================================================================

/** Number of rows in the physical game grid (maximum supported is 4). */
inline constexpr uint8_t NUM_ROWS = 4;

/** Number of columns in the physical game grid. */
inline constexpr uint8_t NUM_COLUMNS = 8;

/** Total number of sensor/LED boxes on the wall. */
inline constexpr uint8_t NUM_FIELDS = NUM_ROWS * NUM_COLUMNS;

/** Minimum configurable LED brightness level (~10%). */
inline constexpr uint8_t MIN_BRIGHTNESS = 25;

/** Maximum LED brightness level (0-255). */
inline constexpr uint8_t MAX_BRIGHTNESS = 255;

/** Number of WS2812B LEDs inside each individual sensor box. */
inline constexpr uint8_t NUM_LEDS_PER_FIELD = 16;

/** Total number of LEDs across all boxes. */
inline constexpr uint16_t NUM_LEDS = NUM_FIELDS * NUM_LEDS_PER_FIELD;

/** Number of MCP23018 I/O expanders mounted on the main controller PCB. */
inline constexpr uint8_t NUM_IO_EXPANDER = 2;

/** Number of digital input channels handled by each MCP23018 expander. */
inline constexpr uint8_t NUM_IO_PER_EXPANDER = 16;

// ============================================================================
// Hardware Pinout Configuration (ESP32-S3)
// ============================================================================

/** GPIO pin driving LED data line for row 0. */
inline constexpr uint8_t LED_DRIVER_0_PIN = 48;

/** GPIO pin driving LED data line for row 1. */
inline constexpr uint8_t LED_DRIVER_1_PIN = 41;

/** GPIO pin driving LED data line for row 2. */
inline constexpr uint8_t LED_DRIVER_2_PIN = 40;

/** GPIO pin driving LED data line for row 3. */
inline constexpr uint8_t LED_DRIVER_3_PIN = 39;

/** GPIO pin for the level-shifter output enable line. */
inline constexpr uint8_t LED_DATA_EN_PIN = 2;

/** GPIO pin connected to the onboard WS2812 RGB heartbeat / status LED. */
inline constexpr uint8_t HEARTBEAT_LED_PIN = 42;

/** When true, automatically starts a single-player match after `AUTO_START_INTERVAL_MS` of wait time. */
inline constexpr bool AUTO_START_GAME = false;

/** Wait duration in milliseconds between matches when `AUTO_START_GAME` is `true`. */
inline constexpr uint32_t AUTO_START_INTERVAL_MS = 60000;

/** GPIO pin for I2C SCL clock line. */
inline constexpr uint8_t I2C_SCL_PIN = 9;

/** GPIO pin for I2C SDA data line. */
inline constexpr uint8_t I2C_SDA_PIN = 8;

/** I2C bus clock speed in Hertz. */
inline constexpr uint32_t I2C_FREQ_HZ = 400000;

/** Hardware reset GPIO pin for both MCP23018 expanders. */
inline constexpr uint8_t IO_EXPANDER_RESET_PIN = 12;

/** Enables the PCB trace errata bypass routing sensor box 16 to a discrete GPIO (`false` once PCB is fixed). */
inline constexpr bool ENABLE_SENSOR_16_ERRATA = true;

/** Logical field index routed to a discrete GPIO due to PCB trace errata. */
inline constexpr uint8_t SENSOR_16_OVERRIDE_FIELD = 16;

/** Hardware errata bypass pin for sensor box 16. */
inline constexpr uint8_t SENSOR_16_OVERRIDE_PIN = 18;

/** I2C bus addresses for each MCP23018 expander. */
inline constexpr uint8_t IO_EXPANDER_ADDRESSES[NUM_IO_EXPANDER] = {0x20, 0x21};

/** Interrupt GPIO input pins connected to the open-drain interrupt lines of each MCP23018. */
inline constexpr uint8_t IO_EXPANDER_IRQ_PINS[NUM_IO_EXPANDER] = {10, 14};

// ============================================================================
// Game Rules & Animation Timings
// ============================================================================

/** Standard match duration in milliseconds used for persistent 60-second highscores. */
inline constexpr uint32_t DEFAULT_MATCH_DURATION_MS = 60000;

/** Minimum configurable match or auto-start duration in milliseconds. */
inline constexpr uint32_t MIN_MATCH_DURATION_MS = 5000;

/** Maximum configurable match or auto-start duration in milliseconds. */
inline constexpr uint32_t MAX_MATCH_DURATION_MS = 600000;

/** Post-match winner display cooldown duration in milliseconds. */
inline constexpr uint32_t COOLDOWN_DURATION_MS = 5000;

/** Blink toggle interval in milliseconds for start buttons in `IDLE` state. */
inline constexpr uint32_t IDLE_BLINK_INTERVAL_MS = 500;

/** When true, the idle standby animation starts after `IDLE_ANIM_TIMEOUT_MS` of inactivity. */
inline constexpr bool IDLE_ANIM_ENABLED = true;

/** Inactivity duration in milliseconds in `IDLE` state before switching to the standby animation. */
inline constexpr uint32_t IDLE_ANIM_TIMEOUT_MS = 10000;

/** Duration before match end in milliseconds during which the active target pulses as a warning. */
inline constexpr uint32_t ENDGAME_WARNING_MS = 3000;

/** Per-row illumination step interval in milliseconds during match countdown. */
inline constexpr uint32_t START_ANIM_ROW_INTERVAL_MS = 500;

/** Duration of a hit shockwave ripple animation in milliseconds. */
inline constexpr uint32_t RIPPLE_ANIMATION_DURATION_MS = 150;

/** Sensor field index starting a Singleplayer match in `IDLE` state. */
inline constexpr uint8_t START_BUTTON_SINGLE = 0;

/** Primary sensor field index starting a Multiplayer match in `IDLE` state. */
inline constexpr uint8_t START_BUTTON_MULTI_PRIMARY = 7;

/** Secondary sensor field index starting a Multiplayer match in `IDLE` state. */
inline constexpr uint8_t START_BUTTON_MULTI_SECONDARY = 15;

/** Simultaneous sensor combination required to abort an active match. */
inline constexpr std::array<uint8_t, 4> ABORT_COMBO_FIELDS = {0, 1, 2, 3};

// ============================================================================
// Wi-Fi SoftAP & Web Server Configuration
// ============================================================================

/** Wi-Fi SoftAP network SSID broadcast by the wall controller. */
inline constexpr const char *WIFI_AP_SSID = "C-Wall";

/** WPA2 passphrase for the Wi-Fi SoftAP. */
inline constexpr const char *WIFI_AP_PASS = "cwallpassword";

/** mDNS hostname (`http://cwall.local`). */
inline constexpr const char *WIFI_MDNS_HOSTNAME = "cwall";

/** Wi-Fi 2.4 GHz radio channel used by the SoftAP. */
inline constexpr uint8_t WIFI_AP_CHANNEL = 1;

/** Maximum simultaneous Wi-Fi stations permitted on the SoftAP. */
inline constexpr uint8_t MAX_SOFTAP_CONNECTIONS = 8;

/** Maximum simultaneous active WebSocket clients permitted. */
inline constexpr size_t MAX_WS_CLIENTS = 6;
