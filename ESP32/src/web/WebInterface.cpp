#include "web/WebInterface.h"

#include <WiFi.h>
#include <ESPmDNS.h>
#include <AsyncTCP.h>
#include <LittleFS.h>

#include "web/WebProtocol.h"

static const IPAddress localIP(192, 168, 4, 1);
static const IPAddress localGW(192, 168, 4, 1);
static const IPAddress localSN(255, 255, 255, 0);

inline constexpr uint32_t CLIENT_INACTIVITY_TIMEOUT_MS = 60000;
inline constexpr uint32_t PING_INTERVAL_MS = 15000;
static constexpr uint8_t PING_PAYLOAD[] = "ping";
inline constexpr size_t MAX_CLIENT_QUEUE_LEN = 24;
inline constexpr uint32_t MIN_SAFE_HEAP_BYTES = 24000;
inline constexpr uint32_t CRITICAL_HEAP_BYTES = 16000;

static bool isHeapSafe(AsyncWebServerRequest *const request)
{
    if (ESP.getFreeHeap() < MIN_SAFE_HEAP_BYTES)
    {
        AsyncWebServerResponse *const response =
            request->beginResponse(503, "text/plain", "503 Service Unavailable: Server Under Heavy Load");
        response->addHeader("Retry-After", "3");
        request->send(response);
        return false;
    }
    return true;
}

static void sendFileNoCache(AsyncWebServerRequest *const request, const char *const path, const char *const mime)
{
    if (!isHeapSafe(request))
    {
        return;
    }
    if (!LittleFS.exists(path))
    {
        request->send(404, "text/plain", "Not found on LittleFS");
        return;
    }
    AsyncWebServerResponse *const response = request->beginResponse(LittleFS, path, mime);
    response->addHeader("Cache-Control", "no-cache, no-store, must-revalidate");
    request->send(response);
}

WebInterface::WebInterface(GameLogic &gameLogic, WebLogClass &log)
    : game(gameLogic), webLog(log), server(80), ws("/ws") {}

WebInterface::ClientMeta *WebInterface::getClientMetaUnsafe(const uint32_t clientId)
{
    for (auto &entry : activeClients)
    {
        if (entry.id == clientId)
        {
            return &entry;
        }
    }
    return nullptr;
}

void WebInterface::registerClient(const uint32_t clientId)
{
    std::lock_guard<std::mutex> lock(clientMetaMutex);
    for (auto &entry : activeClients)
    {
        if (entry.id == clientId)
        {
            entry.lastSeenMs = millis();
            entry.isLogSubscriber = false;
            return;
        }
    }
    for (auto &entry : activeClients)
    {
        if (entry.id == 0)
        {
            entry.id = clientId;
            entry.lastSeenMs = millis();
            entry.isLogSubscriber = false;
            return;
        }
    }
}

void WebInterface::unregisterClient(const uint32_t clientId)
{
    std::lock_guard<std::mutex> lock(clientMetaMutex);
    for (auto &entry : activeClients)
    {
        if (entry.id == clientId)
        {
            entry.id = 0;
            entry.lastSeenMs = 0;
            entry.isLogSubscriber = false;
            return;
        }
    }
}

void WebInterface::markActivity(const uint32_t clientId)
{
    std::lock_guard<std::mutex> lock(clientMetaMutex);
    ClientMeta *const meta = getClientMetaUnsafe(clientId);
    if (meta != nullptr)
    {
        meta->lastSeenMs = millis();
    }
}

void WebInterface::setLogSubscription(const uint32_t clientId, const bool subscribed)
{
    std::lock_guard<std::mutex> lock(clientMetaMutex);
    ClientMeta *const meta = getClientMetaUnsafe(clientId);
    if (meta != nullptr)
    {
        meta->isLogSubscriber = subscribed;
    }
}

bool WebInterface::isLogSubscriber(const uint32_t clientId) const
{
    std::lock_guard<std::mutex> lock(clientMetaMutex);
    for (const auto &entry : activeClients)
    {
        if (entry.id == clientId && entry.isLogSubscriber)
        {
            return true;
        }
    }
    return false;
}

uint32_t WebInterface::getClientLastSeen(const uint32_t clientId) const
{
    std::lock_guard<std::mutex> lock(clientMetaMutex);
    for (const auto &entry : activeClients)
    {
        if (entry.id == clientId)
        {
            return entry.lastSeenMs;
        }
    }
    return 0;
}

bool WebInterface::isLogSubscriberAdapter(const uint32_t clientId, const void *const context)
{
    return static_cast<const WebInterface *>(context)->isLogSubscriber(clientId);
}

void WebInterface::broadcastWs(const String &message)
{
    if (ws.count() == 0)
    {
        return;
    }
    std::lock_guard<std::mutex> lock(wsBroadcastMutex);
    ws.textAll(message);
}

void WebInterface::sendStateToClient(AsyncWebSocketClient *const client)
{
    const GameState state = game.getGameState();
    const uint32_t duration = game.getGameDurationMs();

    if (state == PLAYING || state == START_ANIM)
    {
        uint32_t elapsed = 0;
        if (state == PLAYING)
        {
            elapsed = millis() - game.getGameStartTime();
        }
        const uint32_t remaining = (duration > elapsed) ? (duration - elapsed) : 0;

        client->text(WebProtocol::buildGameStartJson(game.getGameMode(), remaining));
        client->text(WebProtocol::buildScoreJson(game.getScoreP1(), game.getScoreP2()));
    }
    else
    {
        client->text(WebProtocol::buildGameOverJson(game));
    }
}

void WebInterface::handleWsEvent(AsyncWebSocket *const serverInstance, AsyncWebSocketClient *const client,
                                 const AwsEventType type, void *const arg, uint8_t *const data, const size_t len)
{
    (void)serverInstance;

    if (type == WS_EVT_CONNECT)
    {
        const uint32_t freeHeap = ESP.getFreeHeap();
        if (freeHeap < MIN_SAFE_HEAP_BYTES)
        {
            webLog.printf("[WEBSOCKET] Rejected client %u: Low heap (%u bytes)\n", client->id(), freeHeap);
            client->close(1013, "Server busy (Low memory)");
            return;
        }

        if (ws.count() > MAX_WS_CLIENTS)
        {
            AsyncWebSocketClient *evictCandidate = nullptr;
            const uint32_t now = millis();

            for (AsyncWebSocketClient &c : ws.getClients())
            {
                if (c.id() != client->id() && c.status() == WS_CONNECTED)
                {
                    if (c.queueLen() > (MAX_CLIENT_QUEUE_LEN / 2))
                    {
                        evictCandidate = &c;
                        break;
                    }
                    const uint32_t lastSeen = getClientLastSeen(c.id());
                    if (lastSeen > 0 && (now - lastSeen > 35000))
                    {
                        evictCandidate = &c;
                        break;
                    }
                }
            }

            if (evictCandidate != nullptr)
            {
                webLog.printf("[WEBSOCKET] Evicting stale client %u for incoming client %u\n",
                              evictCandidate->id(), client->id());
                evictCandidate->close(1000, "Evicted for active user");
                unregisterClient(evictCandidate->id());
                ws.cleanupClients();
            }
            else
            {
                webLog.printf("[WEBSOCKET] Rejected client %u: Capacity reached (%u clients)\n",
                              client->id(), ws.count());
                client->close(1013, "Maximum clients connected");
                return;
            }
        }

        client->setCloseClientOnQueueFull(false);
        registerClient(client->id());

        webLog.printf("[WEBSOCKET] Client connected (ID: %u, IP: %s, Total: %u)\n",
                      client->id(), client->remoteIP().toString().c_str(), ws.count());
        sendStateToClient(client);
    }
    else if (type == WS_EVT_DISCONNECT)
    {
        webLog.printf("[WEBSOCKET] Client disconnected (ID: %u)\n", client->id());
        unregisterClient(client->id());
        ws.cleanupClients();
    }
    else if (type == WS_EVT_ERROR)
    {
        webLog.printf("[WEBSOCKET] Client error (ID: %u)\n", client->id());
        unregisterClient(client->id());
    }
    else if (type == WS_EVT_PONG || type == WS_EVT_PING)
    {
        markActivity(client->id());
    }
    else if (type == WS_EVT_DATA)
    {
        markActivity(client->id());
        const AwsFrameInfo *const info = static_cast<AwsFrameInfo *>(arg);
        if (info->final && info->index == 0 && info->len == len && info->opcode == WS_TEXT)
        {
            const WebCommandResult result = WebProtocol::handleCommand(data, len, game, webLog);
            if (result.subscribeLogs)
            {
                setLogSubscription(client->id(), true);
            }
            if (!result.directReply.isEmpty())
            {
                client->text(result.directReply);
            }
            if (!result.broadcastMessage.isEmpty())
            {
                broadcastWs(result.broadcastMessage);
            }
        }
    }
}

void WebInterface::setupWifiAndDns()
{
    WiFi.persistent(false);
    WiFi.disconnect(true);
    WiFi.mode(WIFI_AP);
    WiFi.setSleep(false);

    WiFi.onEvent([this](const WiFiEvent_t event, const WiFiEventInfo_t info)
                 {
        if (event == ARDUINO_EVENT_WIFI_AP_STACONNECTED) {
            webLog.printf("[WIFI] Station connected (MAC: %02X:%02X:%02X:%02X:%02X:%02X, AID: %d)\n",
                          info.wifi_ap_staconnected.mac[0], info.wifi_ap_staconnected.mac[1],
                          info.wifi_ap_staconnected.mac[2], info.wifi_ap_staconnected.mac[3],
                          info.wifi_ap_staconnected.mac[4], info.wifi_ap_staconnected.mac[5],
                          info.wifi_ap_staconnected.aid);
        } else if (event == ARDUINO_EVENT_WIFI_AP_STADISCONNECTED) {
            webLog.printf("[WIFI] Station disconnected (MAC: %02X:%02X:%02X:%02X:%02X:%02X, AID: %d)\n",
                          info.wifi_ap_stadisconnected.mac[0], info.wifi_ap_stadisconnected.mac[1],
                          info.wifi_ap_stadisconnected.mac[2], info.wifi_ap_stadisconnected.mac[3],
                          info.wifi_ap_stadisconnected.mac[4], info.wifi_ap_stadisconnected.mac[5],
                          info.wifi_ap_stadisconnected.aid);
        } else if (event == ARDUINO_EVENT_WIFI_AP_STAIPASSIGNED) {
            webLog.printf("[WIFI] IP assigned to station: %s\n",
                          IPAddress(info.wifi_ap_staipassigned.ip.addr).toString().c_str());
        } });

    if (!WiFi.softAPConfig(localIP, localGW, localSN))
    {
        webLog.print("[ERROR] Failed to configure SoftAP IP address\n");
    }
    if (!WiFi.softAP(WIFI_AP_SSID, WIFI_AP_PASS, WIFI_AP_CHANNEL, 0, MAX_SOFTAP_CONNECTIONS))
    {
        webLog.print("[ERROR] Failed to start SoftAP\n");
    }
    WiFi.setSleep(false);

    webLog.printf("[WEB] SoftAP active. SSID: %s | IP: %s | Max stations: %u\n",
                  WIFI_AP_SSID, WiFi.softAPIP().toString().c_str(), MAX_SOFTAP_CONNECTIONS);

    dnsServer.start(53, "*", localIP);
    webLog.print("[WEB] DNS server started: resolving all hostnames to SoftAP IP\n");

    if (MDNS.begin(WIFI_MDNS_HOSTNAME))
    {
        MDNS.addService("http", "tcp", 80);
        webLog.printf("[WEB] mDNS responder started: http://%s.local\n", WIFI_MDNS_HOSTNAME);
    }
}

void WebInterface::registerHttpRoutes()
{
    ws.onEvent([this](AsyncWebSocket *const srv, AsyncWebSocketClient *const client,
                      const AwsEventType type, void *const arg, uint8_t *const data, const size_t len)
               { handleWsEvent(srv, client, type, arg, data, len); });
    server.addHandler(&ws);

    server.on("/highscores.dat", HTTP_GET, [](AsyncWebServerRequest *const request)
              { request->send(403, "text/plain", "Forbidden"); });

    server.on("/favicon.ico", HTTP_GET, [](AsyncWebServerRequest *const request)
              { request->send(204); });

    server.on("/generate_204", HTTP_GET, [](AsyncWebServerRequest *const request)
              { request->send(204); });
    server.on("/gen_204", HTTP_GET, [](AsyncWebServerRequest *const request)
              { request->send(204); });
    server.on("/connecttest.txt", HTTP_GET, [](AsyncWebServerRequest *const request)
              { request->send(200, "text/plain", "Microsoft Connect Test"); });
    server.on("/ncsi.txt", HTTP_GET, [](AsyncWebServerRequest *const request)
              { request->send(200, "text/plain", "Microsoft NCSI"); });
    server.on("/hotspot-detect.html", HTTP_GET, [](AsyncWebServerRequest *const request)
              { request->send(200, "text/html", "<HTML><HEAD><TITLE>Success</TITLE></HEAD><BODY>Success</BODY></HTML>"); });

    server.on("/", HTTP_GET, [](AsyncWebServerRequest *const request)
              {
        if (!isHeapSafe(request)) {
            return;
        }
        if (LittleFS.exists("/index.html")) {
            AsyncWebServerResponse* const response = request->beginResponse(LittleFS, "/index.html", "text/html");
            response->addHeader("Cache-Control", "no-cache, no-store, must-revalidate");
            request->send(response);
        } else {
            AsyncWebServerResponse* const response = request->beginResponse(200, "text/html",
                "<!DOCTYPE html><html><head><meta charset='UTF-8'><title>cWall - Setup Required</title>"
                "<style>body{font-family:sans-serif;text-align:center;padding:50px;background:#1a1a1a;color:#fff;}"
                "code{background:#333;padding:4px 8px;border-radius:4px;color:#00ffcc;}"
                "a{color:#00ffcc;text-decoration:none;font-weight:bold;margin:0 10px;}</style></head>"
                "<body><h1>cWall Controller</h1>"
                "<p style='color:#ff5555;font-size:1.2em;'>LittleFS Dateisystem ist leer oder /index.html fehlt!</p>"
                "<p>Bitte die Web-Dateien über PlatformIO hochladen mit:<br><br>"
                "<code>pio run --target uploadfs</code></p>"
                "<hr style='margin:30px auto;max-width:400px;border-color:#444;'>"
                "<p><a href='/logs.html'>System-Logs</a></p>"
                "</body></html>");
            response->addHeader("Cache-Control", "no-cache, no-store, must-revalidate");
            request->send(response);
        } });

    server.on("/index.html", HTTP_GET, [](AsyncWebServerRequest *const request)
              { sendFileNoCache(request, "/index.html", "text/html"); });
    server.on("/logs.html", HTTP_GET, [](AsyncWebServerRequest *const request)
              { sendFileNoCache(request, "/logs.html", "text/html"); });
    server.on("/logs.js", HTTP_GET, [](AsyncWebServerRequest *const request)
              { sendFileNoCache(request, "/logs.js", "application/javascript"); });
    server.on("/config.html", HTTP_GET, [](AsyncWebServerRequest *const request)
              { request->redirect("/?settings=1"); });

    server.serveStatic("/", LittleFS, "/")
        .setCacheControl("public, max-age=86400, immutable");
}

void WebInterface::init()
{
    webLog.setWebSocket(&ws);

    if (!LittleFS.exists("/index.html"))
    {
        webLog.print("[WARNING] /index.html not found on LittleFS. Serving fallback page.\n");
    }

    setupWifiAndDns();
    registerHttpRoutes();

    server.begin();
    webLog.print("[WEB] Webserver listening on port 80\n");
}

void WebInterface::cleanupClientsAndLogs()
{
    // shortcut: drains up to 4 DNS queries per 100 ms tick, move to faster loop if captive portal resolution lags
    for (size_t i = 0; i < 4; ++i)
    {
        dnsServer.processNextRequest();
    }

    const uint32_t now = millis();
    const uint32_t freeHeap = ESP.getFreeHeap();

    if (now - lastPingMs >= PING_INTERVAL_MS)
    {
        lastPingMs = now;
        if (ws.count() > 0)
        {
            std::lock_guard<std::mutex> lock(wsBroadcastMutex);
            ws.pingAll(PING_PAYLOAD, sizeof(PING_PAYLOAD) - 1);
        }
    }

    for (AsyncWebSocketClient &client : ws.getClients())
    {
        if (client.status() != WS_CONNECTED)
        {
            continue;
        }

        if (client.queueLen() > MAX_CLIENT_QUEUE_LEN)
        {
            webLog.printf("[WEBSOCKET] Evicting congested client %u (Queue: %u)\n",
                          client.id(), client.queueLen());
            client.close(1008, "Queue Congested");
            unregisterClient(client.id());
            continue;
        }

        const uint32_t lastSeen = getClientLastSeen(client.id());
        if (lastSeen > 0 && (now - lastSeen > CLIENT_INACTIVITY_TIMEOUT_MS))
        {
            webLog.printf("[WEBSOCKET] Evicting inactive client %u (Idle %lu ms)\n",
                          client.id(), static_cast<unsigned long>(now - lastSeen));
            client.close(1000, "Inactivity Timeout");
            unregisterClient(client.id());
            continue;
        }

        if (freeHeap < CRITICAL_HEAP_BYTES)
        {
            webLog.printf("[WEBSOCKET] Critical heap (%u bytes)! Evicting client %u\n",
                          freeHeap, client.id());
            client.close(1013, "Emergency Heap Recovery");
            unregisterClient(client.id());
            break;
        }
    }

    ws.cleanupClients(MAX_WS_CLIENTS);

    webLog.flushPendingLogs(isLogSubscriberAdapter, this);
}

void WebInterface::update()
{
    const GameState currentState = game.getGameState();
    const GameMode currentMode = game.getGameMode();
    const uint16_t scoreP1 = game.getScoreP1();
    const uint16_t scoreP2 = game.getScoreP2();

    cleanupClientsAndLogs();
    game.flushHighscores();

    if (currentState != lastGameState)
    {
        if (currentState == PLAYING)
        {
            broadcastWs(WebProtocol::buildGameStartJson(currentMode, game.getGameDurationMs()));
            lastScoreP1 = 0;
            lastScoreP2 = 0;
        }
        else if (currentState == GAME_OVER || currentState == COOLDOWN)
        {
            broadcastWs(WebProtocol::buildGameOverJson(game));
        }
        lastGameState = currentState;
    }

    if (currentState == PLAYING && (scoreP1 != lastScoreP1 || scoreP2 != lastScoreP2))
    {
        broadcastWs(WebProtocol::buildScoreJson(scoreP1, scoreP2));
        lastScoreP1 = scoreP1;
        lastScoreP2 = scoreP2;
    }
}
