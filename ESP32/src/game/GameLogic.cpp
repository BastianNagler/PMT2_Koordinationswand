#include "game/GameLogic.h"
#include "game/GameRenderer.h"
#include "web/WebLog.h"

static constexpr uint8_t INVALID_TARGET = 99;

GameLogic::GameLogic(const SensorState &sensorState, LedDriver &ledDriver)
    : sensors(sensorState), leds(ledDriver) {}

void GameLogic::init()
{
    std::lock_guard<std::mutex> lock(stateMutex);
    highscoreManager.load();
    activeMatchDurationMs = settings.gameDurationMs;
    pendingDurationMs = 0;
    cooldownStartTime = millis();
}

uint8_t GameLogic::getRandomGenerator(const uint8_t min, const uint8_t max) const
{
    if (min >= max)
    {
        return min;
    }
    return static_cast<uint8_t>(esp_random() % (max - min) + min);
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
                                  ? candidates[getRandomGenerator(0, static_cast<uint8_t>(candidateCount))]
                                  : colStart;

    *currentTarget = nextField;
    *lastTarget = nextField;
    const uint32_t targetColor = (currentMode == SINGLE_PLAYER || player == 1)
                                     ? settings.colorP1
                                     : settings.colorP2;
    WebLog.printf("[GAME] P%u target -> Box %u (R%u C%u, #%06lX)\n",
                  player, *currentTarget, *currentTarget / NUM_COLUMNS, *currentTarget % NUM_COLUMNS,
                  static_cast<unsigned long>(targetColor & 0xFFFFFF));
}

void GameLogic::run(const uint32_t currentTime)
{
    {
        std::lock_guard<std::mutex> lock(stateMutex);

        if ((gameState == START_ANIM || gameState == PLAYING) && isGameAbortRequested())
        {
            WebLog.print("[GAME] Game aborted by user\n");
            ripples = {};
            gameState = GAME_OVER;
        }
        else if (gameState == PLAYING && (currentTime - gameStartTime >= activeMatchDurationMs))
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

    GameRenderer::render(leds, {gameState,
                                currentMode,
                                settings,
                                currentTime,
                                startAnimStartTime,
                                targetP1,
                                targetP2,
                                scoreP1,
                                scoreP2,
                                ripples});

    leds.commitFrame();
}

void GameLogic::handleIdleState(const uint32_t currentTime)
{
    const bool pressed0 = sensors.isPressed(START_BUTTON_SINGLE);
    const bool pressed7 = (NUM_FIELDS > START_BUTTON_MULTI_PRIMARY)
                              ? sensors.isPressed(START_BUTTON_MULTI_PRIMARY)
                              : false;
    const bool pressed15 = (NUM_FIELDS > START_BUTTON_MULTI_SECONDARY)
                               ? sensors.isPressed(START_BUTTON_MULTI_SECONDARY)
                               : false;

    const bool start0 = pressed0 && !prevStart0;
    const bool start7 = pressed7 && !prevStart7;
    const bool start15 = pressed15 && !prevStart15;

    prevStart0 = pressed0;
    prevStart7 = pressed7;
    prevStart15 = pressed15;

    const bool autoStart = settings.autoStartEnabled &&
                           (currentTime - cooldownStartTime >= settings.autoStartIntervalMs);

    if (start0 || start7 || start15 || autoStart)
    {
        scoreP1 = 0;
        scoreP2 = 0;
        targetP1 = INVALID_TARGET;
        targetP2 = INVALID_TARGET;
        lastP1 = INVALID_TARGET;
        lastP2 = INVALID_TARGET;
        ripples = {};

        activeMatchDurationMs = settings.gameDurationMs;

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
}

void GameLogic::handleStartAnimState(const uint32_t currentTime)
{
    const uint32_t elapsed = currentTime - startAnimStartTime;
    if (elapsed < NUM_ROWS * START_ANIM_ROW_INTERVAL_MS)
    {
        return;
    }

    ripples = {};
    for (uint8_t i = 0; i < NUM_FIELDS; ++i)
    {
        prevPlayingSensors[i] = sensors.isPressed(i);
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

    if (targetP1 < NUM_FIELDS && sensors.isPressed(targetP1) && !prevPlayingSensors[targetP1])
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
        sensors.isPressed(targetP2) && !prevPlayingSensors[targetP2])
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
        prevPlayingSensors[i] = sensors.isPressed(i);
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

    cooldownStartTime = currentTime;
    gameState = COOLDOWN;
}

void GameLogic::handleCooldownState(const uint32_t currentTime)
{
    if (currentTime - cooldownStartTime >= COOLDOWN_DURATION_MS)
    {

        if (pendingDurationMs != 0)
        {
            settings.gameDurationMs = pendingDurationMs;
            if (settings.gameDurationMs != DEFAULT_MATCH_DURATION_MS)
            {
                highscoreManager.clearDynamicHighscores();
            }
            WebLog.printf("[GAME] Applied queued game duration: %u ms for next match\n",
                          settings.gameDurationMs);
            pendingDurationMs = 0;
        }

        activeMatchDurationMs = settings.gameDurationMs;
        prevStart0 = sensors.isPressed(START_BUTTON_SINGLE);
        prevStart7 = (NUM_FIELDS > START_BUTTON_MULTI_PRIMARY)
                         ? sensors.isPressed(START_BUTTON_MULTI_PRIMARY)
                         : false;
        prevStart15 = (NUM_FIELDS > START_BUTTON_MULTI_SECONDARY)
                          ? sensors.isPressed(START_BUTTON_MULTI_SECONDARY)
                          : false;
        gameState = IDLE;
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
    std::lock_guard<std::mutex> lock(stateMutex);
    GameSettings copy = settings;
    if (pendingDurationMs != 0)
    {
        copy.gameDurationMs = pendingDurationMs;
    }
    return copy;
}

uint32_t GameLogic::getGameDurationMs() const
{
    std::lock_guard<std::mutex> lock(stateMutex);
    if (gameState != IDLE)
    {
        return activeMatchDurationMs;
    }
    return (pendingDurationMs != 0) ? pendingDurationMs : settings.gameDurationMs;
}

std::array<HighscoreEntry, NUM_HIGHSCORES> GameLogic::getHighscoresCopy(const bool isDefaultTime) const
{
    std::lock_guard<std::mutex> lock(stateMutex);
    return highscoreManager.getHighscoresCopy(isDefaultTime);
}

void GameLogic::updateHighscoreName(const int index, const char *const newName, const bool isDefaultTime)
{
    std::lock_guard<std::mutex> lock(stateMutex);
    highscoreManager.updateHighscoreName(index, newName, isDefaultTime);
}

void GameLogic::applyNewDuration(const uint32_t newDuration)
{
    std::lock_guard<std::mutex> lock(stateMutex);
    if (newDuration < MIN_MATCH_DURATION_MS || newDuration > MAX_MATCH_DURATION_MS)
    {
        WebLog.printf("[ERROR] applyNewDuration: invalid duration %u ms rejected\n", newDuration);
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
        if (settings.gameDurationMs != newDuration)
        {
            settings.gameDurationMs = newDuration;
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
    if (intervalMs < MIN_MATCH_DURATION_MS || intervalMs > MAX_MATCH_DURATION_MS)
    {
        WebLog.printf("[ERROR] setAutoStart: invalid interval %u ms rejected\n", intervalMs);
        return;
    }

    if (enabled && !settings.autoStartEnabled && gameState == IDLE)
    {
        cooldownStartTime = millis();
    }

    settings.autoStartEnabled = enabled;
    settings.autoStartIntervalMs = intervalMs;
    WebLog.printf("[GAME] Auto-start %s (interval=%u ms)\n",
                  enabled ? "ENABLED" : "DISABLED", intervalMs);
}

void GameLogic::reset60sHighscore()
{
    std::lock_guard<std::mutex> lock(stateMutex);
    highscoreManager.reset60sHighscore();
}

void GameLogic::flushHighscores()
{
    highscoreManager.flushIfDirty();
}

void GameLogic::setColors(const uint32_t startAnim, const uint32_t p1, const uint32_t p2,
                          const uint32_t p1Ripple, const uint32_t p2Ripple)
{
    std::lock_guard<std::mutex> lock(stateMutex);
    settings.colorStartAnim = startAnim;
    settings.colorP1 = p1;
    settings.colorP2 = p2;
    settings.colorP1Ripple = p1Ripple;
    settings.colorP2Ripple = p2Ripple;
    WebLog.printf("[GAME] Colors set: Start=#%06lX P1=#%06lX P2=#%06lX Ripple1=#%06lX Ripple2=#%06lX\n",
                  static_cast<unsigned long>(startAnim & 0xFFFFFF),
                  static_cast<unsigned long>(p1 & 0xFFFFFF),
                  static_cast<unsigned long>(p2 & 0xFFFFFF),
                  static_cast<unsigned long>(p1Ripple & 0xFFFFFF),
                  static_cast<unsigned long>(p2Ripple & 0xFFFFFF));
}
