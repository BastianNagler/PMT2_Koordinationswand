#pragma once

#include <Arduino.h>
#include <DNSServer.h>
#include <ESPAsyncWebServer.h>
#include <array>
#include <cstdint>
#include <mutex>

#include "config.h"
#include "game/GameLogic.h"
#include "web/WebLog.h"

/**
 * Hosts the SoftAP, captive-portal DNS, LittleFS HTTP routes, and WebSocket server
 * for the cWall dashboard on Core 0.
 */
class WebInterface
{
private:
    struct ClientMeta
    {
        uint32_t id = 0;
        uint32_t lastSeenMs = 0;
        bool isLogSubscriber = false;
    };

    GameLogic &game;
    WebLogClass &webLog;

    AsyncWebServer server;
    AsyncWebSocket ws;
    DNSServer dnsServer;

    std::mutex wsBroadcastMutex;
    std::array<ClientMeta, MAX_WS_CLIENTS> activeClients{};
    mutable std::mutex clientMetaMutex;

    uint32_t lastPingMs = 0;
    GameState lastGameState = IDLE;
    uint16_t lastScoreP1 = 0;
    uint16_t lastScoreP2 = 0;

    ClientMeta *getClientMetaUnsafe(const uint32_t clientId);
    void registerClient(const uint32_t clientId);
    void unregisterClient(const uint32_t clientId);
    void markActivity(const uint32_t clientId);
    void setLogSubscription(const uint32_t clientId, const bool subscribed);
    bool isLogSubscriber(const uint32_t clientId) const;
    uint32_t getClientLastSeen(const uint32_t clientId) const;

    void broadcastWs(const String &message);
    void sendStateToClient(AsyncWebSocketClient *const client);
    void handleWsEvent(AsyncWebSocket *const serverInstance, AsyncWebSocketClient *const client,
                       const AwsEventType type, void *const arg, uint8_t *const data, const size_t len);

    void setupWifiAndDns();
    void registerHttpRoutes();
    void cleanupClientsAndLogs();

    static bool isLogSubscriberAdapter(const uint32_t clientId, const void *const context);

public:
    /**
     * Constructs the web interface bound to the game engine and system logger.
     *
     * @param[in,out] gameLogic Reference to the shared game state machine.
     * @param[in,out] log Reference to the thread-safe system logger.
     */
    WebInterface(GameLogic &gameLogic, WebLogClass &log);

    ~WebInterface() = default;
    WebInterface(const WebInterface &) = delete;
    WebInterface &operator=(const WebInterface &) = delete;

    /**
     * Initializes WiFi SoftAP, DNS captive portal, LittleFS routes, and WebSocket endpoints.
     */
    void init();

    /**
     * Executes one non-real-time web maintenance cycle: processes DNS queries, manages
     * WebSocket clients, flushes pending highscores/logs, and broadcasts game state/score deltas.
     */
    void update();
};
