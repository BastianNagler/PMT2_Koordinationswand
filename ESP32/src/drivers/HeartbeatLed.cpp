#include "drivers/HeartbeatLed.h"
#include <FastLED.h>
#include <WS2812Write.h>
#include <cstdint>
#include "config.h"
#include "web/WebLog.h"

void HeartbeatLed::update()
{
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
