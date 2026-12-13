#include "mood_leds.h"
#include "pins.h"
#include "config.h"

#if MOOD_LEDS_ENABLED && !SERVOS_ENABLED

#include <Adafruit_NeoPixel.h>
#include <math.h>

namespace {

Adafruit_NeoPixel strip(MOOD_LED_COUNT, PIN_MOOD_LEDS, NEO_GRB + NEO_KHZ800);
uint32_t last_led_ms = 0;

uint32_t rgb_scaled(uint8_t r, uint8_t g, uint8_t b, float scale) {
    if (scale < 0.0f) scale = 0.0f;
    if (scale > 1.0f) scale = 1.0f;
    return strip.Color(
        static_cast<uint8_t>(r * scale),
        static_cast<uint8_t>(g * scale),
        static_cast<uint8_t>(b * scale)
    );
}

} // namespace

void mood_leds_init() {
    strip.begin();
    strip.setBrightness(MOOD_LED_BRIGHTNESS);
    strip.clear();
    strip.show();
}

void mood_leds_update(EyeMood mood) {
    uint32_t now = millis();
    if (now - last_led_ms < 33) {
        return; // ~30 Hz update rate keeps RMT/NeoPixel lightweight
    }
    last_led_ms = now;

    switch (mood) {
        case EyeMood::HAPPY: {
            for (uint8_t i = 0; i < MOOD_LED_COUNT; ++i) {
                float wave = 0.45f + 0.55f * sinf(now * 0.008f - i * 0.7f);
                strip.setPixelColor(i, rgb_scaled(0, 255, 160, wave));
            }
            break;
        }
        case EyeMood::CURIOUS: {
            uint8_t idx = (now / 90) % (MOOD_LED_COUNT * 2 - 2);
            if (idx >= MOOD_LED_COUNT) idx = (MOOD_LED_COUNT * 2 - 2) - idx;
            for (uint8_t i = 0; i < MOOD_LED_COUNT; ++i) {
                strip.setPixelColor(i, (i == idx) ? strip.Color(255, 190, 0) : strip.Color(0, 35, 50));
            }
            break;
        }
        case EyeMood::LISTENING: {
            float pulse = 0.3f + 0.7f * (0.5f + 0.5f * sinf(now * 0.007f));
            for (uint8_t i = 0; i < MOOD_LED_COUNT; ++i) {
                strip.setPixelColor(i, rgb_scaled(30, 120, 255, pulse));
            }
            break;
        }
        case EyeMood::SPEAKING: {
            uint8_t level = 1 + static_cast<uint8_t>((sinf(now * 0.02f) * 0.5f + 0.5f) * (MOOD_LED_COUNT / 2));
            for (uint8_t i = 0; i < MOOD_LED_COUNT; ++i) {
                int dist = abs(static_cast<int>(i) - static_cast<int>(MOOD_LED_COUNT / 2));
                strip.setPixelColor(i, (dist < level) ? strip.Color(0, 230, 255) : strip.Color(0, 15, 25));
            }
            break;
        }
        case EyeMood::SLEEPY: {
            float breathe = 0.15f + 0.35f * (0.5f + 0.5f * sinf(now * 0.002f));
            for (uint8_t i = 0; i < MOOD_LED_COUNT; ++i) {
                strip.setPixelColor(i, rgb_scaled(130, 40, 220, breathe));
            }
            break;
        }
        case EyeMood::STARTLED: {
            bool on = ((now / 120) % 2) == 0;
            uint32_t c = on ? strip.Color(255, 60, 0) : strip.Color(0, 0, 0);
            for (uint8_t i = 0; i < MOOD_LED_COUNT; ++i) {
                strip.setPixelColor(i, c);
            }
            break;
        }
        case EyeMood::ANGRY: {
            float pulse = 0.4f + 0.6f * (0.5f + 0.5f * sinf(now * 0.014f));
            for (uint8_t i = 0; i < MOOD_LED_COUNT; ++i) {
                strip.setPixelColor(i, rgb_scaled(255, 15, 10, pulse));
            }
            break;
        }
        case EyeMood::SAD: {
            float p = 0.25f + 0.45f * (0.5f + 0.5f * sinf(now * 0.002f));
            for (uint8_t i = 0; i < MOOD_LED_COUNT; ++i) {
                strip.setPixelColor(i, rgb_scaled(15, 60, 235, p));
            }
            break;
        }
        case EyeMood::FRUSTRATED: {
            float p = 0.35f + 0.65f * (0.5f + 0.5f * sinf(now * 0.025f));
            for (uint8_t i = 0; i < MOOD_LED_COUNT; ++i) {
                strip.setPixelColor(i, rgb_scaled(255, 75, 0, p));
            }
            break;
        }
        case EyeMood::HUNGRY: {
            float p = 0.2f + 0.8f * (0.5f + 0.5f * sinf(now * 0.007f));
            for (uint8_t i = 0; i < MOOD_LED_COUNT; ++i) {
                strip.setPixelColor(i, (i < 2) ? rgb_scaled(255, 65, 0, p) : strip.Color(14, 4, 0));
            }
            break;
        }
        case EyeMood::LOVE: {
            float p = 0.35f + 0.65f * powf(0.5f + 0.5f * sinf(now * 0.009f), 4.0f);
            for (uint8_t i = 0; i < MOOD_LED_COUNT; ++i) {
                strip.setPixelColor(i, rgb_scaled(255, 35, 145, p));
            }
            break;
        }
        case EyeMood::EXCITED: {
            for (uint8_t i = 0; i < MOOD_LED_COUNT; ++i) {
                float v = 0.5f + 0.5f * sinf(now * 0.012f + i * 0.6f);
                strip.setPixelColor(i, strip.Color(
                    static_cast<uint8_t>(255 * v),
                    static_cast<uint8_t>(170 + 85 * (1.0f - v)),
                    static_cast<uint8_t>(220 * (1.0f - v))
                ));
            }
            break;
        }
        case EyeMood::CONFUSED: {
            for (uint8_t i = 0; i < MOOD_LED_COUNT; ++i) {
                bool alt = (((now / 280U) + i) % 2U) == 0U;
                strip.setPixelColor(i, alt ? strip.Color(0, 180, 200) : strip.Color(140, 40, 220));
            }
            break;
        }
        case EyeMood::NEUTRAL:
        default: {
            float breathe = 0.35f + 0.35f * (0.5f + 0.5f * sinf(now * 0.003f));
            for (uint8_t i = 0; i < MOOD_LED_COUNT; ++i) {
                strip.setPixelColor(i, rgb_scaled(0, 210, 255, breathe));
            }
            break;
        }
    }
    strip.show();
}

#else

void mood_leds_init() {}
void mood_leds_update(EyeMood mood) { (void)mood; }

#endif
