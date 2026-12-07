#pragma once

#include <cstdint>
#include <mutex>
#include "config.h"

// ============================================================================
// Standard Color Definitions (24-bit 0x00RRGGBB)
// ============================================================================

inline constexpr uint32_t COLOR_RED = 0x00FF0000;
inline constexpr uint32_t COLOR_GREEN = 0x0000FF00;
inline constexpr uint32_t COLOR_BLUE = 0x000000FF;
inline constexpr uint32_t COLOR_YELLOW = 0x00FFFF00;
inline constexpr uint32_t COLOR_CYAN = 0x0000FFFF;
inline constexpr uint32_t COLOR_MAGENTA = 0x00FF00FF;
inline constexpr uint32_t COLOR_ORANGE = 0x00FFA500;
inline constexpr uint32_t COLOR_PURPLE = 0x00800080;
inline constexpr uint32_t COLOR_WHITE = 0x00FFFFFF;
inline constexpr uint32_t COLOR_GRAY = 0x00AAAAAA;
inline constexpr uint32_t COLOR_OFF = 0x00000000;

/**
 * Available standby animations played after inactivity in the `IDLE` state.
 */
enum IdleAnimationStyle : uint8_t
{
    IDLE_ANIM_RAINBOW = 0,
    IDLE_ANIM_STARFIELD = 1
};

/**
 * Configurable game settings adjustable via the web dashboard.
 */
struct GameSettings
{
    uint32_t gameDurationMs = DEFAULT_MATCH_DURATION_MS;
    bool autoStartEnabled = AUTO_START_GAME;
    uint32_t autoStartIntervalMs = AUTO_START_INTERVAL_MS;
    uint32_t colorStartAnim = COLOR_GREEN;
    uint32_t colorP1 = COLOR_RED;
    uint32_t colorP2 = COLOR_BLUE;
    uint32_t colorP1Ripple = 0x00808080;
    uint32_t colorP2Ripple = 0x00808080;
    uint8_t brightness = MAX_BRIGHTNESS;
    bool idleAnimEnabled = IDLE_ANIM_ENABLED;
    uint32_t idleAnimTimeoutMs = IDLE_ANIM_TIMEOUT_MS;
    IdleAnimationStyle idleAnimStyle = IDLE_ANIM_RAINBOW;
};

/**
 * Manages thread-safe game settings and CRC32-protected NVS persistence.
 */
class SettingsManager
{
private:
    GameSettings settings{};
    bool dirty = false;
    mutable std::recursive_mutex mtx;

public:
    SettingsManager() = default;
    ~SettingsManager() = default;
    SettingsManager(const SettingsManager &) = delete;
    SettingsManager &operator=(const SettingsManager &) = delete;

    /**
     * Loads persisted settings from NVS or retains defaults if absent or invalid.
     */
    void load();

    /**
     * Returns a thread-safe copy of the active game settings.
     *
     * @return Copy of `GameSettings`.
     */
    GameSettings getCopy() const;

    /**
     * Validates and updates the match duration setting.
     *
     * @param[in] durationMs Target match duration in milliseconds.
     *
     * @return `true` if `durationMs` is within bounds, `false` if rejected.
     */
    bool setGameDuration(const uint32_t durationMs);

    /**
     * Validates and updates auto-start configuration.
     *
     * @param[in] enabled `true` to enable periodic auto-start, `false` to disable.
     * @param[in] intervalMs Wait duration between matches in milliseconds.
     *
     * @return `true` if `intervalMs` is within bounds, `false` if rejected.
     */
    bool setAutoStart(const bool enabled, const uint32_t intervalMs);

    /**
     * Updates game visual colors (24-bit RGB).
     *
     * @param[in] startAnim Color for countdown animation.
     * @param[in] p1 Color for Player 1.
     * @param[in] p2 Color for Player 2.
     * @param[in] p1Ripple Color for Player 1 ripple wave.
     * @param[in] p2Ripple Color for Player 2 ripple wave.
     */
    void setColors(const uint32_t startAnim, const uint32_t p1, const uint32_t p2,
                   const uint32_t p1Ripple, const uint32_t p2Ripple);

    /**
     * Validates and updates global LED brightness.
     *
     * @param[in] brightness Target brightness value (`MIN_BRIGHTNESS`..`MAX_BRIGHTNESS`).
     *
     * @return `true` if `brightness` is within bounds, `false` if rejected.
     */
    bool setBrightness(const uint8_t brightness);

    /**
     * Validates and updates standby idle animation settings.
     *
     * @param[in] enabled `true` to enable standby animation, `false` to disable.
     * @param[in] timeoutMs Inactivity wait time before animation starts in milliseconds.
     * @param[in] style Visual style (`IDLE_ANIM_RAINBOW` or `IDLE_ANIM_STARFIELD`).
     *
     * @return `true` if parameters are valid, `false` if rejected.
     */
    bool setIdleAnimation(const bool enabled, const uint32_t timeoutMs, const IdleAnimationStyle style);

    /**
     * Writes modified settings to NVS if pending changes exist.
     *
     * @note Must be called from a non-real-time task (`webTask`).
     */
    void flushIfDirty();
};
