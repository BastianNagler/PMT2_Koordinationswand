#pragma once

#include <array>
#include <cstdint>
#include "drivers/LedDriver.h"
#include "game/GameLogic.h"

/**
 * Immutable snapshot of game state required to render a single LED frame.
 */
struct RenderContext
{
    GameState state;
    GameMode mode;
    const GameSettings &settings;
    uint32_t currentTime;
    uint32_t startAnimStartTime;
    uint8_t targetP1;
    uint8_t targetP2;
    uint16_t scoreP1;
    uint16_t scoreP2;
    uint32_t remainingTimeMs;
    bool idleAnimActive;
    const std::array<RippleState, 2> &ripples;
};

/**
 * Stateless renderer translating active `GameLogic` state into the `LedDriver` back-buffer.
 */
class GameRenderer
{
private:
    static void renderIdle(LedDriver &leds, const GameSettings &settings,
                           const uint32_t currentTime, const bool idleAnimActive);
    static void renderStartAnim(LedDriver &leds, const GameSettings &settings,
                                const uint32_t currentTime, const uint32_t startAnimStartTime);
    static void renderPlaying(LedDriver &leds, const RenderContext &ctx);
    static void renderWinner(LedDriver &leds, const GameMode mode, const GameSettings &settings,
                             const uint16_t scoreP1, const uint16_t scoreP2);

public:
    GameRenderer() = delete;

    /**
     * Populates the `LedDriver` back-buffer for the current game state without mutating game logic.
     *
     * @param[out] leds Target LED driver back-buffer.
     * @param[in] ctx Read-only snapshot of the current match and animation state.
     */
    static void render(LedDriver &leds, const RenderContext &ctx);
};
