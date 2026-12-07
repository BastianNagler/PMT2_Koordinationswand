#include "game/GameRenderer.h"
#include <array>
#include <cmath>
#include <cstdlib>
#include "config.h"

static uint32_t packRgb(const CRGB &color)
{
    return (static_cast<uint32_t>(color.r) << 16) |
           (static_cast<uint32_t>(color.g) << 8) |
           static_cast<uint32_t>(color.b);
}

static uint32_t scaleHexColor(const uint32_t hexColor, const uint8_t scale)
{
    if (scale == 255)
    {
        return hexColor;
    }

    CRGB scaled(hexColor);
    scaled.nscale8(scale);
    return packRgb(scaled);
}

static void renderStarfield(LedDriver &leds, const uint32_t currentTime)
{
    static constexpr std::array<uint32_t, 4> STAR_PALETTE = {
        0x00FFFFFF, 0x00FFF2CC, 0x00CFE6FF, 0x0088B8FF};

    for (uint8_t i = 0; i < NUM_FIELDS; ++i)
    {
        const uint32_t cellHash = (static_cast<uint32_t>(i) + 1U) * 2654435761UL;
        const uint32_t periodMs = 2600U + ((cellHash >> 16) % 2800U);
        const uint32_t phaseMs = (cellHash >> 4) % periodMs;
        const uint32_t t = currentTime + phaseMs;
        const uint32_t cycle = t / periodMs;
        const uint32_t pos = t % periodMs;
        const uint32_t cycleHash = (cycle ^ (cellHash >> 8)) * 2246822519UL;

        // Leave ~45% of cycles dark so stars twinkle sparsely across the wall
        if ((cycleHash % 100U) >= 55U)
        {
            continue;
        }

        const uint32_t activeMs = (periodMs * 45U) / 100U;
        if (pos >= activeMs)
        {
            continue;
        }

        const uint8_t angle = static_cast<uint8_t>((pos * 128U) / activeMs);
        const uint8_t envelope = sin8(angle);
        const uint8_t peak = static_cast<uint8_t>(110U + ((cycleHash >> 12) % 121U));
        const uint8_t level = scale8(envelope, peak);
        const uint32_t starColor = STAR_PALETTE[(cycleHash >> 20) % STAR_PALETTE.size()];

        leds.set_rgb(scaleHexColor(starColor, level), i);
    }
}

void GameRenderer::render(LedDriver &leds, const RenderContext &ctx)
{
    switch (ctx.state)
    {
    case IDLE:
        renderIdle(leds, ctx.settings, ctx.currentTime, ctx.idleAnimActive);
        break;
    case START_ANIM:
        renderStartAnim(leds, ctx.settings, ctx.currentTime, ctx.startAnimStartTime);
        break;
    case PLAYING:
        renderPlaying(leds, ctx);
        break;
    case GAME_OVER:
    case COOLDOWN:
        renderWinner(leds, ctx.mode, ctx.settings, ctx.scoreP1, ctx.scoreP2);
        break;
    }
}

void GameRenderer::renderIdle(LedDriver &leds, const GameSettings &settings,
                              const uint32_t currentTime, const bool idleAnimActive)
{
    leds.clear();
    if (idleAnimActive)
    {
        if (settings.idleAnimStyle == IDLE_ANIM_STARFIELD)
        {
            renderStarfield(leds, currentTime);
            return;
        }

        const uint8_t baseHue = static_cast<uint8_t>((currentTime / 25U) & 0xFFU);
        for (uint8_t r = 0; r < NUM_ROWS; ++r)
        {
            for (uint8_t c = 0; c < NUM_COLUMNS; ++c)
            {
                const uint8_t hue = static_cast<uint8_t>(baseHue + (c * 18U) + (r * 24U));
                const CRGB px = CHSV(hue, 255, 160);
                leds.set_rgb(packRgb(px), r, c);
            }
        }
        return;
    }

    if (((currentTime / IDLE_BLINK_INTERVAL_MS) % 2) == 0)
    {
        leds.set_rgb(settings.colorP1, START_BUTTON_SINGLE);
        if (NUM_FIELDS > START_BUTTON_MULTI_PRIMARY)
        {
            leds.set_rgb(settings.colorP2, START_BUTTON_MULTI_PRIMARY);
        }
        if (NUM_FIELDS > START_BUTTON_MULTI_SECONDARY)
        {
            leds.set_rgb(settings.colorP2, START_BUTTON_MULTI_SECONDARY);
        }
    }
}

void GameRenderer::renderStartAnim(LedDriver &leds, const GameSettings &settings,
                                   const uint32_t currentTime, const uint32_t startAnimStartTime)
{
    leds.clear();
    const uint32_t elapsed = currentTime - startAnimStartTime;
    const uint8_t rowsToLight = (elapsed / START_ANIM_ROW_INTERVAL_MS + 1 > NUM_ROWS)
                                    ? NUM_ROWS
                                    : static_cast<uint8_t>(elapsed / START_ANIM_ROW_INTERVAL_MS + 1);

    for (uint8_t r = 0; r < rowsToLight; ++r)
    {
        for (uint8_t c = 0; c < NUM_COLUMNS; ++c)
        {
            leds.set_rgb(settings.colorStartAnim, static_cast<uint8_t>(r * NUM_COLUMNS + c));
        }
    }
}

void GameRenderer::renderPlaying(LedDriver &leds, const RenderContext &ctx)
{
    leds.clear();

    for (size_t p = 0; p < ctx.ripples.size(); ++p)
    {
        const RippleState &ripple = ctx.ripples[p];
        if (!ripple.active)
        {
            continue;
        }

        const uint32_t elapsedTime = ctx.currentTime - ripple.startTime;
        if (elapsedTime >= RIPPLE_ANIMATION_DURATION_MS)
        {
            continue;
        }

        const float progress = static_cast<float>(elapsedTime) / static_cast<float>(RIPPLE_ANIMATION_DURATION_MS);
        const uint8_t originRow = static_cast<uint8_t>(ripple.origin / NUM_COLUMNS);
        const uint8_t originCol = static_cast<uint8_t>(ripple.origin % NUM_COLUMNS);
        const CRGB rippleBaseColor = (p == 0) ? CRGB(ctx.settings.colorP1Ripple) : CRGB(ctx.settings.colorP2Ripple);
        const float waveFront = progress * (NUM_COLUMNS / 1.5f);
        const uint8_t fadeOutAlpha = static_cast<uint8_t>(255 - static_cast<uint8_t>(progress * 255.0f));

        for (uint8_t i = 0; i < NUM_FIELDS; ++i)
        {
            const uint8_t col = static_cast<uint8_t>(i % NUM_COLUMNS);
            if (ctx.mode == MULTI_PLAYER &&
                ((p == 0 && col >= NUM_COLUMNS / 2) ||
                 (p == 1 && col < NUM_COLUMNS / 2)))
            {
                continue;
            }

            const int dist = abs(static_cast<int>(i / NUM_COLUMNS) - static_cast<int>(originRow)) +
                             abs(static_cast<int>(col) - static_cast<int>(originCol));
            const float delta = fabsf(static_cast<float>(dist) - waveFront);
            if (delta >= 1.5f)
            {
                continue;
            }

            const uint8_t brightness = static_cast<uint8_t>(255.0f * (1.5f - delta) / 1.5f);
            CRGB finalColor = rippleBaseColor;
            finalColor.nscale8(scale8(brightness, fadeOutAlpha));

            leds.set_rgb(packRgb(finalColor), i);
        }
    }

    const bool endgameWarning = (ctx.remainingTimeMs <= ENDGAME_WARNING_MS);
    const uint8_t targetScale = endgameWarning ? beatsin8(240, 70, 255) : 255;

    if (ctx.targetP1 < NUM_FIELDS)
    {
        leds.set_rgb(scaleHexColor(ctx.settings.colorP1, targetScale), ctx.targetP1);
    }
    if (ctx.mode == MULTI_PLAYER && ctx.targetP2 < NUM_FIELDS)
    {
        leds.set_rgb(scaleHexColor(ctx.settings.colorP2, targetScale), ctx.targetP2);
    }
}

void GameRenderer::renderWinner(LedDriver &leds, const GameMode mode, const GameSettings &settings,
                                const uint16_t scoreP1, const uint16_t scoreP2)
{
    if (mode == SINGLE_PLAYER)
    {
        for (uint8_t i = 0; i < NUM_FIELDS; ++i)
        {
            leds.set_rgb(settings.colorP1, i);
        }
    }
    else
    {
        for (uint8_t i = 0; i < NUM_FIELDS; ++i)
        {
            const uint8_t col = static_cast<uint8_t>(i % NUM_COLUMNS);
            if (scoreP1 > scoreP2)
            {
                leds.set_rgb((col < NUM_COLUMNS / 2) ? settings.colorP1 : COLOR_OFF, i);
            }
            else if (scoreP2 > scoreP1)
            {
                leds.set_rgb((col >= NUM_COLUMNS / 2) ? settings.colorP2 : COLOR_OFF, i);
            }
            else
            {
                leds.set_rgb((col < NUM_COLUMNS / 2) ? settings.colorP1 : settings.colorP2, i);
            }
        }
    }
}
