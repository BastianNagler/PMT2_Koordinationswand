#include "drivers/LedDriver.h"
#include <array>
#include <cstring>
#include <WS2812Write.h>
#include "web/WebLog.h"

void LedDriver::init()
{
    memset(physical_frame_buffer, 0, sizeof(physical_frame_buffer));

    static constexpr std::array<uint8_t, 4> LED_PINS = {
        LED_DRIVER_0_PIN, LED_DRIVER_1_PIN, LED_DRIVER_2_PIN, LED_DRIVER_3_PIN};
    const size_t rowCount = (NUM_ROWS <= LED_PINS.size()) ? NUM_ROWS : LED_PINS.size();
    for (size_t row = 0; row < rowCount; ++row)
    {
        const fl::ClocklessChipset chipset = fl::makeClockless<fl::TIMING_WS2812_800KHZ>(LED_PINS[row]);
        const fl::ChannelConfigOf<fl::ClocklessChipset> cfg(
            chipset,
            fl::span<CRGB>(reinterpret_cast<CRGB *>(physical_frame_buffer[row]),
                           NUM_COLUMNS * NUM_LEDS_PER_FIELD),
            GRB);
        FastLED.add(fl::TypedChannel<fl::Bus::FLEX_IO, fl::ClocklessChipset>::create(cfg));
    }

    FastLED.setBrightness(MAX_BRIGHTNESS);
    FastLED.setMaxPowerInVoltsAndMilliamps(5, 60000);
    FastLED.clear();

    // SN74AHCT125N ~OE is active-low: enable outputs only after channels are configured
    pinMode(LED_DATA_EN_PIN, OUTPUT);
    digitalWrite(LED_DATA_EN_PIN, LOW);
    delayMicroseconds(100);
    FastLED.show();
    lastShowMs = millis();

    if (ONBOARD_LED_MIRRORS_BOX_0)
    {
        (void)FastLED.wait(10); // Wait for asynchronous FLEX_IO DMA transfer before ws2812Write disables interrupts
        ws2812Write(HEARTBEAT_LED_PIN, 0x000000);
        lastBox0Color = 0x000000;
        box0Initialized = true;
    }

    WebLog.printf("[LED] Matrix %ux%u (%u boxes, %u LEDs) | Pins=[%u,%u,%u,%u] EN=%u Brightness=%u MaxPower=5V/60000mA MirrorBox0=%u\n",
                  NUM_ROWS, NUM_COLUMNS, NUM_FIELDS, NUM_LEDS,
                  LED_DRIVER_0_PIN, LED_DRIVER_1_PIN, LED_DRIVER_2_PIN, LED_DRIVER_3_PIN,
                  LED_DATA_EN_PIN, MAX_BRIGHTNESS, ONBOARD_LED_MIRRORS_BOX_0);
}

bool LedDriver::show(const bool force)
{
    CRGB render_buffer[NUM_ROWS][NUM_COLUMNS];
    bool should_render = false;
    const uint32_t now = millis();
    const bool safetyRefresh = (now - lastShowMs >= LED_SAFETY_REFRESH_MS);

    {
        std::lock_guard<std::mutex> lock(buffer_mutex);
        if (needs_refresh || force || safetyRefresh)
        {
            memcpy(render_buffer, front_buffer, sizeof(render_buffer));
            needs_refresh = false;
            should_render = true;
        }
    }

    if (should_render)
    {
        expand(render_buffer);
        FastLED.show();
        lastShowMs = now;

        if (ONBOARD_LED_MIRRORS_BOX_0)
        {
            const CRGB box0 = render_buffer[0][0];
            const uint32_t color_rgb = (static_cast<uint32_t>(box0.r) << 16) |
                                       (static_cast<uint32_t>(box0.g) << 8) |
                                       static_cast<uint32_t>(box0.b);
            if (!box0Initialized || color_rgb != lastBox0Color)
            {
                // Wait for asynchronous FLEX_IO DMA transfer to complete before ws2812Write disables interrupts
                (void)FastLED.wait(10);
                ws2812Write(HEARTBEAT_LED_PIN, color_rgb);
                lastBox0Color = color_rgb;
                box0Initialized = true;
            }
        }

        return true;
    }
    return false;
}

void LedDriver::commitFrame()
{
    std::lock_guard<std::mutex> lock(buffer_mutex);
    if (memcmp(front_buffer, back_buffer, sizeof(front_buffer)) != 0)
    {
        memcpy(front_buffer, back_buffer, sizeof(front_buffer));
        needs_refresh = true;
    }
}

void LedDriver::clear()
{
    memset(back_buffer, 0, sizeof(back_buffer));
}

void LedDriver::expand(const CRGB source[NUM_ROWS][NUM_COLUMNS])
{
    for (uint8_t r = 0; r < NUM_ROWS; ++r)
    {
        for (uint8_t c = 0; c < NUM_COLUMNS; ++c)
        {
            fill_solid(physical_frame_buffer[r][c], NUM_LEDS_PER_FIELD, source[r][c]);
        }
    }
}

void LedDriver::set_rgb(const uint32_t hex, const uint8_t index)
{
    const uint8_t row = static_cast<uint8_t>(index / NUM_COLUMNS);
    const uint8_t column = static_cast<uint8_t>(index % NUM_COLUMNS);
    set_rgb(hex, row, column);
}

void LedDriver::set_rgb(const uint32_t hex, const uint8_t row, const uint8_t column)
{
    if (row >= NUM_ROWS || column >= NUM_COLUMNS)
    {
        WebLog.printf("[LED] [WARNING] Out-of-bounds write: Row %u, Col %u\n", row, column);
        return;
    }

    back_buffer[row][column] = CRGB(hex);
}
