#include "game/HighscoreManager.h"
#include <cstring>
#include "web/WebLog.h"

static constexpr const char *HIGHSCORE_PLACEHOLDER_NAME = "Insert Name";
static constexpr const char *HIGHSCORE_FILE_PATH = "/highscores.dat";

void HighscoreManager::load()
{
    std::lock_guard<std::recursive_mutex> lock(mtx);
    dirty60 = false;

    if (LittleFS.exists(HIGHSCORE_FILE_PATH))
    {
        File file = LittleFS.open(HIGHSCORE_FILE_PATH, "r");
        if (file)
        {
            const size_t bytesRead = file.read(reinterpret_cast<uint8_t *>(highscores60.data()), sizeof(highscores60));
            file.close();
            if (bytesRead == sizeof(highscores60))
            {
                WebLog.print("[HIGHSCORE] Loaded highscores from LittleFS\n");
            }
            else
            {
                WebLog.print("[HIGHSCORE] File corrupt, re-initializing defaults\n");
                highscores60.fill({});
            }
        }
    }
    else
    {
        WebLog.print("[HIGHSCORE] No persistent file found, initializing defaults\n");
        highscores60.fill({});
    }

    clearDynamicHighscores();
}

void HighscoreManager::clearDynamicHighscores()
{
    std::lock_guard<std::recursive_mutex> lock(mtx);
    highscoresDynamic.fill({});
}

void HighscoreManager::reset60sHighscore()
{
    std::lock_guard<std::recursive_mutex> lock(mtx);
    highscores60.fill({});
    dirty60 = true;
    WebLog.print("[HIGHSCORE] Successfully reset 60s highscores\n");
}

void HighscoreManager::flushIfDirty()
{
    std::array<HighscoreEntry, NUM_HIGHSCORES> snapshot{};
    {
        std::lock_guard<std::recursive_mutex> lock(mtx);
        if (!dirty60)
        {
            return;
        }
        snapshot = highscores60;
        dirty60 = false;
    }

    File file = LittleFS.open(HIGHSCORE_FILE_PATH, "w");
    if (file)
    {
        const size_t written = file.write(reinterpret_cast<const uint8_t *>(snapshot.data()), sizeof(snapshot));
        file.close();
        if (written == sizeof(snapshot))
        {
            WebLog.print("[HIGHSCORE] Flushed 60s highscores to LittleFS\n");
            return;
        }
    }

    WebLog.print("[ERROR] Failed to write highscores to LittleFS\n");
    std::lock_guard<std::recursive_mutex> lock(mtx);
    dirty60 = true;
}

void HighscoreManager::checkAndAdd(const uint16_t newScore, const bool isDefaultTime)
{
    std::lock_guard<std::recursive_mutex> lock(mtx);
    auto &targetList = isDefaultTime ? highscores60 : highscoresDynamic;

    if (newScore <= targetList[NUM_HIGHSCORES - 1].score)
    {
        return;
    }

    int insertPos = static_cast<int>(NUM_HIGHSCORES - 1);
    for (size_t i = 0; i < NUM_HIGHSCORES; ++i)
    {
        if (newScore > targetList[i].score)
        {
            insertPos = static_cast<int>(i);
            break;
        }
    }

    for (int i = static_cast<int>(NUM_HIGHSCORES - 1); i > insertPos; --i)
    {
        targetList[i] = targetList[i - 1];
    }

    targetList[insertPos].score = newScore;
    strlcpy(targetList[insertPos].name, HIGHSCORE_PLACEHOLDER_NAME, MAX_NAME_LEN);

    if (isDefaultTime)
    {
        dirty60 = true;
    }
    WebLog.printf("[HIGHSCORE] New highscore registered at rank %d\n", insertPos + 1);
}

void HighscoreManager::updateHighscoreName(const int index, const char *const newName, const bool isDefaultTime)
{
    std::lock_guard<std::recursive_mutex> lock(mtx);

    if (index < 0 || static_cast<size_t>(index) >= NUM_HIGHSCORES)
    {
        WebLog.printf("[ERROR] Highscore name update failed: index %d out of bounds\n", index);
        return;
    }
    if (newName == nullptr)
    {
        WebLog.print("[ERROR] Highscore name update failed: name pointer is null\n");
        return;
    }

    auto &targetList = isDefaultTime ? highscores60 : highscoresDynamic;
    strlcpy(targetList[index].name, newName, MAX_NAME_LEN);

    if (isDefaultTime)
    {
        dirty60 = true;
    }
    WebLog.printf("[HIGHSCORE] Updated name for rank %d: %s\n", index + 1, newName);
}

std::array<HighscoreEntry, NUM_HIGHSCORES> HighscoreManager::getHighscoresCopy(const bool isDefaultTime) const
{
    std::lock_guard<std::recursive_mutex> lock(mtx);
    return isDefaultTime ? highscores60 : highscoresDynamic;
}
