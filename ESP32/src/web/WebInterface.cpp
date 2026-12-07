#include "web/WebInterface.h"

#include <WiFi.h>
#include <ESPmDNS.h>
#include <LittleFS.h>
#include <cstring>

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

WebInterface::WebInterface(GameLogic &gameLogic, SensorState &sensorState, const LedDriver &ledDriver,
                           const HeartbeatLed &heartbeatLed, WebLogClass &log)
    : game(gameLogic), sensors(sensorState), leds(ledDriver), heartbeat(heartbeatLed),
      webLog(log), server(80), ws("/ws") {}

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
    std::lock_guard<std::recursive_mutex> lock(wsMutex);
    for (auto &entry : activeClients)
    {
        if (entry.id == clientId)
        {
            entry.lastSeenMs = millis();
            entry.isLogSubscriber = false;
            entry.needsInitialState = true;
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
            entry.needsInitialState = true;
            return;
        }
    }
}

void WebInterface::unregisterClient(const uint32_t clientId)
{
    bool anyLogSubscribers = false;
    {
        std::lock_guard<std::recursive_mutex> lock(wsMutex);
        for (auto &entry : activeClients)
        {
            if (entry.id == clientId)
            {
                entry.id = 0;
                entry.lastSeenMs = 0;
                entry.isLogSubscriber = false;
                entry.needsInitialState = false;
                break;
            }
        }
        anyLogSubscribers = hasLogSubscriber();
    }

    if (!anyLogSubscribers)
    {
        sensors.clearVirtual();
    }
}

void WebInterface::markActivity(const uint32_t clientId)
{
    std::lock_guard<std::recursive_mutex> lock(wsMutex);
    ClientMeta *const meta = getClientMetaUnsafe(clientId);
    if (meta != nullptr)
    {
        meta->lastSeenMs = millis();
    }
}

void WebInterface::setLogSubscription(const uint32_t clientId, const bool subscribed)
{
    std::lock_guard<std::recursive_mutex> lock(wsMutex);
    ClientMeta *const meta = getClientMetaUnsafe(clientId);
    if (meta != nullptr)
    {
        meta->isLogSubscriber = subscribed;
    }
}

bool WebInterface::isLogSubscriber(const uint32_t clientId) const
{
    std::lock_guard<std::recursive_mutex> lock(wsMutex);
    for (const auto &entry : activeClients)
    {
        if (entry.id == clientId && entry.isLogSubscriber)
        {
            return true;
        }
    }
    return false;
}

bool WebInterface::hasLogSubscriber() const
{
    std::lock_guard<std::recursive_mutex> lock(wsMutex);
    for (const auto &entry : activeClients)
    {
        if (entry.id != 0 && entry.isLogSubscriber)
        {
            return true;
        }
    }
    return false;
}

uint32_t WebInterface::getClientLastSeen(const uint32_t clientId) const
{
    std::lock_guard<std::recursive_mutex> lock(wsMutex);
    for (const auto &entry : activeClients)
    {
        if (entry.id == clientId)
        {
            return entry.lastSeenMs;
        }
    }
    return 0;
}

bool WebInterface::enqueueCommand(const uint32_t clientId, const uint8_t *const data, const size_t len)
{
    if (data == nullptr || len == 0 || len >= WS_CMD_MAX_PAYLOAD)
    {
        return false;
    }

    std::lock_guard<std::mutex> lock(cmdQueueMutex);
    if (cmdCount >= WS_CMD_QUEUE_SIZE)
    {
        return false;
    }

    QueuedWsCommand &slot = cmdQueue[cmdTail];
    slot.clientId = clientId;
    slot.len = len;
    memcpy(slot.payload.data(), data, len);
    slot.payload[len] = '\0';

    cmdTail = (cmdTail + 1) % WS_CMD_QUEUE_SIZE;
    ++cmdCount;
    return true;
}

bool WebInterface::dequeueCommand(QueuedWsCommand &outCmd)
{
    std::lock_guard<std::mutex> lock(cmdQueueMutex);
    if (cmdCount == 0)
    {
        return false;
    }

    outCmd = cmdQueue[cmdHead];
    cmdHead = (cmdHead + 1) % WS_CMD_QUEUE_SIZE;
    --cmdCount;
    return true;
}

bool WebInterface::isLogSubscriberAdapter(const uint32_t clientId, const void *const context)
{
    return static_cast<const WebInterface *>(context)->isLogSubscriber(clientId);
}

void WebInterface::broadcastWs(const String &message)
{
    std::lock_guard<std::recursive_mutex> lock(wsMutex);
    if (ws.count() == 0)
    {
        return;
    }
    ws.textAll(message);
}

void WebInterface::sendStateToClient(const uint32_t clientId)
{
    const GameState state = game.getGameState();
    const uint32_t duration = game.getGameDurationMs();

    String primaryMsg;
    String secondaryMsg;

    if (state == PLAYING)
    {
        const uint32_t elapsed = millis() - game.getGameStartTime();
        const uint32_t remaining = (duration > elapsed) ? (duration - elapsed) : 0;

        primaryMsg = WebProtocol::buildGameStartJson(game.getGameMode(), remaining);
        secondaryMsg = WebProtocol::buildScoreJson(game.getScoreP1(), game.getScoreP2());
    }
    else
    {
        primaryMsg = WebProtocol::buildGameOverJson(game);
    }

    std::lock_guard<std::recursive_mutex> lock(wsMutex);
    AsyncWebSocketClient *const client = ws.client(clientId);
    if (client != nullptr)
    {
        client->text(primaryMsg);
        if (!secondaryMsg.isEmpty())
        {
            client->text(secondaryMsg);
        }
    }
}

void WebInterface::sendPendingInitialStates()
{
    std::array<uint32_t, MAX_WS_CLIENTS> pendingIds{};
    size_t pendingCount = 0;

    {
        std::lock_guard<std::recursive_mutex> lock(wsMutex);
        for (auto &entry : activeClients)
        {
            if (entry.id != 0 && entry.needsInitialState)
            {
                entry.needsInitialState = false;
                pendingIds[pendingCount++] = entry.id;
            }
        }
    }

    for (size_t i = 0; i < pendingCount; ++i)
    {
        sendStateToClient(pendingIds[i]);
    }
}

void WebInterface::processPendingCommands()
{
    QueuedWsCommand cmd{};
    while (dequeueCommand(cmd))
    {
        const WebCommandResult result = WebProtocol::handleCommand(
            reinterpret_cast<const uint8_t *>(cmd.payload.data()), cmd.len, game, sensors, webLog);

        String diagSnapshot;
        if (result.sendDiagSnapshot)
        {
            diagSnapshot = WebProtocol::buildDiagStateJson(sensors, leds, game, heartbeat);
        }

        std::lock_guard<std::recursive_mutex> lock(wsMutex);
        if (result.subscribeLogs)
        {
            setLogSubscription(cmd.clientId, true);
        }
        if (!result.directReply.isEmpty() || !diagSnapshot.isEmpty())
        {
            AsyncWebSocketClient *const client = ws.client(cmd.clientId);
            if (client != nullptr)
            {
                if (!result.directReply.isEmpty())
                {
                    client->text(result.directReply);
                }
                if (!diagSnapshot.isEmpty())
                {
                    client->text(diagSnapshot);
                }
            }
        }
        if (!result.broadcastMessage.isEmpty() && ws.count() > 0)
        {
            ws.textAll(result.broadcastMessage);
        }
    }
}

void WebInterface::sendDiagStateToSubscribers(const bool force)
{
    if (!hasLogSubscriber())
    {
        diagStateInitialized = false;
        return;
    }

    std::array<uint32_t, NUM_FIELDS> curColors{};
    std::array<bool, NUM_FIELDS> curHw{};
    std::array<bool, NUM_FIELDS> curSim{};
    leds.copyFrontBuffer(curColors);
    for (size_t i = 0; i < NUM_FIELDS; ++i)
    {
        curHw[i] = sensors.isHardwarePressed(static_cast<uint8_t>(i));
        curSim[i] = sensors.isVirtualPressed(static_cast<uint8_t>(i));
    }
    const GameState curState = game.getGameState();
    const bool curErr = heartbeat.getError();

    const bool changed = !diagStateInitialized ||
                         (curState != lastDiagGameState) ||
                         (curErr != lastDiagErr) ||
                         (curColors != lastDiagColors) ||
                         (curHw != lastDiagHw) ||
                         (curSim != lastDiagSim);

    if (!force && !changed)
    {
        return;
    }

    lastDiagColors = curColors;
    lastDiagHw = curHw;
    lastDiagSim = curSim;
    lastDiagGameState = curState;
    lastDiagErr = curErr;
    diagStateInitialized = true;

    const String payload = WebProtocol::buildDiagStateJson(sensors, leds, game, heartbeat);
    std::lock_guard<std::recursive_mutex> lock(wsMutex);
    for (AsyncWebSocketClient &client : ws.getClients())
    {
        if (client.status() == WS_CONNECTED && client.queueLen() < MAX_CLIENT_QUEUE_LEN &&
            isLogSubscriber(client.id()))
        {
            client.text(payload);
        }
    }
}

void WebInterface::handleWsEvent(AsyncWebSocketClient *const client, const AwsEventType type,
                                 void *const arg, uint8_t *const data, const size_t len)
{
    // shortcut: ESPAsyncWebServer 3.6.0 appends to _clients before invoking onEvent; upgrade upstream if concurrent connect vs cleanup races appear
    if (type == WS_EVT_CONNECT)
    {
        std::lock_guard<std::recursive_mutex> lock(wsMutex);
        const uint32_t freeHeap = ESP.getFreeHeap();
        if (freeHeap < MIN_SAFE_HEAP_BYTES)
        {
            webLog.printf("[WEBSOCKET] Rejected client %u: Low heap (%u bytes)\n", client->id(), freeHeap);
            client->close(1013, "Server busy (Low memory)");
            return;
        }

        size_t activeCount = 0;
        uint32_t staleClientId = 0;
        const uint32_t now = millis();
        for (const auto &entry : activeClients)
        {
            if (entry.id != 0)
            {
                ++activeCount;
                if (staleClientId == 0 && entry.lastSeenMs > 0 && (now - entry.lastSeenMs > 35000))
                {
                    staleClientId = entry.id;
                }
            }
        }

        if (activeCount >= MAX_WS_CLIENTS)
        {
            if (staleClientId != 0)
            {
                webLog.printf("[WEBSOCKET] Evicting stale client %u for incoming client %u\n",
                              staleClientId, client->id());
                ws.close(staleClientId, 1000, "Evicted for active user");
                unregisterClient(staleClientId);
            }
            else
            {
                webLog.printf("[WEBSOCKET] Rejected client %u: Capacity reached (%u clients)\n",
                              client->id(), static_cast<unsigned int>(activeCount));
                client->close(1013, "Maximum clients connected");
                return;
            }
        }

        client->setCloseClientOnQueueFull(false);
        registerClient(client->id());

        webLog.printf("[WEBSOCKET] Client connected (ID: %u, IP: %s)\n",
                      client->id(), client->remoteIP().toString().c_str());
    }
    else if (type == WS_EVT_DISCONNECT)
    {
        std::lock_guard<std::recursive_mutex> lock(wsMutex);
        webLog.printf("[WEBSOCKET] Client disconnected (ID: %u)\n", client->id());
        unregisterClient(client->id());
    }
    else if (type == WS_EVT_ERROR)
    {
        std::lock_guard<std::recursive_mutex> lock(wsMutex);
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
            if (!enqueueCommand(client->id(), data, len))
            {
                webLog.printf("[WEBSOCKET] Dropped command from client %u (len=%u)\n",
                              client->id(), static_cast<unsigned int>(len));
            }
        }
    }
}

void WebInterface::setupWifiAndDns()
{
    WiFi.persistent(false);
    WiFi.disconnect(true);
    WiFi.mode(WIFI_AP);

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
               {
        (void)srv;
        handleWsEvent(client, type, arg, data, len); });
    server.addHandler(&ws);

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
    // shortcut: drains up to 4 DNS queries per 50 ms tick, move to faster loop if captive portal resolution lags
    for (size_t i = 0; i < 4; ++i)
    {
        dnsServer.processNextRequest();
    }

    const uint32_t now = millis();
    const uint32_t freeHeap = ESP.getFreeHeap();

    std::lock_guard<std::recursive_mutex> lock(wsMutex);

    if (now - lastPingMs >= PING_INTERVAL_MS)
    {
        lastPingMs = now;
        if (ws.count() > 0)
        {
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
    processPendingCommands();
    sendPendingInitialStates();
    cleanupClientsAndLogs();
    game.flushPersistence();

    const GameState currentState = game.getGameState();
    const GameMode currentMode = game.getGameMode();
    const uint16_t scoreP1 = game.getScoreP1();
    const uint16_t scoreP2 = game.getScoreP2();

    if (currentState != lastGameState)
    {
        if (currentState == PLAYING)
        {
            broadcastWs(WebProtocol::buildGameStartJson(currentMode, game.getGameDurationMs()));
            lastScoreP1 = 0;
            lastScoreP2 = 0;
        }
        else if (currentState == GAME_OVER || currentState == COOLDOWN ||
                 (currentState == IDLE && lastGameState == PLAYING))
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

    sendDiagStateToSubscribers(false);
}
