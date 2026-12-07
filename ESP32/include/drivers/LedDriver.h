#pragma once

#include <Arduino.h>
#include <FastLED.h>
#include <array>
#include <cstdint>
#include <mutex>
#include "config.h"

/** Periodic safety refresh interval in milliseconds to re-latch static WS2812B LED frames. */
inline constexpr uint32_t LED_SAFETY_REFRESH_MS = 1000;

/**
 * Driver managing WS2812B LED matrix across multiple parallel data pins.
 *
 * Implements decoupled double-buffering with frame-delta detection:
 * - Back-buffer is updated by `gameTask` without locking.
 * - Calling `commitFrame()` compares the back-buffer against the front-buffer via `memcmp`
 *   and publishes changes under a sub-microsecond mutex lock.
 * - `show()` transmits only when the frame changed, `force` is `true`, or the 1 Hz safety
 *   refresh elapsed.
 *
 * Physical layout mapping:
 * Row 0: Fields 0..7
 * Row 1: Fields 8..15
 * Row 2: Fields 16..23
 * Row 3: Fields 24..31
 */
class LedDriver
{
private:
    CRGB back_buffer[NUM_ROWS][NUM_COLUMNS];
    CRGB front_buffer[NUM_ROWS][NUM_COLUMNS];
    CRGB physical_frame_buffer[NUM_ROWS][NUM_COLUMNS][NUM_LEDS_PER_FIELD];

    volatile bool needs_refresh = true;
    uint32_t lastShowMs = 0;
    uint8_t targetBrightness = MAX_BRIGHTNESS;
    uint8_t appliedBrightness = MAX_BRIGHTNESS;
    mutable std::mutex buffer_mutex;

    /**
     * Replicates logical field colors from a source buffer into the physical LED buffer.
     *
     * @param[in] source Source logical color grid.
     */
    void expand(const CRGB source[NUM_ROWS][NUM_COLUMNS]);

public:
    LedDriver() = default;
    ~LedDriver() = default;
    LedDriver(const LedDriver &) = delete;
    LedDriver &operator=(const LedDriver &) = delete;

    /**
     * Initializes FastLED strip controllers, enables level-shifter outputs cleanly,
     * and latches an initial black frame.
     */
    void init();

    /**
     * Transmits the committed front frame buffer to physical LED strips on frame changes
     * or periodic safety refresh.
     *
     * @param[in] force When `true`, forces update even if buffer is unchanged.
     *
     * @return `true` if LED strips were updated, `false` if skipped.
     */
    bool show(const bool force = false);

    /**
     * Atomically publishes the active back-buffer to the front-buffer when changed.
     * Must be called at the conclusion of frame generation in `gameTask`.
     */
    void commitFrame();

    /**
     * Thread-safely updates target global FastLED brightness and flags a refresh.
     *
     * @param[in] brightness Target brightness value (`0`..`255`).
     */
    void setBrightness(const uint8_t brightness);

    /**
     * Thread-safely copies the committed logical field colors as 24-bit `0x00RRGGBB` values.
     *
     * @param[out] outColors Destination array receiving `NUM_FIELDS` packed RGB values.
     */
    void copyFrontBuffer(std::array<uint32_t, NUM_FIELDS> &outColors) const;

    /**
     * Clears all fields in the active back-buffer to black (`COLOR_OFF`).
     */
    void clear();

    /**
     * Sets target RGB color for an individual field in the back-buffer by linear index.
     *
     * @param[in] hex 24-bit 0x00RRGGBB color value.
     * @param[in] index Linear index of the field (0..NUM_FIELDS-1).
     */
    void set_rgb(const uint32_t hex, const uint8_t index);

    /**
     * Sets target RGB color for an individual field in the back-buffer by coordinates.
     *
     * @param[in] hex 24-bit 0x00RRGGBB color value.
     * @param[in] row Grid row index (0..NUM_ROWS-1).
     * @param[in] column Grid column index (0..NUM_COLUMNS-1).
     */
    void set_rgb(const uint32_t hex, const uint8_t row, const uint8_t column);
};
