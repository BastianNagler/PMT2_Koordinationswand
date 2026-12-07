#pragma once

#include <Arduino.h>
#include <cstddef>
#include <cstdint>

#include "drivers/HeartbeatLed.h"
#include "drivers/LedDriver.h"
#include "game/GameLogic.h"
#include "game/SensorState.h"
#include "web/WebLog.h"

/**
 * Outcome produced by parsing and executing an incoming WebSocket command.
 */
struct WebCommandResult
{
    String directReply;
    String broadcastMessage;
    bool subscribeLogs = false;
    bool sendDiagSnapshot = false;
};

/**
 * Stateless JSON protocol codec and command dispatcher for the cWall WebSocket API.
 */
class WebProtocol
{
public:
    WebProtocol() = delete;

    /**
     * Serializes a live score update message.
     *
     * @param[in] scoreP1 Current Player 1 score.
     * @param[in] scoreP2 Current Player 2 score.
     *
     * @return Serialized JSON payload string.
     */
    static String buildScoreJson(const uint16_t scoreP1, const uint16_t scoreP2);

    /**
     * Serializes a match start notification including remaining or total duration.
     *
     * @param[in] mode Active game mode (`SINGLE_PLAYER` or `MULTI_PLAYER`).
     * @param[in] durationMs Match duration or remaining time in milliseconds.
     *
     * @return Serialized JSON payload string.
     */
    static String buildGameStartJson(const GameMode mode, const uint32_t durationMs);

    /**
     * Serializes the end-of-game summary and active highscore table.
     *
     * @param[in] game Read-only reference to the game engine state.
     *
     * @return Serialized JSON payload string.
     */
    static String buildGameOverJson(const GameLogic &game);

    /**
     * Serializes the current configurable game settings for the dashboard modal.
     *
     * @param[in] settings Snapshot of active game settings.
     *
     * @return Serialized JSON payload string.
     */
    static String buildConfigJson(const GameSettings &settings);

    /**
     * Serializes the live 4x8 hardware diagnostic state (sensors, LED colors, game state, I2C error).
     *
     * @param[in] sensors Read-only reference to the shared sensor state container.
     * @param[in] leds Read-only reference to the hardware LED driver.
     * @param[in] game Read-only reference to the game state machine.
     * @param[in] heartbeat Read-only reference to the system health indicator.
     *
     * @return Serialized JSON diagnostic payload string.
     */
    static String buildDiagStateJson(const SensorState &sensors, const LedDriver &leds,
                                     const GameLogic &game, const HeartbeatLed &heartbeat);

    /**
     * Parses a JSON WebSocket command frame, applies mutations to `game` or virtual `sensors`,
     * and returns any direct or broadcast responses to transmit.
     *
     * @param[in] data Raw UTF-8 JSON payload bytes.
     * @param[in] len Payload length in bytes.
     * @param[in,out] game Mutable reference to the game engine.
     * @param[in,out] sensors Mutable reference to the sensor container for simulation commands.
     * @param[in,out] webLog Reference to the system logger for history export and status logs.
     *
     * @return `WebCommandResult` describing direct reply, broadcast payload, and subscription state.
     */
    static WebCommandResult handleCommand(const uint8_t *const data, const size_t len,
                                          GameLogic &game, SensorState &sensors, WebLogClass &webLog);
};
