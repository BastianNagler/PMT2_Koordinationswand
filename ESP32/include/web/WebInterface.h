#pragma once

#include <Arduino.h>
#include <DNSServer.h>
#include <ESPAsyncWebServer.h>
#include <array>
#include <cstdint>
#include <mutex>

#include "config.h"
#include "drivers/HeartbeatLed.h"
#include "drivers/LedDriver.h"
#include "game/GameLogic.h"
#include "game/SensorState.h"
#include "web/WebLog.h"

/**
 * Hosts the SoftAP, captive-portal DNS, LittleFS HTTP routes, and WebSocket server
 * for the cWall dashboard on Core 0.
 */
class WebInterface
{
private:
    static constexpr size_t WS_CMD_QUEUE_SIZE = 8;
    static constexpr size_t WS_CMD_MAX_PAYLOAD = 384;

    struct ClientMeta
    {
        uint32_t id = 0;
        uint32_t lastSeenMs = 0;
        bool isLogSubscriber = false;
        bool needsInitialState = false;
    };

    struct QueuedWsCommand
    {
        uint32_t clientId = 0;
        size_t len = 0;
        std::array<char, WS_CMD_MAX_PAYLOAD> payload{};
    };

    GameLogic &game;
    SensorState &sensors;
    const LedDriver &leds;
    const HeartbeatLed &heartbeat;
    WebLogClass &webLog;

    AsyncWebServer server;
    AsyncWebSocket ws;
    DNSServer dnsServer;

    // Recursive so synchronous WS_EVT_DISCONNECT callbacks inside ws.cleanupClients() do not deadlock
    mutable std::recursive_mutex wsMutex;
    std::array<ClientMeta, MAX_WS_CLIENTS> activeClients{};

    std::array<QueuedWsCommand, WS_CMD_QUEUE_SIZE> cmdQueue{};
    size_t cmdHead = 0;
    size_t cmdTail = 0;
    size_t cmdCount = 0;
    std::mutex cmdQueueMutex;

    uint32_t lastPingMs = 0;
    GameState lastGameState = IDLE;
    uint16_t lastScoreP1 = 0;
    uint16_t lastScoreP2 = 0;

    std::array<uint32_t, NUM_FIELDS> lastDiagColors{};
    std::array<bool, NUM_FIELDS> lastDiagHw{};
    std::array<bool, NUM_FIELDS> lastDiagSim{};
    GameState lastDiagGameState = IDLE;
    bool lastDiagErr = false;
    bool diagStateInitialized = false;

    ClientMeta *getClientMetaUnsafe(const uint32_t clientId);
    void registerClient(const uint32_t clientId);
    void unregisterClient(const uint32_t clientId);
    void markActivity(const uint32_t clientId);
    void setLogSubscription(const uint32_t clientId, const bool subscribed);
    bool isLogSubscriber(const uint32_t clientId) const;
    bool hasLogSubscriber() const;
    uint32_t getClientLastSeen(const uint32_t clientId) const;

    bool enqueueCommand(const uint32_t clientId, const uint8_t *const data, const size_t len);
    bool dequeueCommand(QueuedWsCommand &outCmd);
    void processPendingCommands();
    void sendPendingInitialStates();
    void sendDiagStateToSubscribers(const bool force);

    void broadcastWs(const String &message);
    void sendStateToClient(const uint32_t clientId);
    void handleWsEvent(AsyncWebSocketClient *const client, const AwsEventType type,
                       void *const arg, uint8_t *const data, const size_t len);

    void setupWifiAndDns();
    void registerHttpRoutes();
    void cleanupClientsAndLogs();

    static bool isLogSubscriberAdapter(const uint32_t clientId, const void *const context);

public:
    /**
     * Constructs the web interface bound to the game engine, hardware state, and system logger.
     *
     * @param[in,out] gameLogic Reference to the shared game state machine.
     * @param[in,out] sensorState Reference to the shared sensor container (for diagnostics/simulation).
     * @param[in] ledDriver Read-only reference to the hardware LED driver.
     * @param[in] heartbeatLed Read-only reference to the system health indicator.
     * @param[in,out] log Reference to the thread-safe system logger.
     */
    WebInterface(GameLogic &gameLogic, SensorState &sensorState, const LedDriver &ledDriver,
                 const HeartbeatLed &heartbeatLed, WebLogClass &log);

    ~WebInterface() = default;
    WebInterface(const WebInterface &) = delete;
    WebInterface &operator=(const WebInterface &) = delete;

    /**
     * Initializes WiFi SoftAP, DNS captive portal, LittleFS routes, and WebSocket endpoints.
     */
    void init();

    /**
     * Executes one non-real-time web maintenance cycle: processes queued WebSocket commands
     * and initial state pushes, drains DNS queries, cleans up WebSocket clients, flushes
     * persistence/logs, and broadcasts game state/score deltas.
     */
    void update();
};
