#include "web/WebProtocol.h"

#include <ArduinoJson.h>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "config.h"

static String formatHexColor(const uint32_t color)
{
    char buf[10];
    snprintf(buf, sizeof(buf), "#%06lX", static_cast<unsigned long>(color & 0xFFFFFF));
    return String(buf);
}

static uint32_t parseHexColor(const char *const hexStr)
{
    if (hexStr == nullptr)
    {
        return 0;
    }
    const char *ptr = hexStr;
    if (ptr[0] == '#')
    {
        ptr++;
    }
    if (strlen(ptr) < 6)
    {
        return 0;
    }
    return static_cast<uint32_t>(strtoul(ptr, nullptr, 16));
}

String WebProtocol::buildScoreJson(const uint16_t scoreP1, const uint16_t scoreP2)
{
    JsonDocument doc;
    doc["action"] = "update counter";
    doc["scoreP1"] = scoreP1;
    doc["scoreP2"] = scoreP2;

    String output;
    serializeJson(doc, output);
    return output;
}

String WebProtocol::buildGameStartJson(const GameMode mode, const uint32_t durationMs)
{
    JsonDocument doc;
    doc["action"] = "start game";
    doc["mode"] = (mode == SINGLE_PLAYER) ? "single" : "multi";
    doc["durationMs"] = durationMs;

    String output;
    serializeJson(doc, output);
    return output;
}

String WebProtocol::buildGameOverJson(const GameLogic &game)
{
    const bool isDefaultTime = (game.getGameDurationMs() == DEFAULT_MATCH_DURATION_MS);
    JsonDocument doc;
    doc["action"] = "end of game";
    doc["mode"] = (game.getGameMode() == SINGLE_PLAYER) ? "single" : "multi";
    doc["hasPlayedGame"] = game.getHasPlayedGame();
    doc["finalScoreP1"] = game.getScoreP1();
    doc["finalScoreP2"] = game.getScoreP2();
    doc["isDefaultTime"] = isDefaultTime;

    const std::array<HighscoreEntry, NUM_HIGHSCORES> highscores = game.getHighscoresCopy(isDefaultTime);
    JsonArray hsArray = doc["highscoreList"].to<JsonArray>();
    for (size_t i = 0; i < NUM_HIGHSCORES; ++i)
    {
        JsonObject player = hsArray.add<JsonObject>();
        player["playerName"] = highscores[i].name;
        player["counterValue"] = highscores[i].score;
    }

    String output;
    serializeJson(doc, output);
    return output;
}

String WebProtocol::buildConfigJson(const GameSettings &settings)
{
    JsonDocument doc;
    doc["action"] = "config_data";
    doc["gameDurationMs"] = settings.gameDurationMs;
    doc["autoStartEnabled"] = settings.autoStartEnabled;
    doc["autoStartIntervalMs"] = settings.autoStartIntervalMs;
    doc["colorStartAnim"] = formatHexColor(settings.colorStartAnim);
    doc["colorP1"] = formatHexColor(settings.colorP1);
    doc["colorP2"] = formatHexColor(settings.colorP2);
    doc["colorP1Ripple"] = formatHexColor(settings.colorP1Ripple);
    doc["colorP2Ripple"] = formatHexColor(settings.colorP2Ripple);
    doc["brightness"] = settings.brightness;
    doc["idleAnimEnabled"] = settings.idleAnimEnabled;
    doc["idleAnimTimeoutMs"] = settings.idleAnimTimeoutMs;
    doc["idleAnimStyle"] = (settings.idleAnimStyle == IDLE_ANIM_STARFIELD) ? "starfield" : "rainbow";

    String output;
    serializeJson(doc, output);
    return output;
}

String WebProtocol::buildDiagStateJson(const SensorState &sensors, const LedDriver &leds,
                                       const GameLogic &game, const HeartbeatLed &heartbeat)
{
    static const char *const STATE_NAMES[] = {"IDLE", "START_ANIM", "PLAYING", "GAME_OVER", "COOLDOWN"};
    const size_t stateIdx = static_cast<size_t>(game.getGameState());
    const char *const stateName = (stateIdx < (sizeof(STATE_NAMES) / sizeof(STATE_NAMES[0])))
                                      ? STATE_NAMES[stateIdx]
                                      : "UNKNOWN";

    std::array<uint32_t, NUM_FIELDS> ledColors{};
    leds.copyFrontBuffer(ledColors);

    char hwMask[NUM_FIELDS + 1]{};
    char simMask[NUM_FIELDS + 1]{};
    for (size_t i = 0; i < NUM_FIELDS; ++i)
    {
        hwMask[i] = sensors.isHardwarePressed(static_cast<uint8_t>(i)) ? '1' : '0';
        simMask[i] = sensors.isVirtualPressed(static_cast<uint8_t>(i)) ? '1' : '0';
    }
    hwMask[NUM_FIELDS] = '\0';
    simMask[NUM_FIELDS] = '\0';

    JsonDocument doc;
    doc["action"] = "diag_state";
    doc["rows"] = NUM_ROWS;
    doc["cols"] = NUM_COLUMNS;
    doc["state"] = stateName;
    doc["err"] = heartbeat.getError();
    doc["hw"] = hwMask;
    doc["sim"] = simMask;

    JsonArray colorsArr = doc["colors"].to<JsonArray>();
    for (size_t i = 0; i < NUM_FIELDS; ++i)
    {
        colorsArr.add(ledColors[i]);
    }

    String output;
    serializeJson(doc, output);
    return output;
}

WebCommandResult WebProtocol::handleCommand(const uint8_t *const data, const size_t len,
                                            GameLogic &game, SensorState &sensors, WebLogClass &webLog)
{
    WebCommandResult result;
    JsonDocument doc;
    const DeserializationError error = deserializeJson(doc, data, len);

    if (error)
    {
        webLog.print("[ERROR] Failed to deserialize WebSocket JSON packet\n");
        return result;
    }

    const char *const action = doc["action"];
    if (action == nullptr)
    {
        return result;
    }

    if (strcmp(action, "set name") == 0)
    {
        if (!doc["index"].is<int>() || !doc["playerName"].is<const char *>())
        {
            webLog.print("[WARNING] Rejected 'set name': missing or invalid fields\n");
            return result;
        }
        const int index = doc["index"].as<int>();
        const char *const newName = doc["playerName"].as<const char *>();
        const bool isDefaultTime = doc["isDefaultTime"].is<bool>()
                                       ? doc["isDefaultTime"].as<bool>()
                                       : (game.getGameDurationMs() == DEFAULT_MATCH_DURATION_MS);
        if (game.updateHighscoreName(index, newName, isDefaultTime))
        {
            result.broadcastMessage = buildGameOverJson(game);
        }
    }
    else if (strcmp(action, "get_logs") == 0)
    {
        result.subscribeLogs = true;
        result.sendDiagSnapshot = true;
        result.directReply = webLog.getLogsJson();
    }
    else if (strcmp(action, "sim_sensor") == 0)
    {
        if (doc["field"].is<int>() && doc["pressed"].is<bool>())
        {
            const int field = doc["field"].as<int>();
            const bool pressed = doc["pressed"].as<bool>();
            if (field >= 0 && field < static_cast<int>(NUM_FIELDS))
            {
                sensors.setVirtualPressed(static_cast<uint8_t>(field), pressed);
                result.sendDiagSnapshot = true;
            }
        }
    }
    else if (strcmp(action, "sim_clear") == 0)
    {
        sensors.clearVirtual();
        result.sendDiagSnapshot = true;
    }
    else if (strcmp(action, "get_config") == 0)
    {
        result.directReply = buildConfigJson(game.getSettings());
    }
    else if (strcmp(action, "set_config") == 0)
    {
        if (!doc["gameDurationMs"].isNull())
        {
            game.applyNewDuration(doc["gameDurationMs"]);
        }
        GameSettings newSettings = game.getSettings();
        if (!doc["autoStartEnabled"].isNull() || !doc["autoStartIntervalMs"].isNull())
        {
            const bool autoEnabled = doc["autoStartEnabled"].isNull()
                                         ? newSettings.autoStartEnabled
                                         : doc["autoStartEnabled"].as<bool>();
            const uint32_t autoInterval = doc["autoStartIntervalMs"].isNull()
                                              ? newSettings.autoStartIntervalMs
                                              : doc["autoStartIntervalMs"].as<uint32_t>();
            game.setAutoStart(autoEnabled, autoInterval);
        }
        if (!doc["colorStartAnim"].isNull())
        {
            newSettings.colorStartAnim = parseHexColor(doc["colorStartAnim"]);
        }
        if (!doc["colorP1"].isNull())
        {
            newSettings.colorP1 = parseHexColor(doc["colorP1"]);
        }
        if (!doc["colorP2"].isNull())
        {
            newSettings.colorP2 = parseHexColor(doc["colorP2"]);
        }
        if (!doc["colorP1Ripple"].isNull())
        {
            newSettings.colorP1Ripple = parseHexColor(doc["colorP1Ripple"]);
        }
        if (!doc["colorP2Ripple"].isNull())
        {
            newSettings.colorP2Ripple = parseHexColor(doc["colorP2Ripple"]);
        }
        game.setColors(newSettings.colorStartAnim, newSettings.colorP1,
                       newSettings.colorP2, newSettings.colorP1Ripple,
                       newSettings.colorP2Ripple);
        if (doc["brightness"].is<int>())
        {
            const int rawBrightness = doc["brightness"].as<int>();
            if (rawBrightness >= 0 && rawBrightness <= 255)
            {
                game.setBrightness(static_cast<uint8_t>(rawBrightness));
            }
        }
        if (!doc["idleAnimEnabled"].isNull() || !doc["idleAnimTimeoutMs"].isNull() || !doc["idleAnimStyle"].isNull())
        {
            const bool idleEnabled = doc["idleAnimEnabled"].is<bool>()
                                         ? doc["idleAnimEnabled"].as<bool>()
                                         : newSettings.idleAnimEnabled;
            const uint32_t idleTimeoutMs = doc["idleAnimTimeoutMs"].is<uint32_t>()
                                               ? doc["idleAnimTimeoutMs"].as<uint32_t>()
                                               : newSettings.idleAnimTimeoutMs;
            IdleAnimationStyle idleStyle = newSettings.idleAnimStyle;
            if (doc["idleAnimStyle"].is<const char *>())
            {
                const char *const styleStr = doc["idleAnimStyle"].as<const char *>();
                if (strcmp(styleStr, "starfield") == 0)
                {
                    idleStyle = IDLE_ANIM_STARFIELD;
                }
                else if (strcmp(styleStr, "rainbow") == 0)
                {
                    idleStyle = IDLE_ANIM_RAINBOW;
                }
            }
            game.setIdleAnimation(idleEnabled, idleTimeoutMs, idleStyle);
        }
        if (game.getGameState() == IDLE)
        {
            result.broadcastMessage = buildGameOverJson(game);
        }
        webLog.print("[WEB] Applied new configuration settings\n");
    }
    else if (strcmp(action, "start_single") == 0)
    {
        game.requestStartGame(SINGLE_PLAYER);
    }
    else if (strcmp(action, "start_multi") == 0)
    {
        game.requestStartGame(MULTI_PLAYER);
    }
    else if (strcmp(action, "abort_game") == 0)
    {
        game.requestAbortGame();
    }
    else if (strcmp(action, "reset_highscore") == 0)
    {
        game.reset60sHighscore();
        result.broadcastMessage = buildGameOverJson(game);
    }

    return result;
}
