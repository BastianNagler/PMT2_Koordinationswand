#include "game/SettingsManager.h"
#include <Preferences.h>
#include <cstddef>
#include <esp_rom_crc.h>
#include "web/WebLog.h"

static constexpr const char *NVS_SETTINGS_NAMESPACE = "cwall";
static constexpr const char *NVS_SETTINGS_KEY = "settings";
static constexpr uint32_t SETTINGS_MAGIC = 0x43574346UL;
static constexpr uint16_t SETTINGS_VERSION = 3;

struct PersistedSettings
{
    uint32_t magic;
    uint16_t version;
    uint16_t reserved;
    uint32_t gameDurationMs;
    uint32_t autoStartIntervalMs;
    uint32_t colorStartAnim;
    uint32_t colorP1;
    uint32_t colorP2;
    uint32_t colorP1Ripple;
    uint32_t colorP2Ripple;
    uint8_t autoStartEnabled;
    uint8_t brightness;
    uint8_t idleAnimEnabled;
    uint8_t idleAnimStyle;
    uint32_t idleAnimTimeoutMs;
    uint32_t crc32;
};

static_assert(offsetof(PersistedSettings, crc32) == sizeof(PersistedSettings) - sizeof(uint32_t),
              "Unexpected tail padding in PersistedSettings");

static uint32_t computeSettingsCrc(const PersistedSettings &data)
{
    return esp_rom_crc32_le(0, reinterpret_cast<const uint8_t *>(&data),
                            offsetof(PersistedSettings, crc32));
}

void SettingsManager::load()
{
    std::lock_guard<std::recursive_mutex> lock(mtx);
    dirty = false;

    Preferences prefs;
    if (!prefs.begin(NVS_SETTINGS_NAMESPACE, true))
    {
        WebLog.print("[SETTINGS] No persisted settings in NVS, using defaults\n");
        return;
    }

    PersistedSettings stored{};
    const size_t bytesRead = prefs.getBytes(NVS_SETTINGS_KEY, &stored, sizeof(stored));
    prefs.end();

    if (bytesRead == 0)
    {
        WebLog.print("[SETTINGS] No persisted settings in NVS, using defaults\n");
        return;
    }

    const bool formatValid = (bytesRead == sizeof(stored)) &&
                             (stored.magic == SETTINGS_MAGIC) &&
                             (stored.version == SETTINGS_VERSION) &&
                             (stored.crc32 == computeSettingsCrc(stored));
    const bool idleValid = (stored.idleAnimTimeoutMs >= MIN_MATCH_DURATION_MS) &&
                           (stored.idleAnimTimeoutMs <= MAX_MATCH_DURATION_MS) &&
                           (stored.idleAnimStyle <= static_cast<uint8_t>(IDLE_ANIM_STARFIELD));
    const bool rangeValid = formatValid &&
                            idleValid &&
                            (stored.brightness >= MIN_BRIGHTNESS) &&
                            (stored.brightness <= MAX_BRIGHTNESS) &&
                            (stored.gameDurationMs >= MIN_MATCH_DURATION_MS) &&
                            (stored.gameDurationMs <= MAX_MATCH_DURATION_MS) &&
                            (stored.autoStartIntervalMs >= MIN_MATCH_DURATION_MS) &&
                            (stored.autoStartIntervalMs <= MAX_MATCH_DURATION_MS);

    if (!rangeValid)
    {
        WebLog.print("[SETTINGS] Persisted settings invalid, using defaults\n");
        return;
    }

    settings.gameDurationMs = stored.gameDurationMs;
    settings.autoStartEnabled = (stored.autoStartEnabled != 0);
    settings.autoStartIntervalMs = stored.autoStartIntervalMs;
    settings.colorStartAnim = stored.colorStartAnim & 0x00FFFFFFUL;
    settings.colorP1 = stored.colorP1 & 0x00FFFFFFUL;
    settings.colorP2 = stored.colorP2 & 0x00FFFFFFUL;
    settings.colorP1Ripple = stored.colorP1Ripple & 0x00FFFFFFUL;
    settings.colorP2Ripple = stored.colorP2Ripple & 0x00FFFFFFUL;
    settings.brightness = stored.brightness;
    settings.idleAnimEnabled = (stored.idleAnimEnabled != 0);
    settings.idleAnimTimeoutMs = stored.idleAnimTimeoutMs;
    settings.idleAnimStyle = static_cast<IdleAnimationStyle>(stored.idleAnimStyle);

    WebLog.print("[SETTINGS] Loaded persisted settings from NVS\n");
}

GameSettings SettingsManager::getCopy() const
{
    std::lock_guard<std::recursive_mutex> lock(mtx);
    return settings;
}

bool SettingsManager::setGameDuration(const uint32_t durationMs)
{
    if (durationMs < MIN_MATCH_DURATION_MS || durationMs > MAX_MATCH_DURATION_MS)
    {
        WebLog.printf("[ERROR] setGameDuration: invalid duration %u ms rejected\n", durationMs);
        return false;
    }

    std::lock_guard<std::recursive_mutex> lock(mtx);
    if (settings.gameDurationMs != durationMs)
    {
        settings.gameDurationMs = durationMs;
        dirty = true;
    }
    return true;
}

bool SettingsManager::setAutoStart(const bool enabled, const uint32_t intervalMs)
{
    if (intervalMs < MIN_MATCH_DURATION_MS || intervalMs > MAX_MATCH_DURATION_MS)
    {
        WebLog.printf("[ERROR] setAutoStart: invalid interval %u ms rejected\n", intervalMs);
        return false;
    }

    std::lock_guard<std::recursive_mutex> lock(mtx);
    if (settings.autoStartEnabled != enabled || settings.autoStartIntervalMs != intervalMs)
    {
        settings.autoStartEnabled = enabled;
        settings.autoStartIntervalMs = intervalMs;
        dirty = true;
    }
    WebLog.printf("[SETTINGS] Auto-start %s (interval=%u ms)\n",
                  enabled ? "ENABLED" : "DISABLED", intervalMs);
    return true;
}

void SettingsManager::setColors(const uint32_t startAnim, const uint32_t p1, const uint32_t p2,
                                const uint32_t p1Ripple, const uint32_t p2Ripple)
{
    const uint32_t cStart = startAnim & 0x00FFFFFFUL;
    const uint32_t cP1 = p1 & 0x00FFFFFFUL;
    const uint32_t cP2 = p2 & 0x00FFFFFFUL;
    const uint32_t cP1Ripple = p1Ripple & 0x00FFFFFFUL;
    const uint32_t cP2Ripple = p2Ripple & 0x00FFFFFFUL;

    std::lock_guard<std::recursive_mutex> lock(mtx);
    if (settings.colorStartAnim != cStart ||
        settings.colorP1 != cP1 ||
        settings.colorP2 != cP2 ||
        settings.colorP1Ripple != cP1Ripple ||
        settings.colorP2Ripple != cP2Ripple)
    {
        settings.colorStartAnim = cStart;
        settings.colorP1 = cP1;
        settings.colorP2 = cP2;
        settings.colorP1Ripple = cP1Ripple;
        settings.colorP2Ripple = cP2Ripple;
        dirty = true;
    }

    WebLog.printf("[SETTINGS] Colors set: Start=#%06lX P1=#%06lX P2=#%06lX Ripple1=#%06lX Ripple2=#%06lX\n",
                  static_cast<unsigned long>(cStart),
                  static_cast<unsigned long>(cP1),
                  static_cast<unsigned long>(cP2),
                  static_cast<unsigned long>(cP1Ripple),
                  static_cast<unsigned long>(cP2Ripple));
}

bool SettingsManager::setBrightness(const uint8_t brightness)
{
    if (brightness < MIN_BRIGHTNESS || brightness > MAX_BRIGHTNESS)
    {
        WebLog.printf("[ERROR] setBrightness: invalid brightness %u rejected\n", brightness);
        return false;
    }

    std::lock_guard<std::recursive_mutex> lock(mtx);
    if (settings.brightness != brightness)
    {
        settings.brightness = brightness;
        dirty = true;
    }
    WebLog.printf("[SETTINGS] LED brightness set to %u/255\n", brightness);
    return true;
}

bool SettingsManager::setIdleAnimation(const bool enabled, const uint32_t timeoutMs, const IdleAnimationStyle style)
{
    if (timeoutMs < MIN_MATCH_DURATION_MS || timeoutMs > MAX_MATCH_DURATION_MS ||
        static_cast<uint8_t>(style) > static_cast<uint8_t>(IDLE_ANIM_STARFIELD))
    {
        WebLog.printf("[ERROR] setIdleAnimation: invalid settings rejected (timeout=%u ms, style=%u)\n",
                      timeoutMs, static_cast<unsigned int>(style));
        return false;
    }

    std::lock_guard<std::recursive_mutex> lock(mtx);
    if (settings.idleAnimEnabled != enabled ||
        settings.idleAnimTimeoutMs != timeoutMs ||
        settings.idleAnimStyle != style)
    {
        settings.idleAnimEnabled = enabled;
        settings.idleAnimTimeoutMs = timeoutMs;
        settings.idleAnimStyle = style;
        dirty = true;
    }
    WebLog.printf("[SETTINGS] Idle animation %s (timeout=%u ms, style=%u)\n",
                  enabled ? "ENABLED" : "DISABLED", timeoutMs, static_cast<unsigned int>(style));
    return true;
}

void SettingsManager::flushIfDirty()
{
    GameSettings snapshot{};
    {
        std::lock_guard<std::recursive_mutex> lock(mtx);
        if (!dirty)
        {
            return;
        }
        snapshot = settings;
        dirty = false;
    }

    PersistedSettings payload{};
    payload.magic = SETTINGS_MAGIC;
    payload.version = SETTINGS_VERSION;
    payload.gameDurationMs = snapshot.gameDurationMs;
    payload.autoStartIntervalMs = snapshot.autoStartIntervalMs;
    payload.colorStartAnim = snapshot.colorStartAnim & 0x00FFFFFFUL;
    payload.colorP1 = snapshot.colorP1 & 0x00FFFFFFUL;
    payload.colorP2 = snapshot.colorP2 & 0x00FFFFFFUL;
    payload.colorP1Ripple = snapshot.colorP1Ripple & 0x00FFFFFFUL;
    payload.colorP2Ripple = snapshot.colorP2Ripple & 0x00FFFFFFUL;
    payload.autoStartEnabled = snapshot.autoStartEnabled ? 1 : 0;
    payload.brightness = snapshot.brightness;
    payload.idleAnimEnabled = snapshot.idleAnimEnabled ? 1 : 0;
    payload.idleAnimStyle = static_cast<uint8_t>(snapshot.idleAnimStyle);
    payload.idleAnimTimeoutMs = snapshot.idleAnimTimeoutMs;
    payload.crc32 = computeSettingsCrc(payload);

    size_t written = 0;
    Preferences prefs;
    if (prefs.begin(NVS_SETTINGS_NAMESPACE, false))
    {
        written = prefs.putBytes(NVS_SETTINGS_KEY, &payload, sizeof(payload));
        prefs.end();
    }

    if (written == sizeof(payload))
    {
        WebLog.print("[SETTINGS] Flushed settings to NVS\n");
        return;
    }

    WebLog.print("[ERROR] Failed to write settings to NVS\n");
    std::lock_guard<std::recursive_mutex> lock(mtx);
    dirty = true;
}
