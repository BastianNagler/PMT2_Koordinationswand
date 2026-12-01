#include "game/GameLogic.h"
#include <cmath>
#include "web/WebLog.h"

static constexpr uint8_t INVALID_TARGET = 99;

GameLogic::GameLogic(const SensorState& sensorState, LedDriver& ledDriver)
    : sensors(sensorState), leds(ledDriver) {}

void GameLogic::init() {
    std::lock_guard<std::mutex> lock(stateMutex);
    highscoreManager.load();
    activeMatchDurationMs = settings.gameDurationMs;
    pendingDurationMs = 0;
    cooldownStartTime = millis();
}

uint8_t GameLogic::getRandomGenerator(const uint8_t min, const uint8_t max) const {
    if (min >= max) {
        return min;
    }
    return static_cast<uint8_t>(esp_random() % (max - min) + min);
}

void GameLogic::set_next_target(const uint8_t player) {
    uint8_t nextField = 0;
    uint8_t* const currentTarget = (player == 1) ? &targetP1 : &targetP2;
    uint8_t* const lastTarget = (player == 1) ? &lastP1 : &lastP2;
    uint32_t targetColor = 0;

    do {
        if (currentMode == SINGLE_PLAYER) {
            targetColor = settings.colorP1;
            nextField = getRandomGenerator(0, NUM_FIELDS);
        } else {
            targetColor = (player == 1) ? settings.colorP1 : settings.colorP2;
            const uint8_t randRow = getRandomGenerator(0, NUM_ROWS);
            const uint8_t randCol = (player == 1)
                                        ? getRandomGenerator(0, NUM_COLUMNS / 2)
                                        : getRandomGenerator(NUM_COLUMNS / 2, NUM_COLUMNS);
            nextField = static_cast<uint8_t>((randRow * NUM_COLUMNS) + randCol);
        }
    } while (NUM_FIELDS > 1 && nextField == *lastTarget);

    *currentTarget = nextField;
    *lastTarget = nextField;
    leds.set_rgb(targetColor, *currentTarget);
    WebLog.printf("[GAME] P%u target -> Box %u (R%u C%u, #%06lX)\n",
                  player, *currentTarget, *currentTarget / NUM_COLUMNS, *currentTarget % NUM_COLUMNS,
                  static_cast<unsigned long>(targetColor & 0xFFFFFF));
}

void GameLogic::run(const uint32_t currentTime) {
    {
        std::lock_guard<std::mutex> lock(stateMutex);

        if ((gameState == START_ANIM || gameState == PLAYING) && isGameAbortRequested()) {
            WebLog.print("[GAME] Game aborted by user\n");
            ripples = {};
            gameState = GAME_OVER;
        } else if (gameState == PLAYING && (currentTime - gameStartTime >= activeMatchDurationMs)) {
            ripples = {};
            gameState = GAME_OVER;
        }

        switch (gameState) {
            case IDLE:       handleIdleState(currentTime);      break;
            case START_ANIM: handleStartAnimState(currentTime); break;
            case PLAYING:    handlePlayingState(currentTime);   break;
            case GAME_OVER:  handleGameOverState(currentTime);  break;
            case COOLDOWN:   handleCooldownState(currentTime);  break;
        }
    }

    leds.commitFrame();
}

void GameLogic::handleIdleState(const uint32_t currentTime) {
    leds.clear();
    if (((currentTime / IDLE_BLINK_INTERVAL_MS) % 2) == 0) {
        leds.set_rgb(settings.colorP1, START_BUTTON_SINGLE);
        if (NUM_FIELDS > START_BUTTON_MULTI_PRIMARY) {
            leds.set_rgb(settings.colorP2, START_BUTTON_MULTI_PRIMARY);
        }
        if (NUM_FIELDS > START_BUTTON_MULTI_SECONDARY) {
            leds.set_rgb(settings.colorP2, START_BUTTON_MULTI_SECONDARY);
        }
    }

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

    if (start0 || start7 || start15 || autoStart) {
        scoreP1 = 0;
        scoreP2 = 0;
        targetP1 = INVALID_TARGET;
        targetP2 = INVALID_TARGET;
        lastP1 = INVALID_TARGET;
        lastP2 = INVALID_TARGET;
        ripples = {};

        activeMatchDurationMs = settings.gameDurationMs;

        leds.clear();

        if (start0 || autoStart) {
            currentMode = SINGLE_PLAYER;
            if (start0) {
                lastP1 = START_BUTTON_SINGLE;
                WebLog.print("[GAME] Start Singleplayer (button 0)\n");
            } else {
                WebLog.print("[GAME] Auto-start Singleplayer (timer)\n");
            }
        } else {
            currentMode = MULTI_PLAYER;
            const uint8_t startBtn = start7 ? START_BUTTON_MULTI_PRIMARY : START_BUTTON_MULTI_SECONDARY;
            WebLog.printf("[GAME] Start Multiplayer (button %u)\n", startBtn);
            lastP2 = startBtn;
        }

        startAnimStartTime = currentTime;
        gameState = START_ANIM;
    }
}

void GameLogic::handleStartAnimState(const uint32_t currentTime) {
    const uint32_t elapsed = currentTime - startAnimStartTime;
    const uint32_t maxElapsed = NUM_ROWS * START_ANIM_ROW_INTERVAL_MS;

    if (elapsed < maxElapsed) {
        const uint8_t rowsToLight = (elapsed / START_ANIM_ROW_INTERVAL_MS + 1 > NUM_ROWS)
                                        ? NUM_ROWS
                                        : static_cast<uint8_t>(elapsed / START_ANIM_ROW_INTERVAL_MS + 1);

        for (uint8_t r = 0; r < rowsToLight; ++r) {
            for (uint8_t c = 0; c < NUM_COLUMNS; ++c) {
                leds.set_rgb(settings.colorStartAnim, static_cast<uint8_t>(r * NUM_COLUMNS + c));
            }
        }
    } else {
        leds.clear();
        ripples = {};
        gameStartTime = currentTime;

        set_next_target(1);
        if (currentMode == MULTI_PLAYER) {
            set_next_target(2);
        }

        gameState = PLAYING;
        WebLog.printf("[GAME] Countdown complete -> PLAYING (mode=%s, duration=%lu ms)\n",
                      (currentMode == SINGLE_PLAYER) ? "SINGLE" : "MULTI",
                      static_cast<unsigned long>(activeMatchDurationMs));
    }
}

void GameLogic::handlePlayingState(const uint32_t currentTime) {
    if (targetP1 < NUM_FIELDS && sensors.isPressed(targetP1)) {
        const uint8_t hitBox = targetP1;
        scoreP1 += 1;
        WebLog.printf("[GAME] P1 HIT Box %u -> Score P1=%u (elapsed=%lu ms)\n",
                      hitBox, scoreP1, static_cast<unsigned long>(currentTime - gameStartTime));
        ripples[0] = {true, hitBox, currentTime};
        set_next_target(1);
    }

    if (currentMode == MULTI_PLAYER && targetP2 < NUM_FIELDS && sensors.isPressed(targetP2)) {
        const uint8_t hitBox = targetP2;
        scoreP2 += 1;
        WebLog.printf("[GAME] P2 HIT Box %u -> Score P1=%u P2=%u (elapsed=%lu ms)\n",
                      hitBox, scoreP1, scoreP2, static_cast<unsigned long>(currentTime - gameStartTime));
        ripples[1] = {true, hitBox, currentTime};
        set_next_target(2);
    }

    leds.clear();
    updateRipples(currentTime);
    if (targetP1 < NUM_FIELDS) {
        leds.set_rgb(settings.colorP1, targetP1);
    }
    if (currentMode == MULTI_PLAYER && targetP2 < NUM_FIELDS) {
        leds.set_rgb(settings.colorP2, targetP2);
    }
}

void GameLogic::updateRipples(const uint32_t currentTime) {
    for (size_t p = 0; p < ripples.size(); ++p) {
        RippleState& ripple = ripples[p];
        if (!ripple.active) {
            continue;
        }

        const uint32_t elapsedTime = currentTime - ripple.startTime;
        if (elapsedTime >= RIPPLE_ANIMATION_DURATION_MS) {
            ripple.active = false;
            continue;
        }

        const float progress = static_cast<float>(elapsedTime) / static_cast<float>(RIPPLE_ANIMATION_DURATION_MS);
        const uint8_t originRow = static_cast<uint8_t>(ripple.origin / NUM_COLUMNS);
        const uint8_t originCol = static_cast<uint8_t>(ripple.origin % NUM_COLUMNS);
        const CRGB rippleBaseColor = (p == 0) ? CRGB(settings.colorP1Ripple) : CRGB(settings.colorP2Ripple);
        const float waveFront = progress * (NUM_COLUMNS / 1.5f);
        const uint8_t fadeOutAlpha = static_cast<uint8_t>(255 - static_cast<uint8_t>(progress * 255.0f));

        for (uint8_t i = 0; i < NUM_FIELDS; ++i) {
            const uint8_t col = static_cast<uint8_t>(i % NUM_COLUMNS);
            if (currentMode == MULTI_PLAYER &&
                ((p == 0 && col >= NUM_COLUMNS / 2) ||
                 (p == 1 && col < NUM_COLUMNS / 2))) {
                continue;
            }

            const int dist = abs(static_cast<int>(i / NUM_COLUMNS) - static_cast<int>(originRow)) +
                             abs(static_cast<int>(col) - static_cast<int>(originCol));
            const float delta = fabsf(static_cast<float>(dist) - waveFront);
            if (delta >= 1.5f) {
                continue;
            }

            const uint8_t brightness = static_cast<uint8_t>(255.0f * (1.5f - delta) / 1.5f);
            CRGB finalColor = rippleBaseColor;
            finalColor.nscale8(scale8(brightness, fadeOutAlpha));

            leds.set_rgb((static_cast<uint32_t>(finalColor.r) << 16) |
                         (static_cast<uint32_t>(finalColor.g) << 8) |
                          static_cast<uint32_t>(finalColor.b), i);
        }
    }
}

void GameLogic::handleGameOverState(const uint32_t currentTime) {
    if (currentMode == SINGLE_PLAYER) {
        WebLog.printf("[GAME] Time up! Score: %d\n", scoreP1);
        highscoreManager.checkAndAdd(scoreP1, activeMatchDurationMs == DEFAULT_MATCH_DURATION_MS);
    } else {
        WebLog.printf("[GAME] Time up! P1: %d | P2: %d\n", scoreP1, scoreP2);
    }

    displayWinnerScreen();
    cooldownStartTime = currentTime;
    gameState = COOLDOWN;
}

void GameLogic::handleCooldownState(const uint32_t currentTime) {
    if (currentTime - cooldownStartTime >= COOLDOWN_DURATION_MS) {
        leds.clear();

        if (pendingDurationMs != 0) {
            settings.gameDurationMs = pendingDurationMs;
            if (settings.gameDurationMs != DEFAULT_MATCH_DURATION_MS) {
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

bool GameLogic::isGameAbortRequested() const {
    if constexpr (NUM_FIELDS >= ABORT_COMBO_FIELDS.size()) {
        return sensors.areAllPressed(ABORT_COMBO_FIELDS.data(), ABORT_COMBO_FIELDS.size());
    }
    return false;
}

void GameLogic::displayWinnerScreen() {
    if (currentMode == SINGLE_PLAYER) {
        for (uint8_t i = 0; i < NUM_FIELDS; ++i) {
            leds.set_rgb(settings.colorP1, i);
        }
    } else {
        for (uint8_t i = 0; i < NUM_FIELDS; ++i) {
            const uint8_t col = static_cast<uint8_t>(i % NUM_COLUMNS);
            if (scoreP1 > scoreP2) {
                leds.set_rgb((col < NUM_COLUMNS / 2) ? settings.colorP1 : COLOR_OFF, i);
            } else if (scoreP2 > scoreP1) {
                leds.set_rgb((col >= NUM_COLUMNS / 2) ? settings.colorP2 : COLOR_OFF, i);
            } else {
                leds.set_rgb((col < NUM_COLUMNS / 2) ? settings.colorP1 : settings.colorP2, i);
            }
        }
    }
}

GameState GameLogic::getGameState() const {
    std::lock_guard<std::mutex> lock(stateMutex);
    return gameState;
}

GameMode GameLogic::getGameMode() const {
    std::lock_guard<std::mutex> lock(stateMutex);
    return currentMode;
}

uint8_t GameLogic::getScoreP1() const {
    std::lock_guard<std::mutex> lock(stateMutex);
    return scoreP1;
}

uint8_t GameLogic::getScoreP2() const {
    std::lock_guard<std::mutex> lock(stateMutex);
    return scoreP2;
}

uint32_t GameLogic::getGameStartTime() const {
    std::lock_guard<std::mutex> lock(stateMutex);
    return gameStartTime;
}

GameSettings GameLogic::getSettings() const {
    std::lock_guard<std::mutex> lock(stateMutex);
    GameSettings copy = settings;
    if (pendingDurationMs != 0) {
        copy.gameDurationMs = pendingDurationMs;
    }
    return copy;
}

uint32_t GameLogic::getGameDurationMs() const {
    std::lock_guard<std::mutex> lock(stateMutex);
    if (gameState != IDLE) {
        return activeMatchDurationMs;
    }
    return (pendingDurationMs != 0) ? pendingDurationMs : settings.gameDurationMs;
}

std::array<HighscoreEntry, NUM_HIGHSCORES> GameLogic::getHighscoresCopy(const bool isDefaultTime) const {
    std::lock_guard<std::mutex> lock(stateMutex);
    return highscoreManager.getHighscoresCopy(isDefaultTime);
}

void GameLogic::updateHighscoreName(const int index, const char* const newName, const bool isDefaultTime) {
    std::lock_guard<std::mutex> lock(stateMutex);
    highscoreManager.updateHighscoreName(index, newName, isDefaultTime);
}

void GameLogic::applyNewDuration(const uint32_t newDuration) {
    std::lock_guard<std::mutex> lock(stateMutex);
    if (newDuration < MIN_MATCH_DURATION_MS || newDuration > MAX_MATCH_DURATION_MS) {
        WebLog.printf("[ERROR] applyNewDuration: invalid duration %u ms rejected\n", newDuration);
        return;
    }

    if (gameState != IDLE) {
        pendingDurationMs = newDuration;
        WebLog.printf("[GAME] Match active (%u ms): new duration %u ms queued for next match\n",
                      activeMatchDurationMs, newDuration);
    } else {
        pendingDurationMs = 0;
        if (settings.gameDurationMs != newDuration) {
            settings.gameDurationMs = newDuration;
            activeMatchDurationMs = newDuration;
            if (newDuration != DEFAULT_MATCH_DURATION_MS) {
                highscoreManager.clearDynamicHighscores();
            }
            WebLog.printf("[GAME] Applied new game duration: %u ms\n", newDuration);
        }
    }
}

void GameLogic::setAutoStart(const bool enabled, const uint32_t intervalMs) {
    std::lock_guard<std::mutex> lock(stateMutex);
    if (intervalMs < MIN_MATCH_DURATION_MS || intervalMs > MAX_MATCH_DURATION_MS) {
        WebLog.printf("[ERROR] setAutoStart: invalid interval %u ms rejected\n", intervalMs);
        return;
    }

    if (enabled && !settings.autoStartEnabled && gameState == IDLE) {
        cooldownStartTime = millis();
    }

    settings.autoStartEnabled = enabled;
    settings.autoStartIntervalMs = intervalMs;
    WebLog.printf("[GAME] Auto-start %s (interval=%u ms)\n",
                  enabled ? "ENABLED" : "DISABLED", intervalMs);
}

void GameLogic::reset60sHighscore() {
    std::lock_guard<std::mutex> lock(stateMutex);
    highscoreManager.reset60sHighscore();
}

void GameLogic::flushHighscores() {
    highscoreManager.flushIfDirty();
}

void GameLogic::setColors(const uint32_t startAnim, const uint32_t p1, const uint32_t p2,
                         const uint32_t p1Ripple, const uint32_t p2Ripple) {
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
