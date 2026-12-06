#include "drivers/HeartbeatLed.h"
#include "web/WebLog.h"

void HeartbeatLed::update()
{
    if (ONBOARD_LED_MIRRORS_BOX_0)
    {
        return;
    }

    const uint8_t brightness = beatsin8(30);
    const uint32_t color = static_cast<uint32_t>(brightness) << (hasError.load() ? 16 : 8);
    ws2812Write(HEARTBEAT_LED_PIN, color);
}

void HeartbeatLed::setError()
{
    if (!hasError.exchange(true))
    {
        WebLog.print("[HEARTBEAT] System error flagged\n");
    }
}

void HeartbeatLed::clearError()
{
    if (hasError.exchange(false))
    {
        WebLog.print("[HEARTBEAT] System error cleared\n");
    }
}
