#include "game/HighscoreManager.h"
#include <Preferences.h>
#include <cstring>
#include <esp_rom_crc.h>
#include "web/WebLog.h"

static constexpr const char *HIGHSCORE_PLACEHOLDER_NAME = "Insert Name";
static constexpr const char *NVS_HIGHSCORE_NAMESPACE = "cwall";
static constexpr const char *NVS_HIGHSCORE_KEY = "highscores";
static constexpr uint32_t HIGHSCORE_MAGIC = 0x43574853UL;
static constexpr uint16_t HIGHSCORE_VERSION = 1;

static_assert(sizeof(HighscoreEntry) == sizeof(uint16_t) + MAX_NAME_LEN,
              "Unexpected padding in HighscoreEntry");

struct PersistedHighscoreHeader
{
    uint32_t magic;
    uint16_t version;
    uint16_t entryCount;
    uint32_t crc32;
};

struct PersistedHighscores
{
    PersistedHighscoreHeader header;
    std::array<HighscoreEntry, NUM_HIGHSCORES> entries;
};

static uint32_t computeHighscoreCrc(const std::array<HighscoreEntry, NUM_HIGHSCORES> &entries)
{
    return esp_rom_crc32_le(0, reinterpret_cast<const uint8_t *>(entries.data()), sizeof(entries));
}

static bool isUnsafeHtmlChar(const char ch)
{
    return ch == '<' || ch == '>' || ch == '&' || ch == '"' || ch == '\'';
}

static bool sanitizePlayerName(const char *const input, char *const outBuf, const size_t outSize)
{
    if (input == nullptr || outBuf == nullptr || outSize < 2)
    {
        return false;
    }

    size_t inIdx = 0;
    while (input[inIdx] == ' ' || input[inIdx] == '\t' || input[inIdx] == '\r' || input[inIdx] == '\n')
    {
        ++inIdx;
    }

    size_t outLen = 0;
    const size_t maxChars = outSize - 1;
    while (input[inIdx] != '\0' && outLen < maxChars)
    {
        const unsigned char byte = static_cast<unsigned char>(input[inIdx]);
        const char ch = input[inIdx];
        ++inIdx;

        if (byte >= 0x20 && byte != 0x7F && !isUnsafeHtmlChar(ch))
        {
            outBuf[outLen++] = ch;
        }
    }

    // Drop any incomplete trailing UTF-8 multibyte sequence if truncated mid-character
    if (input[inIdx] != '\0' && (static_cast<unsigned char>(input[inIdx]) & 0xC0) == 0x80)
    {
        while (outLen > 0 && (static_cast<unsigned char>(outBuf[outLen - 1]) & 0xC0) == 0x80)
        {
            --outLen;
        }
        if (outLen > 0 && (static_cast<unsigned char>(outBuf[outLen - 1]) & 0xC0) == 0xC0)
        {
            --outLen;
        }
    }

    while (outLen > 0 && outBuf[outLen - 1] == ' ')
    {
        --outLen;
    }

    outBuf[outLen] = '\0';
    return outLen > 0;
}

void HighscoreManager::load()
{
    std::lock_guard<std::recursive_mutex> lock(mtx);
    dirty60 = false;
    highscores60.fill({});

    Preferences prefs;
    if (!prefs.begin(NVS_HIGHSCORE_NAMESPACE, true))
    {
        WebLog.print("[HIGHSCORE] No persisted highscores in NVS, initializing defaults\n");
        clearDynamicHighscores();
        return;
    }

    PersistedHighscores stored{};
    const size_t bytesRead = prefs.getBytes(NVS_HIGHSCORE_KEY, &stored, sizeof(stored));
    prefs.end();

    if (bytesRead == 0)
    {
        WebLog.print("[HIGHSCORE] No persisted highscores in NVS, initializing defaults\n");
        clearDynamicHighscores();
        return;
    }

    const bool headerValid = (bytesRead == sizeof(stored)) &&
                             (stored.header.magic == HIGHSCORE_MAGIC) &&
                             (stored.header.version == HIGHSCORE_VERSION) &&
                             (stored.header.entryCount == NUM_HIGHSCORES);
    const bool crcValid = headerValid &&
                          (stored.header.crc32 == computeHighscoreCrc(stored.entries));

    if (crcValid)
    {
        highscores60 = stored.entries;
        for (HighscoreEntry &entry : highscores60)
        {
            entry.name[MAX_NAME_LEN - 1] = '\0';
        }
        WebLog.print("[HIGHSCORE] Loaded highscores from NVS\n");
    }
    else
    {
        WebLog.print("[HIGHSCORE] Persisted highscores corrupt or incompatible, initializing defaults\n");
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

    PersistedHighscores payload{};
    payload.header.magic = HIGHSCORE_MAGIC;
    payload.header.version = HIGHSCORE_VERSION;
    payload.header.entryCount = static_cast<uint16_t>(NUM_HIGHSCORES);
    payload.entries = snapshot;
    payload.header.crc32 = computeHighscoreCrc(payload.entries);

    size_t written = 0;
    Preferences prefs;
    if (prefs.begin(NVS_HIGHSCORE_NAMESPACE, false))
    {
        written = prefs.putBytes(NVS_HIGHSCORE_KEY, &payload, sizeof(payload));
        prefs.end();
    }

    if (written == sizeof(payload))
    {
        WebLog.print("[HIGHSCORE] Flushed 60s highscores to NVS\n");
        return;
    }

    WebLog.print("[ERROR] Failed to write highscores to NVS\n");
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

bool HighscoreManager::updateHighscoreName(const int index, const char *const newName, const bool isDefaultTime)
{
    std::lock_guard<std::recursive_mutex> lock(mtx);

    if (index < 0 || static_cast<size_t>(index) >= NUM_HIGHSCORES)
    {
        WebLog.printf("[ERROR] Highscore name update failed: index %d out of bounds\n", index);
        return false;
    }
    if (newName == nullptr)
    {
        WebLog.print("[ERROR] Highscore name update failed: name pointer is null\n");
        return false;
    }

    auto &targetList = isDefaultTime ? highscores60 : highscoresDynamic;
    if (strcmp(targetList[index].name, HIGHSCORE_PLACEHOLDER_NAME) != 0)
    {
        WebLog.printf("[HIGHSCORE] Rejected name update for rank %d: slot already claimed\n", index + 1);
        return false;
    }

    char sanitized[MAX_NAME_LEN]{};
    if (!sanitizePlayerName(newName, sanitized, sizeof(sanitized)) ||
        strcmp(sanitized, HIGHSCORE_PLACEHOLDER_NAME) == 0)
    {
        WebLog.printf("[HIGHSCORE] Rejected invalid player name for rank %d\n", index + 1);
        return false;
    }

    strlcpy(targetList[index].name, sanitized, MAX_NAME_LEN);

    if (isDefaultTime)
    {
        dirty60 = true;
    }
    WebLog.printf("[HIGHSCORE] Updated name for rank %d: %s\n", index + 1, sanitized);
    return true;
}

std::array<HighscoreEntry, NUM_HIGHSCORES> HighscoreManager::getHighscoresCopy(const bool isDefaultTime) const
{
    std::lock_guard<std::recursive_mutex> lock(mtx);
    return isDefaultTime ? highscores60 : highscoresDynamic;
}
