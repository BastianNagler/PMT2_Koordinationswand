#include "drivers/LedDriver.h"
#include <array>
#include <cstring>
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

    {
        std::lock_guard<std::mutex> lock(buffer_mutex);
        appliedBrightness = targetBrightness;
    }
    FastLED.setBrightness(appliedBrightness);
    FastLED.setMaxPowerInVoltsAndMilliamps(5, 60000);
    FastLED.clear();

    // SN74AHCT125N ~OE is active-low: enable outputs only after channels are configured
    pinMode(LED_DATA_EN_PIN, OUTPUT);
    digitalWrite(LED_DATA_EN_PIN, LOW);
    delayMicroseconds(100);
    FastLED.show();
    lastShowMs = millis();

    WebLog.printf("[LED] Matrix %ux%u (%u boxes, %u LEDs) | Pins=[%u,%u,%u,%u] EN=%u Brightness=%u MaxPower=5V/60000mA\n",
                  NUM_ROWS, NUM_COLUMNS, NUM_FIELDS, NUM_LEDS,
                  LED_DRIVER_0_PIN, LED_DRIVER_1_PIN, LED_DRIVER_2_PIN, LED_DRIVER_3_PIN,
                  LED_DATA_EN_PIN, appliedBrightness);
}

bool LedDriver::show(const bool force)
{
    CRGB render_buffer[NUM_ROWS][NUM_COLUMNS];
    bool should_render = false;
    uint8_t brightnessToApply = appliedBrightness;
    const uint32_t now = millis();
    const bool safetyRefresh = (now - lastShowMs >= LED_SAFETY_REFRESH_MS);

    {
        std::lock_guard<std::mutex> lock(buffer_mutex);
        brightnessToApply = targetBrightness;
        if (needs_refresh || force || safetyRefresh || brightnessToApply != appliedBrightness)
        {
            memcpy(render_buffer, front_buffer, sizeof(render_buffer));
            needs_refresh = false;
            should_render = true;
        }
    }

    if (should_render)
    {
        if (brightnessToApply != appliedBrightness)
        {
            FastLED.setBrightness(brightnessToApply);
            appliedBrightness = brightnessToApply;
        }
        expand(render_buffer);
        FastLED.show();
        lastShowMs = now;
        return true;
    }
    return false;
}

void LedDriver::setBrightness(const uint8_t brightness)
{
    std::lock_guard<std::mutex> lock(buffer_mutex);
    if (targetBrightness != brightness)
    {
        targetBrightness = brightness;
        needs_refresh = true;
    }
}

void LedDriver::copyFrontBuffer(std::array<uint32_t, NUM_FIELDS> &outColors) const
{
    std::lock_guard<std::mutex> lock(buffer_mutex);
    for (uint8_t r = 0; r < NUM_ROWS; ++r)
    {
        for (uint8_t c = 0; c < NUM_COLUMNS; ++c)
        {
            const CRGB &px = front_buffer[r][c];
            outColors[static_cast<size_t>(r) * NUM_COLUMNS + c] =
                (static_cast<uint32_t>(px.r) << 16) |
                (static_cast<uint32_t>(px.g) << 8) |
                static_cast<uint32_t>(px.b);
        }
    }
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
