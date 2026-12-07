#pragma once

#include <Arduino.h>
#include <array>
#include <cstdint>
#include <mutex>
#include "config.h"
#include "drivers/LedDriver.h"
#include "game/HighscoreManager.h"
#include "game/SensorState.h"
#include "game/SettingsManager.h"

/**
 * Operational states of the cWall reaction game state machine.
 */
enum GameState
{
    IDLE,
    START_ANIM,
    PLAYING,
    GAME_OVER,
    COOLDOWN
};

/**
 * Supported game play modes.
 */
enum GameMode
{
    SINGLE_PLAYER,
    MULTI_PLAYER
};

/**
 * Active per-player hit shockwave animation state.
 */
struct RippleState
{
    bool active = false;
    uint8_t origin = 0;
    uint32_t startTime = 0;
};

/**
 * Core game engine orchestrating input sensing, match rules, and score tracking.
 */
class GameLogic
{
private:
    const SensorState &sensors;
    LedDriver &leds;
    HighscoreManager highscoreManager;
    SettingsManager settingsManager;

    mutable std::mutex stateMutex;

    uint32_t activeMatchDurationMs = DEFAULT_MATCH_DURATION_MS;
    uint32_t pendingDurationMs = 0;

    GameState gameState = IDLE;
    GameMode currentMode = SINGLE_PLAYER;
    GameMode lastCompletedMode = SINGLE_PLAYER;
    bool hasPlayedGame = false;

    static constexpr uint8_t INVALID_TARGET = NUM_FIELDS;

    uint16_t scoreP1 = 0;
    uint16_t scoreP2 = 0;
    uint16_t lastCompletedScoreP1 = 0;
    uint16_t lastCompletedScoreP2 = 0;
    uint8_t targetP1 = INVALID_TARGET;
    uint8_t targetP2 = INVALID_TARGET;
    uint8_t lastP1 = INVALID_TARGET;
    uint8_t lastP2 = INVALID_TARGET;

    uint32_t cooldownStartTime = 0;
    uint32_t idleActivityTime = 0;
    uint32_t startAnimStartTime = 0;
    uint32_t gameStartTime = 0;
    bool idleAnimActive = false;
    std::array<RippleState, 2> ripples{};
    std::array<bool, NUM_FIELDS> prevSensors{};

    void enterIdleState(const uint32_t currentTime);
    void abortActiveGame(const uint32_t currentTime, const char *const source);
    void set_next_target(const uint8_t player);
    void handleIdleState(const uint32_t currentTime);
    void handleStartAnimState(const uint32_t currentTime);
    void handlePlayingState(const uint32_t currentTime);
    void handleGameOverState(const uint32_t currentTime);
    void handleCooldownState(const uint32_t currentTime);
    bool isGameAbortRequested() const;

public:
    /**
     * Constructs the GameLogic engine with references to shared sensor states and LED driver.
     *
     * @param[in] sensorState Reference to the thread-safe sensor state container.
     * @param[in] ledDriver Reference to the hardware LED driver.
     */
    GameLogic(const SensorState &sensorState, LedDriver &ledDriver);

    ~GameLogic() = default;
    GameLogic(const GameLogic &) = delete;
    GameLogic &operator=(const GameLogic &) = delete;

    /**
     * Loads persisted settings and highscore records and prepares the game state.
     */
    void init();

    /**
     * Executes one cycle of the game state machine.
     *
     * @param[in] currentTime Current system timestamp in milliseconds from `millis()`.
     */
    void run(const uint32_t currentTime);

    /**
     * Queries the current operational game state in a thread-safe manner.
     *
     * @return Active `GameState`.
     */
    GameState getGameState() const;

    /**
     * Queries the active game mode.
     *
     * @return `SINGLE_PLAYER` or `MULTI_PLAYER`.
     */
    GameMode getGameMode() const;

    /**
     * Queries whether at least one match has completed since boot.
     *
     * @return `true` if a match has finished, `false` otherwise.
     */
    bool getHasPlayedGame() const;

    /**
     * Retrieves current score for Player 1.
     *
     * @return Numerical score count.
     */
    uint16_t getScoreP1() const;

    /**
     * Retrieves current score for Player 2 (multiplayer).
     *
     * @return Numerical score count.
     */
    uint16_t getScoreP2() const;

    /**
     * Retrieves the timestamp when the current match started.
     *
     * @return Start timestamp in milliseconds.
     */
    uint32_t getGameStartTime() const;

    /**
     * Retrieves a thread-safe snapshot of all active game settings.
     *
     * @return Copy of the current `GameSettings` configuration.
     */
    GameSettings getSettings() const;

    /**
     * Retrieves the match duration in milliseconds.
     *
     * During an active match, returns the duration of the current match;
     * otherwise returns the configured duration for upcoming matches.
     *
     * @return Match duration in milliseconds.
     */
    uint32_t getGameDurationMs() const;

    /**
     * Obtains a thread-safe copy of the requested highscore table.
     *
     * @param[in] isDefaultTime `true` for standard 60s table, `false` for dynamic table.
     *
     * @return Statically sized array containing 10 highscore records.
     */
    std::array<HighscoreEntry, NUM_HIGHSCORES> getHighscoresCopy(const bool isDefaultTime) const;

    /**
     * Updates player name for an unclaimed highscore entry.
     *
     * @param[in] index Table ranking slot index (0..9).
     * @param[in] newName Null-terminated player name string.
     * @param[in] isDefaultTime Target table identifier.
     *
     * @return `true` if the entry was updated, `false` if rejected.
     */
    bool updateHighscoreName(const int index, const char *const newName, const bool isDefaultTime);

    /**
     * Validates and applies a new game duration setting.
     *
     * If a match is currently in progress, the change is queued and applied
     * automatically upon returning to the IDLE state after match completion.
     *
     * @param[in] newDuration Target match duration in milliseconds (5000 to 600000).
     */
    void applyNewDuration(const uint32_t newDuration);

    /**
     * Configures automatic single-player match triggering and wait interval.
     *
     * @param[in] enabled `true` to enable periodic auto-start, `false` to disable.
     * @param[in] intervalMs Wait duration between matches in milliseconds (5000 to 600000).
     */
    void setAutoStart(const bool enabled, const uint32_t intervalMs);

    /**
     * Resets persistent 60-second highscores back to factory defaults.
     */
    void reset60sHighscore();

    /**
     * Flushes pending 60-second highscore changes and modified game settings to NVS if dirty.
     *
     * @note Must be called from a non-real-time task (`webTask`).
     */
    void flushPersistence();

    /**
     * Atomically sets game visual colors.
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
     * Validates, persists, and applies a new global LED brightness.
     *
     * @param[in] brightness Target brightness value (`MIN_BRIGHTNESS`..`MAX_BRIGHTNESS`).
     */
    void setBrightness(const uint8_t brightness);

    /**
     * Validates, persists, and configures standby idle animation behavior.
     *
     * @param[in] enabled `true` to enable standby animation after inactivity.
     * @param[in] timeoutMs Inactivity duration in milliseconds before animation starts.
     * @param[in] style Standby animation style (`IDLE_ANIM_RAINBOW` or `IDLE_ANIM_STARFIELD`).
     */
    void setIdleAnimation(const bool enabled, const uint32_t timeoutMs, const IdleAnimationStyle style);

    /**
     * Requests a remote game start if the state machine is currently `IDLE`.
     *
     * @param[in] mode Requested game mode (`SINGLE_PLAYER` or `MULTI_PLAYER`).
     *
     * @return `true` if match countdown started, `false` if busy.
     */
    bool requestStartGame(const GameMode mode);

    /**
     * Requests an immediate clean abort of an active match (`START_ANIM` or `PLAYING`).
     *
     * @return `true` if an active match was aborted, `false` otherwise.
     */
    bool requestAbortGame();
};
