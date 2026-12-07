#include "game/GameLogic.h"
#include "game/GameRenderer.h"
#include "web/WebLog.h"

GameLogic::GameLogic(const SensorState &sensorState, LedDriver &ledDriver)
    : sensors(sensorState), leds(ledDriver) {}

void GameLogic::init()
{
    std::lock_guard<std::mutex> lock(stateMutex);
    settingsManager.load();
    leds.setBrightness(settingsManager.getCopy().brightness);
    highscoreManager.load();
    activeMatchDurationMs = settingsManager.getCopy().gameDurationMs;
    pendingDurationMs = 0;
    lastCompletedMode = SINGLE_PLAYER;
    lastCompletedScoreP1 = 0;
    lastCompletedScoreP2 = 0;
    hasPlayedGame = false;
    cooldownStartTime = millis();
    idleActivityTime = cooldownStartTime;
    idleAnimActive = false;
    for (uint8_t i = 0; i < NUM_FIELDS; ++i)
    {
        prevSensors[i] = sensors.isPressed(i);
    }
}

void GameLogic::enterIdleState(const uint32_t currentTime)
{
    if (pendingDurationMs != 0)
    {
        if (pendingDurationMs != DEFAULT_MATCH_DURATION_MS)
        {
            highscoreManager.clearDynamicHighscores();
        }
        WebLog.printf("[GAME] Applied queued game duration: %u ms for next match\n",
                      pendingDurationMs);
        pendingDurationMs = 0;
    }

    activeMatchDurationMs = settingsManager.getCopy().gameDurationMs;
    for (uint8_t i = 0; i < NUM_FIELDS; ++i)
    {
        prevSensors[i] = sensors.isPressed(i);
    }
    cooldownStartTime = currentTime;
    idleActivityTime = currentTime;
    idleAnimActive = false;
    gameState = IDLE;
}

void GameLogic::abortActiveGame(const uint32_t currentTime, const char *const source)
{
    ripples = {};
    targetP1 = INVALID_TARGET;
    targetP2 = INVALID_TARGET;
    scoreP1 = lastCompletedScoreP1;
    scoreP2 = lastCompletedScoreP2;
    currentMode = lastCompletedMode;
    enterIdleState(currentTime);
    WebLog.printf("[GAME] Game aborted (%s) -> IDLE\n", source);
}

void GameLogic::set_next_target(const uint8_t player)
{
    uint8_t *const currentTarget = (player == 1) ? &targetP1 : &targetP2;
    uint8_t *const lastTarget = (player == 1) ? &lastP1 : &lastP2;

    const uint8_t colStart = (currentMode == SINGLE_PLAYER || player == 1)
                                 ? 0
                                 : static_cast<uint8_t>(NUM_COLUMNS / 2);
    const uint8_t colEnd = (currentMode == SINGLE_PLAYER || player == 2)
                               ? NUM_COLUMNS
                               : static_cast<uint8_t>(NUM_COLUMNS / 2);

    std::array<uint8_t, NUM_FIELDS> candidates{};
    size_t candidateCount = 0;

    for (size_t pass = 0; pass < 2 && candidateCount == 0; ++pass)
    {
        const bool requireUnpressed = (pass == 0);
        for (uint8_t r = 0; r < NUM_ROWS; ++r)
        {
            for (uint8_t c = colStart; c < colEnd; ++c)
            {
                const uint8_t field = static_cast<uint8_t>((r * NUM_COLUMNS) + c);
                if (field != *lastTarget && (!requireUnpressed || !sensors.isPressed(field)))
                {
                    candidates[candidateCount++] = field;
                }
            }
        }
    }

    const uint8_t nextField = (candidateCount > 0)
                                  ? candidates[esp_random() % candidateCount]
                                  : colStart;

    *currentTarget = nextField;
    *lastTarget = nextField;
    const GameSettings currentSettings = settingsManager.getCopy();
    const uint32_t targetColor = (currentMode == SINGLE_PLAYER || player == 1)
                                     ? currentSettings.colorP1
                                     : currentSettings.colorP2;
    WebLog.printf("[GAME] P%u target -> Box %u (R%u C%u, #%06lX)\n",
                  player, *currentTarget, *currentTarget / NUM_COLUMNS, *currentTarget % NUM_COLUMNS,
                  static_cast<unsigned long>(targetColor & 0xFFFFFF));
}

void GameLogic::run(const uint32_t currentTime)
{
    uint32_t remainingTimeMs = 0;
    {
        std::lock_guard<std::mutex> lock(stateMutex);

        if ((gameState == START_ANIM || gameState == PLAYING) && isGameAbortRequested())
        {
            abortActiveGame(currentTime, "button combo");
        }
        else
        {
            if (gameState == PLAYING && (currentTime - gameStartTime >= activeMatchDurationMs))
            {
                ripples = {};
                gameState = GAME_OVER;
            }

            switch (gameState)
            {
            case IDLE:
                handleIdleState(currentTime);
                break;
            case START_ANIM:
                handleStartAnimState(currentTime);
                break;
            case PLAYING:
                handlePlayingState(currentTime);
                break;
            case GAME_OVER:
                handleGameOverState(currentTime);
                break;
            case COOLDOWN:
                handleCooldownState(currentTime);
                break;
            }
        }

        if (gameState == PLAYING)
        {
            const uint32_t elapsed = currentTime - gameStartTime;
            remainingTimeMs = (activeMatchDurationMs > elapsed) ? (activeMatchDurationMs - elapsed) : 0;
        }
        else
        {
            remainingTimeMs = activeMatchDurationMs;
        }
    }

    const GameSettings renderSettings = settingsManager.getCopy();
    GameRenderer::render(leds, {gameState,
                                currentMode,
                                renderSettings,
                                currentTime,
                                startAnimStartTime,
                                targetP1,
                                targetP2,
                                scoreP1,
                                scoreP2,
                                remainingTimeMs,
                                idleAnimActive,
                                ripples});

    leds.commitFrame();
}

void GameLogic::handleIdleState(const uint32_t currentTime)
{
    bool anyRisingEdge = false;
    bool start0 = false;
    bool start7 = false;
    bool start15 = false;

    for (uint8_t i = 0; i < NUM_FIELDS; ++i)
    {
        const bool pressed = sensors.isPressed(i);
        const bool rising = pressed && !prevSensors[i];
        prevSensors[i] = pressed;

        if (rising)
        {
            anyRisingEdge = true;
            if (i == START_BUTTON_SINGLE)
            {
                start0 = true;
            }
            else if (i == START_BUTTON_MULTI_PRIMARY)
            {
                start7 = true;
            }
            else if (i == START_BUTTON_MULTI_SECONDARY)
            {
                start15 = true;
            }
        }
    }

    const GameSettings currentSettings = settingsManager.getCopy();
    const bool autoStart = currentSettings.autoStartEnabled &&
                           (currentTime - cooldownStartTime >= currentSettings.autoStartIntervalMs);

    if (idleAnimActive)
    {
        if (!currentSettings.idleAnimEnabled)
        {
            idleAnimActive = false;
        }
        else if (anyRisingEdge)
        {
            idleAnimActive = false;
            idleActivityTime = currentTime;
            WebLog.print("[GAME] Idle animation dismissed -> mode selection\n");
            return;
        }
        else if (!autoStart)
        {
            return;
        }
        else
        {
            idleAnimActive = false;
        }
    }

    if (start0 || start7 || start15 || autoStart)
    {
        idleAnimActive = false;
        targetP1 = INVALID_TARGET;
        targetP2 = INVALID_TARGET;
        lastP1 = INVALID_TARGET;
        lastP2 = INVALID_TARGET;
        ripples = {};

        activeMatchDurationMs = currentSettings.gameDurationMs;

        if (start0 || autoStart)
        {
            currentMode = SINGLE_PLAYER;
            if (start0)
            {
                lastP1 = START_BUTTON_SINGLE;
                WebLog.print("[GAME] Start Singleplayer (button 0)\n");
            }
            else
            {
                WebLog.print("[GAME] Auto-start Singleplayer (timer)\n");
            }
        }
        else
        {
            currentMode = MULTI_PLAYER;
            const uint8_t startBtn = start7 ? START_BUTTON_MULTI_PRIMARY : START_BUTTON_MULTI_SECONDARY;
            WebLog.printf("[GAME] Start Multiplayer (button %u)\n", startBtn);
            lastP2 = startBtn;
        }

        startAnimStartTime = currentTime;
        gameState = START_ANIM;
    }
    else if (anyRisingEdge)
    {
        idleActivityTime = currentTime;
    }
    else if (currentSettings.idleAnimEnabled &&
             (currentTime - idleActivityTime >= currentSettings.idleAnimTimeoutMs))
    {
        idleAnimActive = true;
        WebLog.print("[GAME] Inactivity timeout -> starting idle animation\n");
    }
}

void GameLogic::handleStartAnimState(const uint32_t currentTime)
{
    const uint32_t elapsed = currentTime - startAnimStartTime;
    if (elapsed < NUM_ROWS * START_ANIM_ROW_INTERVAL_MS)
    {
        return;
    }

    scoreP1 = 0;
    scoreP2 = 0;
    ripples = {};
    for (uint8_t i = 0; i < NUM_FIELDS; ++i)
    {
        prevSensors[i] = sensors.isPressed(i);
    }
    gameStartTime = currentTime;

    set_next_target(1);
    if (currentMode == MULTI_PLAYER)
    {
        set_next_target(2);
    }

    gameState = PLAYING;
    WebLog.printf("[GAME] Countdown complete -> PLAYING (mode=%s, duration=%lu ms)\n",
                  (currentMode == SINGLE_PLAYER) ? "SINGLE" : "MULTI",
                  static_cast<unsigned long>(activeMatchDurationMs));
}

void GameLogic::handlePlayingState(const uint32_t currentTime)
{
    for (RippleState &ripple : ripples)
    {
        if (ripple.active && (currentTime - ripple.startTime >= RIPPLE_ANIMATION_DURATION_MS))
        {
            ripple.active = false;
        }
    }

    if (targetP1 < NUM_FIELDS && sensors.isPressed(targetP1) && !prevSensors[targetP1])
    {
        const uint8_t hitBox = targetP1;
        if (scoreP1 < UINT16_MAX)
        {
            scoreP1 += 1;
        }
        WebLog.printf("[GAME] P1 HIT Box %u -> Score P1=%u (elapsed=%lu ms)\n",
                      hitBox, static_cast<unsigned int>(scoreP1),
                      static_cast<unsigned long>(currentTime - gameStartTime));
        ripples[0] = {true, hitBox, currentTime};
        set_next_target(1);
    }

    if (currentMode == MULTI_PLAYER && targetP2 < NUM_FIELDS &&
        sensors.isPressed(targetP2) && !prevSensors[targetP2])
    {
        const uint8_t hitBox = targetP2;
        if (scoreP2 < UINT16_MAX)
        {
            scoreP2 += 1;
        }
        WebLog.printf("[GAME] P2 HIT Box %u -> Score P1=%u P2=%u (elapsed=%lu ms)\n",
                      hitBox, static_cast<unsigned int>(scoreP1), static_cast<unsigned int>(scoreP2),
                      static_cast<unsigned long>(currentTime - gameStartTime));
        ripples[1] = {true, hitBox, currentTime};
        set_next_target(2);
    }

    for (uint8_t i = 0; i < NUM_FIELDS; ++i)
    {
        prevSensors[i] = sensors.isPressed(i);
    }
}

void GameLogic::handleGameOverState(const uint32_t currentTime)
{
    if (currentMode == SINGLE_PLAYER)
    {
        WebLog.printf("[GAME] Time up! Score: %u\n", static_cast<unsigned int>(scoreP1));
        highscoreManager.checkAndAdd(scoreP1, activeMatchDurationMs == DEFAULT_MATCH_DURATION_MS);
    }
    else
    {
        WebLog.printf("[GAME] Time up! P1: %u | P2: %u\n",
                      static_cast<unsigned int>(scoreP1), static_cast<unsigned int>(scoreP2));
    }

    lastCompletedMode = currentMode;
    lastCompletedScoreP1 = scoreP1;
    lastCompletedScoreP2 = scoreP2;
    hasPlayedGame = true;
    cooldownStartTime = currentTime;
    gameState = COOLDOWN;
}

void GameLogic::handleCooldownState(const uint32_t currentTime)
{
    if (currentTime - cooldownStartTime >= COOLDOWN_DURATION_MS)
    {
        enterIdleState(currentTime);
        WebLog.print("[GAME] Cooldown complete -> IDLE (ready: Box 0=Single, Box 7/15=Multi)\n");
    }
}

bool GameLogic::isGameAbortRequested() const
{
    if constexpr (NUM_FIELDS >= ABORT_COMBO_FIELDS.size())
    {
        return sensors.areAllPressed(ABORT_COMBO_FIELDS.data(), ABORT_COMBO_FIELDS.size());
    }
    return false;
}

GameState GameLogic::getGameState() const
{
    std::lock_guard<std::mutex> lock(stateMutex);
    return gameState;
}

GameMode GameLogic::getGameMode() const
{
    std::lock_guard<std::mutex> lock(stateMutex);
    return currentMode;
}

bool GameLogic::getHasPlayedGame() const
{
    std::lock_guard<std::mutex> lock(stateMutex);
    return hasPlayedGame;
}

uint16_t GameLogic::getScoreP1() const
{
    std::lock_guard<std::mutex> lock(stateMutex);
    return scoreP1;
}

uint16_t GameLogic::getScoreP2() const
{
    std::lock_guard<std::mutex> lock(stateMutex);
    return scoreP2;
}

uint32_t GameLogic::getGameStartTime() const
{
    std::lock_guard<std::mutex> lock(stateMutex);
    return gameStartTime;
}

GameSettings GameLogic::getSettings() const
{
    return settingsManager.getCopy();
}

uint32_t GameLogic::getGameDurationMs() const
{
    std::lock_guard<std::mutex> lock(stateMutex);
    if (gameState != IDLE)
    {
        return activeMatchDurationMs;
    }
    return settingsManager.getCopy().gameDurationMs;
}

std::array<HighscoreEntry, NUM_HIGHSCORES> GameLogic::getHighscoresCopy(const bool isDefaultTime) const
{
    return highscoreManager.getHighscoresCopy(isDefaultTime);
}

bool GameLogic::updateHighscoreName(const int index, const char *const newName, const bool isDefaultTime)
{
    return highscoreManager.updateHighscoreName(index, newName, isDefaultTime);
}

void GameLogic::applyNewDuration(const uint32_t newDuration)
{
    std::lock_guard<std::mutex> lock(stateMutex);
    const uint32_t previousDuration = settingsManager.getCopy().gameDurationMs;
    if (!settingsManager.setGameDuration(newDuration))
    {
        return;
    }

    if (gameState != IDLE)
    {
        pendingDurationMs = newDuration;
        WebLog.printf("[GAME] Match active (%u ms): new duration %u ms queued for next match\n",
                      activeMatchDurationMs, newDuration);
    }
    else
    {
        pendingDurationMs = 0;
        if (previousDuration != newDuration)
        {
            activeMatchDurationMs = newDuration;
            if (newDuration != DEFAULT_MATCH_DURATION_MS)
            {
                highscoreManager.clearDynamicHighscores();
            }
            WebLog.printf("[GAME] Applied new game duration: %u ms\n", newDuration);
        }
    }
}

void GameLogic::setAutoStart(const bool enabled, const uint32_t intervalMs)
{
    std::lock_guard<std::mutex> lock(stateMutex);
    const bool wasEnabled = settingsManager.getCopy().autoStartEnabled;
    if (!settingsManager.setAutoStart(enabled, intervalMs))
    {
        return;
    }

    if (enabled && !wasEnabled && gameState == IDLE)
    {
        cooldownStartTime = millis();
    }
}

void GameLogic::reset60sHighscore()
{
    highscoreManager.reset60sHighscore();
}

void GameLogic::flushPersistence()
{
    highscoreManager.flushIfDirty();
    settingsManager.flushIfDirty();
}

void GameLogic::setColors(const uint32_t startAnim, const uint32_t p1, const uint32_t p2,
                          const uint32_t p1Ripple, const uint32_t p2Ripple)
{
    settingsManager.setColors(startAnim, p1, p2, p1Ripple, p2Ripple);
}

void GameLogic::setBrightness(const uint8_t brightness)
{
    if (settingsManager.setBrightness(brightness))
    {
        leds.setBrightness(brightness);
    }
}

void GameLogic::setIdleAnimation(const bool enabled, const uint32_t timeoutMs, const IdleAnimationStyle style)
{
    std::lock_guard<std::mutex> lock(stateMutex);
    const bool wasEnabled = settingsManager.getCopy().idleAnimEnabled;
    if (!settingsManager.setIdleAnimation(enabled, timeoutMs, style))
    {
        return;
    }

    if (!enabled && idleAnimActive)
    {
        idleAnimActive = false;
    }
    else if (enabled && !wasEnabled && gameState == IDLE)
    {
        idleActivityTime = millis();
    }
}

bool GameLogic::requestStartGame(const GameMode mode)
{
    std::lock_guard<std::mutex> lock(stateMutex);
    if (gameState != IDLE)
    {
        WebLog.print("[GAME] Remote start ignored: state is not IDLE\n");
        return false;
    }

    idleAnimActive = false;
    targetP1 = INVALID_TARGET;
    targetP2 = INVALID_TARGET;
    lastP1 = INVALID_TARGET;
    lastP2 = INVALID_TARGET;
    ripples = {};
    activeMatchDurationMs = settingsManager.getCopy().gameDurationMs;
    currentMode = mode;
    startAnimStartTime = millis();
    gameState = START_ANIM;
    WebLog.printf("[GAME] Start %s (remote)\n",
                  (mode == SINGLE_PLAYER) ? "Singleplayer" : "Multiplayer");
    return true;
}

bool GameLogic::requestAbortGame()
{
    std::lock_guard<std::mutex> lock(stateMutex);
    if (gameState != START_ANIM && gameState != PLAYING)
    {
        return false;
    }

    abortActiveGame(millis(), "web");
    return true;
}
