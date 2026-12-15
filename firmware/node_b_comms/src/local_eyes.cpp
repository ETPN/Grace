#include "local_eyes.h"
#include "grace_cron.h"
#include "grace_power.h"
#include "pins.h"
#include "sys_perf.h"

#include <Arduino.h>

#if defined(LOCAL_EYES_ENABLED) && LOCAL_EYES_ENABLED

#include <ArduinoJson.h>
#include <Adafruit_NeoPixel.h>
#include <TFT_eSPI.h>
#include <lvgl.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifndef LOCAL_TFT_ROTATION
#define LOCAL_TFT_ROTATION 0
#endif

namespace {

#ifdef TFT_WIDTH
constexpr int RAW_TFT_W = TFT_WIDTH;
#else
constexpr int RAW_TFT_W = 240;
#endif
#ifdef TFT_HEIGHT
constexpr int RAW_TFT_H = TFT_HEIGHT;
#else
constexpr int RAW_TFT_H = 240;
#endif

constexpr int DISP_W = ((LOCAL_TFT_ROTATION % 2) == 1) ? RAW_TFT_H : RAW_TFT_W;
constexpr int DISP_H = ((LOCAL_TFT_ROTATION % 2) == 1) ? RAW_TFT_W : RAW_TFT_H;
constexpr float EYE_SCALE = (DISP_H < 200) ? 0.60f : 1.0f;
constexpr float GAP_SCALE = (DISP_W < 200) ? 0.65f : 1.0f;
constexpr uint32_t DEFAULT_EYE_HEX = 0x00E5FF;
constexpr uint32_t BG_COLOR_HEX    = 0x000000;
constexpr int MOOD_LED_COUNT       = 8;

enum class LocalMood : uint8_t {
    NEUTRAL = 0,
    HAPPY,
    EXCITED,
    LOVE,
    CURIOUS,
    CONFUSED,
    LISTENING,
    SPEAKING,
    SLEEPY,
    SAD,
    FRUSTRATED,
    HUNGRY,
    STARTLED,
    ANGRY,
};

TFT_eSPI tft = TFT_eSPI();
lv_disp_draw_buf_t draw_buf;
lv_color_t buf1[DISP_W * 20];
lv_disp_t* main_disp = nullptr;

constexpr uint8_t BL_LEDC_CH = 4;
volatile uint8_t target_bl_pct = 90;
uint8_t applied_bl_pct = 100;
volatile uint32_t target_frame_delay_ms = 16;
uint32_t applied_frame_delay_ms = 16;
volatile bool idle_sleepy_flag = false;

#ifdef TFT_BL
inline void write_bl_pwm(uint8_t pct) {
    uint8_t p = pct > 100 ? 100 : pct;
    uint32_t duty = (static_cast<uint32_t>(p) * 255U) / 100U;
#if defined(TFT_BACKLIGHT_ON) && (TFT_BACKLIGHT_ON == LOW)
    duty = 255U - duty;
#endif
    ledcWrite(BL_LEDC_CH, duty);
}
#endif

Adafruit_NeoPixel strip(MOOD_LED_COUNT, PIN_FREE_2, NEO_GRB + NEO_KHZ800);
#ifdef ONBOARD_RGB_LED_PIN
Adafruit_NeoPixel onboard_led(1, ONBOARD_RGB_LED_PIN, NEO_GRB + NEO_KHZ800);
#endif

lv_obj_t* left_eye    = nullptr;
lv_obj_t* right_eye   = nullptr;
lv_obj_t* left_lid    = nullptr;
lv_obj_t* right_lid   = nullptr;
lv_obj_t* left_cheek  = nullptr;
lv_obj_t* right_cheek = nullptr;
lv_obj_t* heart_l[3]  = {};
lv_obj_t* heart_r[3]  = {};
lv_obj_t* chev_bars[4] = {};
lv_obj_t* caption_label = nullptr;
lv_obj_t* caption_page_label = nullptr;
lv_obj_t* glance_label = nullptr;

volatile uint8_t reading_speed_mode = 1; // 0=slow, 1=normal, 2=fast
volatile bool desk_clock_enabled = true;
uint32_t last_glance_ms = 0;

struct ObjGeomCache {
    int16_t x = 0, y = 0, w = -1, h = -1, rad = -1, angle = 32767;
};
ObjGeomCache gc_eye_l, gc_eye_r, gc_lid_l, gc_lid_r, gc_cheek_l, gc_cheek_r;
ObjGeomCache gc_heart_l[3], gc_heart_r[3], gc_chev[4];
uint32_t last_led_ms = 0;

portMUX_TYPE mood_mux = portMUX_INITIALIZER_UNLOCKED;
volatile LocalMood target_mood = LocalMood::NEUTRAL;
volatile uint32_t mood_expire_ms = 0;
volatile uint32_t target_color_hex = DEFAULT_EYE_HEX;
volatile uint32_t last_interaction_ms = 0;
constexpr size_t MAX_CAP_PAGES = 12;
constexpr size_t CAP_PAGE_BUF = 72;
char caption_pages[MAX_CAP_PAGES][CAP_PAGE_BUF];
uint32_t caption_page_dur[MAX_CAP_PAGES];
uint8_t caption_page_count = 0;
uint8_t caption_page_idx = 0;
uint32_t caption_page_expire_ms = 0;
volatile bool caption_dirty = false;
float caption_lift = 0.0f;
volatile uint16_t current_fps = 0;
uint16_t fps_frames = 0;
uint32_t fps_window_ms = 0;
uint32_t applied_color_hex = DEFAULT_EYE_HEX;
volatile uint32_t mood_trigger_seq = 0;
uint32_t last_chirp_seq = 0;
LocalMood last_chirp_mood = LocalMood::NEUTRAL;

#ifdef BUZZER_PIN
constexpr uint8_t BUZZER_LEDC_CH = 2;
constexpr uint8_t MAX_CHIRP_SEGS = 8;
struct ChirpSeg {
    uint16_t f0;
    uint16_t f1;
    uint16_t ms;
};
ChirpSeg chirp_queue[MAX_CHIRP_SEGS] = {};
uint8_t chirp_count = 0;
uint8_t chirp_idx = 0;
uint32_t chirp_seg_start_ms = 0;
uint32_t chirp_seg_end_ms = 0;
uint32_t last_buzzer_freq = 0;

void apply_buzzer_freq(uint32_t freq) {
    if (freq != last_buzzer_freq) {
        last_buzzer_freq = freq;
        ledcWriteTone(BUZZER_LEDC_CH, freq);
    }
}

void start_chirp(const ChirpSeg* segs, uint8_t count) {
    if (!segs || count == 0) return;
    if (count > MAX_CHIRP_SEGS) count = MAX_CHIRP_SEGS;
    for (uint8_t i = 0; i < count; ++i) chirp_queue[i] = segs[i];
    chirp_count = count;
    chirp_idx = 0;
    uint32_t now = millis();
    chirp_seg_start_ms = now;
    chirp_seg_end_ms = now + chirp_queue[0].ms;
    apply_buzzer_freq(chirp_queue[0].f0);
}

void trigger_mood_chirp(LocalMood mood) {
    switch (mood) {
        case LocalMood::NEUTRAL: {
            static const ChirpSeg s[] = {{660, 740, 65}, {0, 0, 25}, {784, 784, 80}};
            start_chirp(s, 3);
            break;
        }
        case LocalMood::HAPPY: {
            static const ChirpSeg s[] = {{880, 988, 65}, {0, 0, 20}, {1175, 1319, 75}, {1568, 1760, 120}};
            start_chirp(s, 4);
            break;
        }
        case LocalMood::EXCITED: {
            static const ChirpSeg s[] = {{1047, 1319, 45}, {1319, 1568, 45}, {0, 0, 20}, {1568, 2093, 55}, {0, 0, 20}, {1760, 2637, 110}};
            start_chirp(s, 6);
            break;
        }
        case LocalMood::LOVE: {
            static const ChirpSeg s[] = {{784, 1047, 110}, {0, 0, 35}, {1047, 1319, 95}, {1319, 1175, 70}, {1175, 1568, 170}};
            start_chirp(s, 5);
            break;
        }
        case LocalMood::CURIOUS: {
            static const ChirpSeg s[] = {{520, 620, 75}, {0, 0, 30}, {650, 1280, 145}};
            start_chirp(s, 3);
            break;
        }
        case LocalMood::CONFUSED: {
            static const ChirpSeg s[] = {{740, 560, 85}, {560, 880, 95}, {0, 0, 35}, {620, 510, 70}, {510, 960, 110}};
            start_chirp(s, 5);
            break;
        }
        case LocalMood::LISTENING: {
            static const ChirpSeg s[] = {{784, 784, 55}, {0, 0, 25}, {1175, 1319, 105}};
            start_chirp(s, 3);
            break;
        }
        case LocalMood::SPEAKING: {
            static const ChirpSeg s[] = {{900, 1250, 45}, {1100, 820, 45}, {0, 0, 20}, {960, 1380, 55}, {1200, 1050, 60}};
            start_chirp(s, 5);
            break;
        }
        case LocalMood::SLEEPY: {
            static const ChirpSeg s[] = {{620, 540, 140}, {540, 390, 180}, {390, 270, 240}};
            start_chirp(s, 3);
            break;
        }
        case LocalMood::SAD: {
            static const ChirpSeg s[] = {{587, 523, 130}, {0, 0, 40}, {494, 440, 150}, {440, 330, 220}};
            start_chirp(s, 4);
            break;
        }
        case LocalMood::FRUSTRATED: {
            static const ChirpSeg s[] = {{460, 340, 55}, {0, 0, 25}, {440, 300, 55}, {0, 0, 25}, {410, 250, 60}, {250, 210, 120}};
            start_chirp(s, 6);
            break;
        }
        case LocalMood::HUNGRY: {
            static const ChirpSeg s[] = {{220, 175, 95}, {175, 240, 85}, {240, 165, 110}, {0, 0, 45}, {440, 660, 120}};
            start_chirp(s, 5);
            break;
        }
        case LocalMood::STARTLED: {
            static const ChirpSeg s[] = {{950, 2450, 65}, {0, 0, 25}, {1800, 2700, 90}};
            start_chirp(s, 3);
            break;
        }
        case LocalMood::ANGRY: {
            static const ChirpSeg s[] = {{210, 150, 75}, {250, 140, 75}, {220, 130, 80}, {160, 115, 140}};
            start_chirp(s, 4);
            break;
        }
        default:
            break;
    }
}

void tick_chirp(uint32_t now_ms) {
    if (chirp_idx >= chirp_count) return;
    while (chirp_idx < chirp_count && static_cast<int32_t>(now_ms - chirp_seg_end_ms) >= 0) {
        chirp_idx++;
        if (chirp_idx < chirp_count) {
            chirp_seg_start_ms = now_ms;
            chirp_seg_end_ms = now_ms + chirp_queue[chirp_idx].ms;
        }
    }
    if (chirp_idx >= chirp_count) {
        apply_buzzer_freq(0);
        return;
    }
    const ChirpSeg& s = chirp_queue[chirp_idx];
    if (s.f0 == 0 && s.f1 == 0) {
        apply_buzzer_freq(0);
    } else if (s.f0 == s.f1 || s.ms == 0) {
        apply_buzzer_freq(s.f0);
    } else {
        float t = constrain(static_cast<float>(now_ms - chirp_seg_start_ms) / static_cast<float>(s.ms), 0.0f, 1.0f);
        uint32_t f = static_cast<uint32_t>(s.f0 + (static_cast<int32_t>(s.f1) - static_cast<int32_t>(s.f0)) * t);
        apply_buzzer_freq(f);
    }
}
#endif

#ifdef ANALOG_MIC_PIN
uint32_t next_mic_sample_ms = 0;
uint32_t mic_boot_ms = 0;
uint32_t mic_cooldown_until_ms = 0;
float mic_floor = 120.0f;
#endif

enum class IdlePhase : uint8_t {
    AWAKE = 0,
    CURIOUS_GLANCE,
    BORED,
    SLEEPY,
    DOZING,
};

IdlePhase idle_phase = IdlePhase::AWAKE;
uint32_t next_idle_event_ms = 26000;
uint32_t idle_phase_end_ms = 0;

struct EyeGeometry {
    float lw, lh;
    float rw, rh;
    float offset_x, offset_y;
    float lid_top_l, lid_top_r;
    float brow_angle_l, brow_angle_r;
    float cheek_lift;
    float radius;
};

EyeGeometry cur_geo = {64, 80, 64, 80, 0, 0, 0, 0, 0, 0, 0, 18};
uint32_t next_blink_ms = 2500;
bool blinking = false;
bool double_blink_pending = false;
uint32_t blink_start_ms = 0;
uint32_t next_saccade_ms = 1800;
float saccade_x = 0.0f;
float saccade_y = 0.0f;

LocalMood parse_mood(const char* s) {
    if (!s) return LocalMood::NEUTRAL;
    if (strcmp(s, "happy") == 0)      return LocalMood::HAPPY;
    if (strcmp(s, "excited") == 0)    return LocalMood::EXCITED;
    if (strcmp(s, "love") == 0)       return LocalMood::LOVE;
    if (strcmp(s, "curious") == 0)    return LocalMood::CURIOUS;
    if (strcmp(s, "confused") == 0)   return LocalMood::CONFUSED;
    if (strcmp(s, "listening") == 0)  return LocalMood::LISTENING;
    if (strcmp(s, "speaking") == 0)   return LocalMood::SPEAKING;
    if (strcmp(s, "sleepy") == 0)     return LocalMood::SLEEPY;
    if (strcmp(s, "sad") == 0)        return LocalMood::SAD;
    if (strcmp(s, "frustrated") == 0) return LocalMood::FRUSTRATED;
    if (strcmp(s, "hungry") == 0)     return LocalMood::HUNGRY;
    if (strcmp(s, "startled") == 0)   return LocalMood::STARTLED;
    if (strcmp(s, "angry") == 0)      return LocalMood::ANGRY;
    return LocalMood::NEUTRAL;
}

void disp_flush_cb(lv_disp_drv_t* disp, const lv_area_t* area, lv_color_t* color_p) {
    uint32_t w = static_cast<uint32_t>(area->x2 - area->x1 + 1);
    uint32_t h = static_cast<uint32_t>(area->y2 - area->y1 + 1);
    tft.startWrite();
    tft.setAddrWindow(area->x1, area->y1, w, h);
    tft.pushColors(reinterpret_cast<uint16_t*>(&color_p->full), w * h, false);
    tft.endWrite();
    lv_disp_flush_ready(disp);
}

EyeGeometry target_geometry_for(LocalMood mood, uint32_t now_ms) {
    EyeGeometry g = {64, 80, 64, 80, 0, 0, 0, 0, 0, 0, 0, 18};
    switch (mood) {
        case LocalMood::HAPPY:
            g.lh = 52; g.rh = 52; g.lw = 70; g.rw = 70;
            g.offset_y = -6; g.cheek_lift = 24; g.radius = 26;
            break;
        case LocalMood::CURIOUS:
            g.lw = 58; g.lh = 72; g.rw = 72; g.rh = 88;
            g.offset_x = 4; g.offset_y = -4;
            break;
        case LocalMood::LISTENING:
            g.lw = 68; g.lh = 86; g.rw = 68; g.rh = 86; g.offset_y = -4;
            break;
        case LocalMood::SPEAKING: {
            float pulse = 1.0f + 0.14f * sinf(now_ms * 0.018f);
            g.lw = 64; g.rw = 64; g.lh = 72 * pulse; g.rh = 72 * pulse;
            break;
        }
        case LocalMood::SLEEPY:
            g.lh = 60; g.rh = 60; g.lid_top_l = 36; g.lid_top_r = 36; g.offset_y = 8;
            break;
        case LocalMood::STARTLED:
            g.lw = 74; g.lh = 96; g.rw = 74; g.rh = 96; g.radius = 22;
            break;
        case LocalMood::ANGRY:
            g.lw = 66; g.lh = 64; g.rw = 66; g.rh = 64;
            g.lid_top_l = 28; g.lid_top_r = 28;
            g.brow_angle_l = 220; g.brow_angle_r = -220; g.radius = 10;
            break;
        case LocalMood::SAD:
            g.lh = 58; g.rh = 58;
            g.lid_top_l = 24; g.lid_top_r = 24;
            g.brow_angle_l = -180; g.brow_angle_r = 180;
            g.offset_y = 10; g.radius = 20;
            break;
        case LocalMood::FRUSTRATED:
            g.lw = 68; g.rw = 68; g.lh = 38; g.rh = 38;
            g.lid_top_l = 18; g.lid_top_r = 18;
            g.brow_angle_l = 140; g.brow_angle_r = -140;
            g.offset_x = 2.5f * sinf(now_ms * 0.055f);
            g.radius = 8;
            break;
        case LocalMood::HUNGRY:
            g.lw = 68; g.rw = 68; g.lh = 76; g.rh = 76;
            g.lid_top_l = 16; g.lid_top_r = 16;
            g.brow_angle_l = -130; g.brow_angle_r = 130;
            g.offset_y = 6.0f + 3.0f * sinf(now_ms * 0.005f);
            g.radius = 22;
            break;
        case LocalMood::LOVE: {
            float beat = 1.0f + 0.08f * powf(0.5f + 0.5f * sinf(now_ms * 0.009f), 4.0f);
            g.lw = 72 * beat; g.rw = 72 * beat; g.lh = 56 * beat; g.rh = 56 * beat;
            g.cheek_lift = 30; g.offset_y = -6; g.radius = 28;
            break;
        }
        case LocalMood::EXCITED:
            g.lw = 74; g.rw = 74; g.lh = 90; g.rh = 90;
            g.offset_y = -6.0f + 5.0f * sinf(now_ms * 0.015f);
            g.radius = 24;
            break;
        case LocalMood::CONFUSED:
            g.lw = 54; g.lh = 46; g.lid_top_l = 16; g.brow_angle_l = -100;
            g.rw = 74; g.rh = 90;
            g.offset_x = -4; g.offset_y = -2; g.radius = 16;
            break;
        case LocalMood::NEUTRAL:
        default:
            break;
    }
    return g;
}

float lerp_f(float a, float b, float t) { return a + (b - a) * t; }

void set_hidden(lv_obj_t* obj, bool hide) {
    if (!obj) return;
    if (lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN) != hide) {
        if (hide) lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
        else      lv_obj_clear_flag(obj, LV_OBJ_FLAG_HIDDEN);
    }
}

void set_obj_geom(lv_obj_t* obj, ObjGeomCache& c, int x, int y, int w, int h, int rad, int angle = 32767) {
    if (!obj) return;
    if (x != c.x || y != c.y) {
        lv_obj_set_pos(obj, x, y);
        c.x = static_cast<int16_t>(x);
        c.y = static_cast<int16_t>(y);
    }
    bool resized = (w != c.w || h != c.h);
    if (resized) {
        lv_obj_set_size(obj, w, h);
        c.w = static_cast<int16_t>(w);
        c.h = static_cast<int16_t>(h);
    }
    if (rad >= 0 && rad != c.rad) {
        lv_obj_set_style_radius(obj, rad, 0);
        c.rad = static_cast<int16_t>(rad);
    }
    if (angle != 32767 && (resized || angle != c.angle)) {
        lv_obj_set_style_transform_pivot_x(obj, w / 2, 0);
        lv_obj_set_style_transform_pivot_y(obj, h / 2, 0);
        lv_obj_set_style_transform_angle(obj, static_cast<lv_coord_t>(angle), 0);
        c.angle = static_cast<int16_t>(angle);
    }
}

void place_heart(lv_obj_t* parts[3], ObjGeomCache cache[3], int hx, int hy, int s) {
    s = max(12, s & ~1);
    set_obj_geom(parts[0], cache[0], hx - s / 2, hy - s / 2, s, s, max(2, s / 10), 450);

    int dx = static_cast<int>(roundf(0.36f * s));
    int dy = static_cast<int>(roundf(0.34f * s));
    set_obj_geom(parts[1], cache[1], hx - dx - s / 2, hy - dy - s / 2, s, s, LV_RADIUS_CIRCLE);
    set_obj_geom(parts[2], cache[2], hx + dx - s / 2, hy - dy - s / 2, s, s, LV_RADIUS_CIRCLE);
}

void place_bar(lv_obj_t* bar, ObjGeomCache& cache, int bx, int by, int w, int t, int16_t angle_tenths) {
    set_obj_geom(bar, cache, bx - w / 2, by - t / 2, w, t, t / 2, angle_tenths);
}

void update_leds(LocalMood mood, uint32_t now_ms) {
    if (now_ms - last_led_ms < 33U) {
        return;
    }
    last_led_ms = now_ms;
    uint8_t ob_r = 0, ob_g = 0, ob_b = 0;
    for (int i = 0; i < MOOD_LED_COUNT; ++i) {
        uint8_t r = 0, g = 0, b = 0;
        switch (mood) {
            case LocalMood::HAPPY: {
                float v = 0.5f + 0.5f * sinf(now_ms * 0.004f + i * 0.45f);
                r = static_cast<uint8_t>(v * 20);
                g = static_cast<uint8_t>(140 + v * 115);
                b = static_cast<uint8_t>(80 + v * 90);
                break;
            }
            case LocalMood::CURIOUS: {
                int idx = (now_ms / 100U) % MOOD_LED_COUNT;
                int dist = abs(i - idx);
                if (dist == 0) { r = 255; g = 190; }
                else if (dist == 1) { r = 110; g = 80; }
                else { g = 35; b = 50; }
                break;
            }
            case LocalMood::LISTENING: {
                float p = 0.5f + 0.5f * sinf(now_ms * 0.008f);
                g = static_cast<uint8_t>(120 + p * 135);
                b = static_cast<uint8_t>(180 + p * 75);
                break;
            }
            case LocalMood::SPEAKING: {
                float d = fabsf(static_cast<float>(i) - 3.5f);
                float lvl = 2.0f + 2.0f * sinf(now_ms * 0.02f);
                if (d <= lvl) { r = 20; g = 255; b = 220; }
                else { g = 25; b = 35; }
                break;
            }
            case LocalMood::SLEEPY: {
                float br = 0.2f + 0.55f * (0.5f + 0.5f * sinf(now_ms * 0.002f));
                r = static_cast<uint8_t>(130 * br);
                g = static_cast<uint8_t>(40 * br);
                b = static_cast<uint8_t>(220 * br);
                break;
            }
            case LocalMood::STARTLED:
                if (((now_ms / 120U) % 2U) == 0U) { r = 255; g = 60; }
                break;
            case LocalMood::ANGRY: {
                float p = 0.65f + 0.35f * sinf(now_ms * 0.01f);
                r = static_cast<uint8_t>(255 * p);
                g = static_cast<uint8_t>(18 * p);
                b = 10;
                break;
            }
            case LocalMood::SAD: {
                float p = 0.25f + 0.45f * (0.5f + 0.5f * sinf(now_ms * 0.002f));
                r = static_cast<uint8_t>(15 * p);
                g = static_cast<uint8_t>(60 * p);
                b = static_cast<uint8_t>(235 * p);
                break;
            }
            case LocalMood::FRUSTRATED: {
                float p = 0.35f + 0.65f * (0.5f + 0.5f * sinf(now_ms * 0.025f));
                r = static_cast<uint8_t>(255 * p);
                g = static_cast<uint8_t>(75 * p);
                b = 0;
                break;
            }
            case LocalMood::HUNGRY: {
                float p = 0.2f + 0.8f * (0.5f + 0.5f * sinf(now_ms * 0.007f));
                if (i < 2) {
                    r = static_cast<uint8_t>(255 * p);
                    g = static_cast<uint8_t>(65 * p);
                } else {
                    r = 14; g = 4;
                }
                break;
            }
            case LocalMood::LOVE: {
                float p = 0.35f + 0.65f * powf(0.5f + 0.5f * sinf(now_ms * 0.009f), 4.0f);
                r = static_cast<uint8_t>(255 * p);
                g = static_cast<uint8_t>(35 * p);
                b = static_cast<uint8_t>(145 * p);
                break;
            }
            case LocalMood::EXCITED: {
                float v = 0.5f + 0.5f * sinf(now_ms * 0.012f + i * 0.6f);
                r = static_cast<uint8_t>(255 * v);
                g = static_cast<uint8_t>(170 + 85 * (1.0f - v));
                b = static_cast<uint8_t>(220 * (1.0f - v));
                break;
            }
            case LocalMood::CONFUSED: {
                bool alt = (((now_ms / 280U) + i) % 2U) == 0U;
                if (alt) { g = 180; b = 200; }
                else     { r = 140; g = 40; b = 220; }
                break;
            }
            case LocalMood::NEUTRAL:
            default: {
                float br = 0.35f + 0.45f * (0.5f + 0.5f * sinf(now_ms * 0.003f));
                r = static_cast<uint8_t>(((applied_color_hex >> 16) & 0xFFU) * br);
                g = static_cast<uint8_t>(((applied_color_hex >> 8) & 0xFFU) * br);
                b = static_cast<uint8_t>((applied_color_hex & 0xFFU) * br);
                break;
            }
        }
        strip.setPixelColor(i, strip.Color(r, g, b));
        if (i == 3) {
            ob_r = r;
            ob_g = g;
            ob_b = b;
        }
    }
    strip.show();
#ifdef ONBOARD_RGB_LED_PIN
    if (mood == LocalMood::CURIOUS) {
        float p = 0.45f + 0.55f * sinf(now_ms * 0.006f);
        ob_r = static_cast<uint8_t>(255 * p);
        ob_g = static_cast<uint8_t>(170 * p);
        ob_b = 15;
    } else if (mood == LocalMood::SPEAKING) {
        float p = 0.35f + 0.65f * (0.5f + 0.5f * sinf(now_ms * 0.02f));
        ob_r = static_cast<uint8_t>(20 * p);
        ob_g = static_cast<uint8_t>(255 * p);
        ob_b = static_cast<uint8_t>(220 * p);
    } else if (mood == LocalMood::HUNGRY) {
        float p = 0.25f + 0.75f * (0.5f + 0.5f * sinf(now_ms * 0.007f));
        ob_r = static_cast<uint8_t>(255 * p);
        ob_g = static_cast<uint8_t>(65 * p);
        ob_b = 0;
    }
    onboard_led.setPixelColor(0, onboard_led.Color(ob_r, ob_g, ob_b));
    onboard_led.show();
#endif
}

} // namespace

void local_eyes_init() {
    strip.begin();
    strip.setBrightness(64);
    strip.show();
#ifdef ONBOARD_RGB_LED_PIN
    onboard_led.begin();
    onboard_led.setBrightness(36);
    onboard_led.show();
#endif
#ifdef BUZZER_PIN
    ledcSetup(BUZZER_LEDC_CH, 2000, 8);
    ledcAttachPin(BUZZER_PIN, BUZZER_LEDC_CH);
    ledcWriteTone(BUZZER_LEDC_CH, 0);
#endif
#ifdef ANALOG_MIC_PIN
    analogReadResolution(12);
    analogSetPinAttenuation(ANALOG_MIC_PIN, ADC_11db);
    pinMode(ANALOG_MIC_PIN, INPUT_PULLDOWN);
    mic_boot_ms = millis();
#endif

#ifdef TFT_BL
    ledcSetup(BL_LEDC_CH, 5000, 8);
    ledcAttachPin(TFT_BL, BL_LEDC_CH);
    applied_bl_pct = 100;
    write_bl_pwm(applied_bl_pct);
#endif

    tft.begin();
    tft.setRotation(LOCAL_TFT_ROTATION);
    tft.fillScreen(TFT_BLACK);
    Serial.printf("[Grace] TFT %dx%d rot=%d SPI=%dMHz\n", tft.width(), tft.height(), LOCAL_TFT_ROTATION, SPI_FREQUENCY / 1000000);

    lv_init();
    lv_disp_draw_buf_init(&draw_buf, buf1, nullptr, DISP_W * 20);

    static lv_disp_drv_t disp_drv;
    lv_disp_drv_init(&disp_drv);
    disp_drv.hor_res = DISP_W;
    disp_drv.ver_res = DISP_H;
    disp_drv.flush_cb = disp_flush_cb;
    disp_drv.draw_buf = &draw_buf;
    main_disp = lv_disp_drv_register(&disp_drv);

    lv_obj_t* scr = lv_scr_act();
    lv_obj_set_style_bg_color(scr, lv_color_hex(BG_COLOR_HEX), 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    auto make_eye = [&](lv_obj_t*& eye_obj, lv_obj_t*& lid_obj, lv_obj_t*& cheek_obj) {
        eye_obj = lv_obj_create(scr);
        lv_obj_remove_style_all(eye_obj);
        lv_obj_set_style_bg_color(eye_obj, lv_color_hex(DEFAULT_EYE_HEX), 0);
        lv_obj_set_style_bg_opa(eye_obj, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(eye_obj, 18, 0);

        lid_obj = lv_obj_create(scr);
        lv_obj_remove_style_all(lid_obj);
        lv_obj_set_style_bg_color(lid_obj, lv_color_hex(BG_COLOR_HEX), 0);
        lv_obj_set_style_bg_opa(lid_obj, LV_OPA_COVER, 0);

        cheek_obj = lv_obj_create(scr);
        lv_obj_remove_style_all(cheek_obj);
        lv_obj_set_style_bg_color(cheek_obj, lv_color_hex(BG_COLOR_HEX), 0);
        lv_obj_set_style_bg_opa(cheek_obj, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(cheek_obj, LV_RADIUS_CIRCLE, 0);
    };

    make_eye(left_eye, left_lid, left_cheek);
    make_eye(right_eye, right_lid, right_cheek);

    auto make_prim = [&](uint32_t hex) {
        lv_obj_t* obj = lv_obj_create(scr);
        lv_obj_remove_style_all(obj);
        lv_obj_set_style_bg_color(obj, lv_color_hex(hex), 0);
        lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
        lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
        return obj;
    };
    for (int i = 0; i < 3; ++i) {
        heart_l[i] = make_prim(0xFF2D78);
        heart_r[i] = make_prim(0xFF2D78);
    }
    for (int i = 0; i < 4; ++i) {
        chev_bars[i] = make_prim(DEFAULT_EYE_HEX);
    }

    caption_label = lv_label_create(scr);
    lv_obj_set_style_text_color(caption_label, lv_color_hex(0xF1F5F9), 0);
    lv_obj_set_style_text_align(caption_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_bg_opa(caption_label, LV_OPA_TRANSP, 0);
    lv_obj_set_style_text_font(caption_label, (DISP_H < 200) ? &lv_font_montserrat_12 : &lv_font_montserrat_14, 0);
    if (DISP_H < 200) {
        lv_obj_set_pos(caption_label, 4, DISP_H - 52);
        lv_obj_set_size(caption_label, DISP_W - 8, 48);
    } else {
        lv_obj_set_pos(caption_label, 30, 156);
        lv_obj_set_size(caption_label, 180, 56);
    }
    lv_label_set_text(caption_label, "");
    lv_obj_add_flag(caption_label, LV_OBJ_FLAG_HIDDEN);

    caption_page_label = lv_label_create(scr);
    lv_obj_set_style_text_color(caption_page_label, lv_color_hex(0x64748B), 0);
    lv_obj_set_style_bg_opa(caption_page_label, LV_OPA_TRANSP, 0);
    lv_obj_set_style_text_font(caption_page_label, &lv_font_montserrat_12, 0);
    if (DISP_H < 200) {
        lv_obj_set_style_text_align(caption_page_label, LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_set_pos(caption_page_label, DISP_W - 36, 2);
        lv_obj_set_size(caption_page_label, 34, 14);
    } else {
        lv_obj_set_style_text_align(caption_page_label, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_pos(caption_page_label, 96, 212);
        lv_obj_set_size(caption_page_label, 48, 16);
    }
    lv_label_set_text(caption_page_label, "");
    lv_obj_add_flag(caption_page_label, LV_OBJ_FLAG_HIDDEN);

    glance_label = lv_label_create(scr);
    lv_obj_set_style_text_color(glance_label, lv_color_hex(0x94A3B8), 0);
    lv_obj_set_style_text_align(glance_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_bg_opa(glance_label, LV_OPA_TRANSP, 0);
    lv_obj_set_style_text_font(glance_label, &lv_font_montserrat_12, 0);
    if (DISP_H < 200) {
        lv_obj_set_pos(glance_label, 4, DISP_H - 16);
        lv_obj_set_size(glance_label, DISP_W - 8, 14);
    } else {
        lv_obj_set_pos(glance_label, 36, 198);
        lv_obj_set_size(glance_label, 168, 16);
    }
    lv_label_set_text(glance_label, "");
    lv_obj_add_flag(glance_label, LV_OBJ_FLAG_HIDDEN);

    last_interaction_ms = millis();
}

void local_eyes_set_mood(const char* mood_str, uint32_t duration_ms) {
    LocalMood m = parse_mood(mood_str);
    uint32_t now = millis();
    portENTER_CRITICAL(&mood_mux);
    target_mood = m;
    mood_expire_ms = (duration_ms > 0) ? (now + duration_ms) : 0;
    if (duration_ms > 0 && mood_expire_ms == 0) mood_expire_ms = 1;
    last_interaction_ms = now;
    mood_trigger_seq++;
    portEXIT_CRITICAL(&mood_mux);
}

void local_eyes_set_color_hex(const char* hex_str) {
    if (!hex_str) return;
    const char* p = (hex_str[0] == '#') ? (hex_str + 1) : hex_str;
    uint32_t val = static_cast<uint32_t>(strtoul(p, nullptr, 16)) & 0xFFFFFFU;
    uint32_t now = millis();
    portENTER_CRITICAL(&mood_mux);
    target_color_hex = val;
    last_interaction_ms = now;
    portEXIT_CRITICAL(&mood_mux);
}

void local_eyes_show_text(const char* text, uint32_t duration_ms) {
    if (!text || text[0] == '\0') return;
    static SemaphoreHandle_t text_buf_mutex = xSemaphoreCreateMutex();
    static char clean[484];
    static char pages[MAX_CAP_PAGES][CAP_PAGE_BUF];
    static uint32_t durs[MAX_CAP_PAGES];
    if (!text_buf_mutex || xSemaphoreTake(text_buf_mutex, pdMS_TO_TICKS(50)) != pdTRUE) return;

    size_t clen = 0;
    bool prev_space = true;
    for (size_t i = 0; clen < 480 && text[i] != '\0'; ++i) {
        char c = text[i];
        if (c == '\r' || c == '\n' || c == '\t') c = ' ';
        if (c == ' ') {
            if (!prev_space) {
                clean[clen++] = ' ';
                prev_space = true;
            }
        } else {
            clean[clen++] = c;
            prev_space = false;
        }
    }
    while (clen > 0 && clean[clen - 1] == ' ') clen--;
    clean[clen] = '\0';
    if (clen == 0) {
        xSemaphoreGive(text_buf_mutex);
        return;
    }

    const size_t max_chars = (DISP_W < 200) ? 39U : 54U;
    uint8_t count = 0;
    size_t pos = 0;

    while (pos < clen && count < MAX_CAP_PAGES) {
        while (pos < clen && clean[pos] == ' ') pos++;
        if (pos >= clen) break;

        size_t rem = clen - pos;
        size_t take = rem;
        bool has_more = false;
        if (rem > max_chars) {
            if (count + 1 == MAX_CAP_PAGES) {
                take = max_chars;
            } else {
                size_t split = max_chars;
                while (split > max_chars / 2 && clean[pos + split] != ' ') {
                    split--;
                }
                take = (clean[pos + split] == ' ') ? split : max_chars;
                has_more = true;
            }
        }

        if (pos + take < clen) {
            while (take > 0 && (static_cast<uint8_t>(clean[pos + take]) & 0xC0U) == 0x80U) {
                take--;
            }
            if (take == 0) take = 1;
        }
        size_t advance = take;
        while (take > 0 && clean[pos + take - 1] == ' ') take--;
        if (take > CAP_PAGE_BUF - 4) {
            take = CAP_PAGE_BUF - 4;
            while (take > 0 && (static_cast<uint8_t>(clean[pos + take]) & 0xC0U) == 0x80U) {
                take--;
            }
        }
        memcpy(pages[count], clean + pos, take);
        if (has_more) {
            pages[count][take++] = '.';
            pages[count][take++] = '.';
            pages[count][take++] = '.';
        }
        pages[count][take] = '\0';

        uint32_t d = 2200U + static_cast<uint32_t>(take) * 90U;
        uint8_t spd = reading_speed_mode;
        if (spd == 0) {
            d = (d * 135U) / 100U;
        } else if (spd == 2) {
            d = (d * 70U) / 100U;
        }
        if (d < 2200U) d = 2200U;
        if (d > 10000U) d = 10000U;
        durs[count] = d;
        count++;
        pos += advance;
    }
    if (count == 0) {
        xSemaphoreGive(text_buf_mutex);
        return;
    }
    durs[count - 1] += 1000U;

    uint32_t total_auto_ms = 0;
    for (uint8_t i = 0; i < count; ++i) total_auto_ms += durs[i];
    uint32_t total_dur = total_auto_ms;
    if (duration_ms > total_auto_ms && total_auto_ms > 0) {
        total_dur = duration_ms;
        for (uint8_t i = 0; i < count; ++i) {
            durs[i] = static_cast<uint32_t>((static_cast<uint64_t>(durs[i]) * duration_ms) / total_auto_ms);
        }
    }

    uint32_t now = millis();
    portENTER_CRITICAL(&mood_mux);
    for (uint8_t i = 0; i < count; ++i) {
        strncpy(caption_pages[i], pages[i], CAP_PAGE_BUF - 1);
        caption_pages[i][CAP_PAGE_BUF - 1] = '\0';
        caption_page_dur[i] = durs[i];
    }
    caption_page_count = count;
    caption_page_idx = 0;
    caption_page_expire_ms = now + durs[0];
    caption_dirty = true;
    last_interaction_ms = now;
    if (target_mood == LocalMood::NEUTRAL) {
        target_mood = LocalMood::SPEAKING;
        mood_expire_ms = now + min(total_dur, static_cast<uint32_t>(5000U));
        if (mood_expire_ms == 0) mood_expire_ms = 1;
    }
    portEXIT_CRITICAL(&mood_mux);
    xSemaphoreGive(text_buf_mutex);
}

void local_eyes_handle_json(const char* line, size_t len) {
    if (!line || len == 0) return;
    JsonDocument doc;
    if (deserializeJson(doc, line, len)) return;
    const char* op = doc["op"] | "";
    if (strcmp(op, "emote") == 0) {
        const char* val = doc["val"] | "neutral";
        uint32_t ms = doc["ms"] | 0;
        local_eyes_set_mood(val, ms);
        if (!doc["color"].isNull()) {
            local_eyes_set_color_hex(doc["color"].as<const char*>());
        }
    } else if (strcmp(op, "color") == 0) {
        if (!doc["hex"].isNull()) {
            local_eyes_set_color_hex(doc["hex"].as<const char*>());
        }
    } else if (strcmp(op, "say") == 0) {
        const char* txt = doc["text"] | "";
        uint32_t ms = doc["ms"] | 0;
        local_eyes_show_text(txt, ms);
    }
}

void local_eyes_update() {
    uint32_t now = 0;

    char cap_buf[CAP_PAGE_BUF];
    bool cap_dirty = false;
    bool caption_active = false;
    uint8_t cap_idx_snap = 0;
    uint8_t cap_cnt_snap = 0;

    portENTER_CRITICAL(&mood_mux);
    now = millis();
    LocalMood mood = target_mood;
    uint32_t trig_seq = mood_trigger_seq;
    uint32_t desired_color = target_color_hex;
    uint32_t interacted_at = last_interaction_ms;
    bool has_expire = (mood_expire_ms > 0);
    if (mood_expire_ms > 0 && static_cast<int32_t>(now - mood_expire_ms) >= 0) {
        target_mood = LocalMood::NEUTRAL;
        mood = LocalMood::NEUTRAL;
        mood_expire_ms = 0;
        has_expire = false;
    }
    if (caption_page_count > 0 && static_cast<int32_t>(now - caption_page_expire_ms) >= 0) {
        if (caption_page_idx + 1 < caption_page_count) {
            caption_page_idx++;
            caption_page_expire_ms = now + caption_page_dur[caption_page_idx];
            caption_dirty = true;
            last_interaction_ms = now;
            interacted_at = now;
        } else {
            caption_page_count = 0;
            caption_page_expire_ms = 0;
        }
    }
    if (caption_dirty && caption_page_count > 0) {
        strncpy(cap_buf, caption_pages[caption_page_idx], CAP_PAGE_BUF - 1);
        cap_buf[CAP_PAGE_BUF - 1] = '\0';
        caption_dirty = false;
        cap_dirty = true;
    }
    caption_active = (caption_page_count > 0);
    cap_idx_snap = caption_page_idx;
    cap_cnt_snap = caption_page_count;
    portEXIT_CRITICAL(&mood_mux);

    if (cap_dirty && caption_label) {
        lv_label_set_long_mode(caption_label, LV_LABEL_LONG_WRAP);
        lv_label_set_text(caption_label, cap_buf);
        lv_obj_clear_flag(caption_label, LV_OBJ_FLAG_HIDDEN);
        if (caption_page_label) {
            if (cap_cnt_snap > 1) {
                char pg_buf[12];
                snprintf(pg_buf, sizeof(pg_buf), "%u/%u", static_cast<unsigned>(cap_idx_snap + 1), static_cast<unsigned>(cap_cnt_snap));
                lv_label_set_text(caption_page_label, pg_buf);
                lv_obj_clear_flag(caption_page_label, LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_obj_add_flag(caption_page_label, LV_OBJ_FLAG_HIDDEN);
            }
        }
    }

    if (!caption_active && caption_label) {
        lv_obj_add_flag(caption_label, LV_OBJ_FLAG_HIDDEN);
        if (caption_page_label) lv_obj_add_flag(caption_page_label, LV_OBJ_FLAG_HIDDEN);
    }
    caption_lift = lerp_f(caption_lift, caption_active ? 1.0f : 0.0f, 0.22f);

    const uint32_t idle_elapsed = (static_cast<int32_t>(now - interacted_at) > 0) ? (now - interacted_at) : 0U;
    bool show_glance = desk_clock_enabled && !caption_active &&
                       (mood == LocalMood::NEUTRAL) && !has_expire &&
                       (idle_elapsed >= 15000U);
    if (glance_label) {
        if (!show_glance) {
            lv_obj_add_flag(glance_label, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_clear_flag(glance_label, LV_OBJ_FLAG_HIDDEN);
            if (last_glance_ms == 0 || (now - last_glance_ms) >= 1000U) {
                last_glance_ms = now;
                String tm = grace_cron_short_time();
                int bp = grace_power_get_battery_pct();
                char gbuf[40];
                if (tm.length() > 0 && bp >= 0) {
                    snprintf(gbuf, sizeof(gbuf), "%s | %d%%", tm.c_str(), bp);
                } else if (tm.length() > 0) {
                    snprintf(gbuf, sizeof(gbuf), "%s | %.0fC", tm.c_str(), sys_perf_get_temp_c());
                } else if (bp >= 0) {
                    snprintf(gbuf, sizeof(gbuf), "%d%% | %.0fC", bp, sys_perf_get_temp_c());
                } else {
                    snprintf(gbuf, sizeof(gbuf), "%.1fC", sys_perf_get_temp_c());
                }
                lv_label_set_text(glance_label, gbuf);
            }
        }
    }

    if (desired_color != applied_color_hex) {
        applied_color_hex = desired_color;
        lv_color_t c = lv_color_hex(desired_color);
        lv_obj_set_style_bg_color(left_eye, c, 0);
        lv_obj_set_style_bg_color(right_eye, c, 0);
        for (int i = 0; i < 4; ++i) {
            if (chev_bars[i]) lv_obj_set_style_bg_color(chev_bars[i], c, 0);
        }
    }

#ifdef ANALOG_MIC_PIN
    if (static_cast<int32_t>(now - next_mic_sample_ms) >= 0) {
        next_mic_sample_ms = now + 40U;
        int min_v = 4095, max_v = 0;
        long sum_v = 0;
        for (int s = 0; s < 8; ++s) {
            int v = analogRead(ANALOG_MIC_PIN);
            if (v < min_v) min_v = v;
            if (v > max_v) max_v = v;
            sum_v += v;
        }
        int avg_v = static_cast<int>(sum_v / 8);
        int pp = max_v - min_v;
        if (avg_v > 400 && avg_v < 3700) {
            if (now - mic_boot_ms < 2500U) {
                mic_floor = mic_floor * 0.85f + static_cast<float>(pp) * 0.15f;
            } else {
                int thresh = max(650, static_cast<int>(mic_floor * 3.0f));
                if (pp > thresh && static_cast<int32_t>(now - mic_cooldown_until_ms) >= 0) {
                    mic_cooldown_until_ms = now + 3000U;
                    if (pp > 1600) {
                        local_eyes_set_mood("startled", 1500);
                    } else {
                        local_eyes_set_mood("curious", 2200);
                    }
                    portENTER_CRITICAL(&mood_mux);
                    mood = target_mood;
                    trig_seq = mood_trigger_seq;
                    interacted_at = now;
                    has_expire = (mood_expire_ms > 0);
                    portEXIT_CRITICAL(&mood_mux);
                } else if (pp <= thresh) {
                    mic_floor = mic_floor * 0.96f + static_cast<float>(pp) * 0.04f;
                }
            }
        }
    }
#endif

#ifdef BUZZER_PIN
    if (trig_seq != last_chirp_seq) {
        last_chirp_seq = trig_seq;
        last_chirp_mood = mood;
        trigger_mood_chirp(mood);
    } else if (mood != last_chirp_mood) {
        last_chirp_mood = mood;
        if (mood != LocalMood::NEUTRAL) {
            trigger_mood_chirp(mood);
        }
    }
    tick_chirp(now);
#endif

    LocalMood display_mood = mood;
    bool is_dozing = false;
    bool is_bored = false;

    if (mood == LocalMood::NEUTRAL && !has_expire) {
        const uint32_t idle_ms = (static_cast<int32_t>(now - interacted_at) > 0) ? (now - interacted_at) : 0U;
        if (idle_ms < 25000U) {
            idle_phase = IdlePhase::AWAKE;
            next_idle_event_ms = interacted_at + 26000U;
        } else if (idle_ms < 55000U) {
            if (idle_phase == IdlePhase::SLEEPY || idle_phase == IdlePhase::DOZING) {
                idle_phase = IdlePhase::AWAKE;
            }
            if (idle_phase == IdlePhase::AWAKE && static_cast<int32_t>(now - next_idle_event_ms) >= 0) {
                if ((esp_random() % 2U) == 0U) {
                    idle_phase = IdlePhase::CURIOUS_GLANCE;
                    idle_phase_end_ms = now + 2500U + (esp_random() % 1500U);
                    saccade_x = ((esp_random() % 2U) == 0U) ? -24.0f : 24.0f;
                    saccade_y = static_cast<float>(static_cast<int32_t>(esp_random() % 11) - 5);
                } else {
                    idle_phase = IdlePhase::BORED;
                    idle_phase_end_ms = now + 3500U + (esp_random() % 2000U);
                    saccade_x = static_cast<float>(static_cast<int32_t>(esp_random() % 21) - 10);
                    saccade_y = 4.0f;
                }
            } else if (idle_phase != IdlePhase::AWAKE && static_cast<int32_t>(now - idle_phase_end_ms) >= 0) {
                idle_phase = IdlePhase::AWAKE;
                next_idle_event_ms = now + 4500U + (esp_random() % 4500U);
            }
        } else if (idle_ms < 90000U) {
            idle_phase = IdlePhase::SLEEPY;
        } else {
            if (idle_phase != IdlePhase::DOZING && idle_phase != IdlePhase::CURIOUS_GLANCE && idle_phase != IdlePhase::SLEEPY) {
                idle_phase = IdlePhase::DOZING;
                idle_phase_end_ms = now + 18000U + (esp_random() % 12000U);
            } else if (idle_phase == IdlePhase::SLEEPY) {
                idle_phase = IdlePhase::DOZING;
                idle_phase_end_ms = now + 18000U + (esp_random() % 12000U);
            } else if (static_cast<int32_t>(now - idle_phase_end_ms) >= 0) {
                if (idle_phase == IdlePhase::DOZING) {
                    idle_phase = IdlePhase::CURIOUS_GLANCE;
                    idle_phase_end_ms = now + 3000U + (esp_random() % 1200U);
                    saccade_x = ((esp_random() % 2U) == 0U) ? -22.0f : 22.0f;
                    saccade_y = -4.0f;
                } else {
                    idle_phase = IdlePhase::DOZING;
                    idle_phase_end_ms = now + 18000U + (esp_random() % 12000U);
                }
            }
        }

        if (idle_phase == IdlePhase::CURIOUS_GLANCE) {
            display_mood = LocalMood::CURIOUS;
        } else if (idle_phase == IdlePhase::BORED) {
            is_bored = true;
        } else if (idle_phase == IdlePhase::SLEEPY) {
            display_mood = LocalMood::SLEEPY;
        } else if (idle_phase == IdlePhase::DOZING) {
            display_mood = LocalMood::SLEEPY;
            is_dozing = true;
        }
    } else {
        idle_phase = IdlePhase::AWAKE;
    }
    idle_sleepy_flag = (idle_phase == IdlePhase::SLEEPY || idle_phase == IdlePhase::DOZING);

    if (static_cast<int32_t>(now - next_saccade_ms) >= 0) {
        if (display_mood == LocalMood::NEUTRAL && !is_bored) {
            uint32_t roll = esp_random() % 100U;
            if (roll < 55U) {
                saccade_x = static_cast<float>(static_cast<int32_t>(esp_random() % 53) - 26);
                saccade_y = static_cast<float>(static_cast<int32_t>(esp_random() % 29) - 14);
                next_saccade_ms = now + 1500U + (esp_random() % 2100U);
            } else if (roll < 80U) {
                saccade_x = 0.0f;
                saccade_y = 0.0f;
                next_saccade_ms = now + 1400U + (esp_random() % 1600U);
            } else {
                saccade_x = static_cast<float>(static_cast<int32_t>(esp_random() % 45) - 22);
                saccade_y = static_cast<float>(static_cast<int32_t>(esp_random() % 21) - 10);
                next_saccade_ms = now + 550U + (esp_random() % 350U);
            }
        } else if (display_mood == LocalMood::LISTENING || (display_mood == LocalMood::CURIOUS && idle_phase != IdlePhase::CURIOUS_GLANCE)) {
            saccade_x = static_cast<float>(static_cast<int32_t>(esp_random() % 25) - 12);
            saccade_y = static_cast<float>(static_cast<int32_t>(esp_random() % 15) - 7);
            next_saccade_ms = now + 1400U + (esp_random() % 2000U);
        } else if (idle_phase != IdlePhase::CURIOUS_GLANCE && !is_bored) {
            saccade_x = 0.0f;
            saccade_y = 0.0f;
            next_saccade_ms = now + 1500U;
        } else {
            next_saccade_ms = now + 1200U;
        }
    }

    if (!blinking && static_cast<int32_t>(now - next_blink_ms) >= 0) {
        blinking = true;
        blink_start_ms = now;
        if (double_blink_pending) {
            double_blink_pending = false;
            next_blink_ms = now + 2600U + (esp_random() % 3200U);
        } else if (display_mood == LocalMood::SLEEPY || is_bored) {
            next_blink_ms = now + 4500U + (esp_random() % 2000U);
        } else if ((esp_random() % 100U) < 18U) {
            double_blink_pending = true;
            next_blink_ms = now + 280U;
        } else {
            next_blink_ms = now + 2600U + (esp_random() % 3200U);
        }
    }

    float blink_scale = 1.0f;
    if (blinking) {
        uint32_t dt = now - blink_start_ms;
        if (dt < 75)      blink_scale = 1.0f - (static_cast<float>(dt) / 75.0f) * 0.9f;
        else if (dt < 150) blink_scale = 0.1f + (static_cast<float>(dt - 75) / 75.0f) * 0.9f;
        else               blinking = false;
    }

    EyeGeometry tgt = target_geometry_for(display_mood, now);
    if (is_bored) {
        tgt.lh = 66; tgt.rh = 66;
        tgt.lid_top_l = 22; tgt.lid_top_r = 22;
        tgt.offset_y = 6;
    } else if (is_dozing) {
        float bob = 2.5f * sinf(now * 0.0022f);
        tgt.lh = 18; tgt.rh = 18;
        tgt.lid_top_l = 4; tgt.lid_top_r = 4;
        tgt.offset_y = 10.0f + bob;
        tgt.radius = 9;
    } else if (display_mood == LocalMood::SLEEPY) {
        tgt.offset_y += 3.0f * sinf(now * 0.0022f);
    }

    const float k = 0.22f;
    cur_geo.lw           = lerp_f(cur_geo.lw, tgt.lw, k);
    cur_geo.lh           = lerp_f(cur_geo.lh, tgt.lh, k);
    cur_geo.rw           = lerp_f(cur_geo.rw, tgt.rw, k);
    cur_geo.rh           = lerp_f(cur_geo.rh, tgt.rh, k);
    cur_geo.offset_x     = lerp_f(cur_geo.offset_x, tgt.offset_x + saccade_x, k);
    cur_geo.offset_y     = lerp_f(cur_geo.offset_y, tgt.offset_y + saccade_y, k);
    cur_geo.lid_top_l    = lerp_f(cur_geo.lid_top_l, tgt.lid_top_l, k);
    cur_geo.lid_top_r    = lerp_f(cur_geo.lid_top_r, tgt.lid_top_r, k);
    cur_geo.brow_angle_l = lerp_f(cur_geo.brow_angle_l, tgt.brow_angle_l, k);
    cur_geo.brow_angle_r = lerp_f(cur_geo.brow_angle_r, tgt.brow_angle_r, k);
    cur_geo.cheek_lift   = lerp_f(cur_geo.cheek_lift, tgt.cheek_lift, k);
    cur_geo.radius       = lerp_f(cur_geo.radius, tgt.radius, k);

    const int cx = DISP_W / 2;
    const int cy = DISP_H / 2;
    const int eye_gap = static_cast<int>(42.0f * GAP_SCALE);
    float cap_scale = 1.0f - 0.15f * caption_lift;

    bool show_hearts = (display_mood == LocalMood::LOVE);
    bool show_chevs  = (display_mood == LocalMood::FRUSTRATED);
    bool show_normal = (!show_hearts && !show_chevs);

    set_hidden(left_eye,    !show_normal);
    set_hidden(right_eye,   !show_normal);
    set_hidden(left_lid,    !show_normal);
    set_hidden(right_lid,   !show_normal);
    set_hidden(left_cheek,  !show_normal);
    set_hidden(right_cheek, !show_normal);
    for (int i = 0; i < 3; ++i) {
        set_hidden(heart_l[i], !show_hearts);
        set_hidden(heart_r[i], !show_hearts);
    }
    for (int i = 0; i < 4; ++i) {
        set_hidden(chev_bars[i], !show_chevs);
    }

    if (show_hearts) {
        float phase = fmodf(now * 0.00125f, 1.0f);
        float b1 = expf(-powf((phase - 0.14f) / 0.055f, 2.0f));
        float b2 = 0.72f * expf(-powf((phase - 0.31f) / 0.055f, 2.0f));
        float beat = 1.0f + 0.16f * (b1 + b2);
        int s = max(12, static_cast<int>(38.0f * EYE_SCALE * cap_scale * beat) & ~1);
        int hy = cy + static_cast<int>((-4.0f - 24.0f * caption_lift) * EYE_SCALE) + static_cast<int>(s * 0.10f);
        place_heart(heart_l, gc_heart_l, cx - eye_gap, hy, s);
        place_heart(heart_r, gc_heart_r, cx + eye_gap, hy, s);
    } else if (show_chevs) {
        float jx = 2.5f * sinf(now * 0.055f);
        float jy = 1.4f * cosf(now * 0.043f);
        float squeeze = 1.0f - 0.06f * (0.5f + 0.5f * sinf(now * 0.018f));
        int bar_w = max(18, static_cast<int>(56.0f * EYE_SCALE * cap_scale * squeeze));
        int bar_t = max(6, static_cast<int>(13.0f * EYE_SCALE * cap_scale));
        int half_len = (bar_w - bar_t) / 2;
        int dy_bar = max(4, static_cast<int>(roundf(half_len * 0.5f)));
        int by = cy + static_cast<int>((jy - 24.0f * caption_lift) * EYE_SCALE);
        int lcx = cx - eye_gap + static_cast<int>(jx * GAP_SCALE);
        int rcx = cx + eye_gap + static_cast<int>(jx * GAP_SCALE);
        place_bar(chev_bars[0], gc_chev[0], lcx, by - dy_bar, bar_w, bar_t,  300);
        place_bar(chev_bars[1], gc_chev[1], lcx, by + dy_bar, bar_w, bar_t, -300);
        place_bar(chev_bars[2], gc_chev[2], rcx, by - dy_bar, bar_w, bar_t, -300);
        place_bar(chev_bars[3], gc_chev[3], rcx, by + dy_bar, bar_w, bar_t,  300);
    } else {
        float turn = cur_geo.offset_x / 26.0f;
        if (turn > 1.0f) turn = 1.0f;
        if (turn < -1.0f) turn = -1.0f;
        float l_persp = 1.0f - 0.07f * turn;
        float r_persp = 1.0f + 0.07f * turn;

        int lw = max(6, static_cast<int>(cur_geo.lw * EYE_SCALE * l_persp));
        int lh = max(6, static_cast<int>(cur_geo.lh * EYE_SCALE * l_persp * cap_scale * blink_scale));
        int rw = max(6, static_cast<int>(cur_geo.rw * EYE_SCALE * r_persp));
        int rh = max(6, static_cast<int>(cur_geo.rh * EYE_SCALE * r_persp * cap_scale * blink_scale));

        int off_x = static_cast<int>(cur_geo.offset_x * GAP_SCALE);
        int off_y = static_cast<int>((cur_geo.offset_y - 24.0f * caption_lift) * EYE_SCALE);
        int lx = cx - eye_gap - lw / 2 + off_x;
        int ly = cy - lh / 2 + off_y;
        int rx = cx + eye_gap - rw / 2 + off_x;
        int ry = cy - rh / 2 + off_y;

        int rad = max(4, static_cast<int>(cur_geo.radius * EYE_SCALE));
        set_obj_geom(left_eye, gc_eye_l, lx, ly, lw, lh, rad);
        set_obj_geom(right_eye, gc_eye_r, rx, ry, rw, rh, rad);

        int lid_pad_w = max(12, static_cast<int>(26.0f * EYE_SCALE));
        int lid_pad_x = lid_pad_w / 2;
        int lid_pad_y = max(6, static_cast<int>(10.0f * EYE_SCALE));

        int lid_l_w = lw + lid_pad_w;
        int lid_l_h = max(0, static_cast<int>(cur_geo.lid_top_l * EYE_SCALE));
        set_obj_geom(left_lid, gc_lid_l, lx - lid_pad_x, ly - lid_pad_y, lid_l_w, lid_l_h, -1, static_cast<int>(cur_geo.brow_angle_l));

        int lid_r_w = rw + lid_pad_w;
        int lid_r_h = max(0, static_cast<int>(cur_geo.lid_top_r * EYE_SCALE));
        set_obj_geom(right_lid, gc_lid_r, rx - lid_pad_x, ry - lid_pad_y, lid_r_w, lid_r_h, -1, static_cast<int>(cur_geo.brow_angle_r));

        int cheek_pad_w = max(8, static_cast<int>(16.0f * EYE_SCALE));
        int cheek_pad_x = cheek_pad_w / 2;
        int cheek_d_l = lw + cheek_pad_w;
        int cheek_d_r = rw + cheek_pad_w;
        int lift = static_cast<int>(cur_geo.cheek_lift * EYE_SCALE);
        set_obj_geom(left_cheek, gc_cheek_l, lx - cheek_pad_x, ly + lh + 2 - lift, cheek_d_l, cheek_d_l, -1);
        set_obj_geom(right_cheek, gc_cheek_r, rx - cheek_pad_x, ry + rh + 2 - lift, cheek_d_r, cheek_d_r, -1);
    }

    lv_timer_handler();
    update_leds(display_mood, now);

    uint8_t tgt_bl = target_bl_pct;
    if (applied_bl_pct != tgt_bl) {
        int diff = static_cast<int>(tgt_bl) - static_cast<int>(applied_bl_pct);
        int step = (diff > 4) ? 4 : ((diff < -4) ? -4 : diff);
        applied_bl_pct = static_cast<uint8_t>(static_cast<int>(applied_bl_pct) + step);
#ifdef TFT_BL
        write_bl_pwm(applied_bl_pct);
#endif
    }
    uint32_t tgt_fd = target_frame_delay_ms;
    if (applied_frame_delay_ms != tgt_fd && main_disp && main_disp->refr_timer) {
        applied_frame_delay_ms = tgt_fd;
        lv_timer_set_period(main_disp->refr_timer, applied_frame_delay_ms);
    }

    fps_frames++;
    if (fps_window_ms == 0) {
        fps_window_ms = now;
    } else if (now - fps_window_ms >= 1000U) {
        current_fps = fps_frames;
        fps_frames = 0;
        fps_window_ms = now;
    }
}

uint16_t local_eyes_get_fps() {
    return current_fps;
}

void local_eyes_set_backlight_pct(uint8_t pct) {
    target_bl_pct = (pct > 100) ? 100 : pct;
}

uint8_t local_eyes_get_backlight_pct() {
    return target_bl_pct;
}

bool local_eyes_is_idle_sleepy() {
    return idle_sleepy_flag;
}

void local_eyes_set_frame_delay_ms(uint32_t ms) {
    if (ms < 10U) ms = 10U;
    if (ms > 100U) ms = 100U;
    target_frame_delay_ms = ms;
}

uint32_t local_eyes_get_frame_delay_ms() {
    return target_frame_delay_ms;
}

uint32_t local_eyes_get_spi_mhz() {
    return SPI_FREQUENCY / 1000000U;
}

void local_eyes_set_reading_speed(const char* mode) {
    if (!mode) return;
    if (strcmp(mode, "slow") == 0) reading_speed_mode = 0;
    else if (strcmp(mode, "fast") == 0) reading_speed_mode = 2;
    else reading_speed_mode = 1;
}

const char* local_eyes_get_reading_speed() {
    if (reading_speed_mode == 0) return "slow";
    if (reading_speed_mode == 2) return "fast";
    return "normal";
}

void local_eyes_set_desk_clock(bool enabled) {
    desk_clock_enabled = enabled;
}

bool local_eyes_get_desk_clock() {
    return desk_clock_enabled;
}

#else

void local_eyes_init() {}
void local_eyes_update() {}
void local_eyes_set_mood(const char*, uint32_t) {}
void local_eyes_set_color_hex(const char*) {}
void local_eyes_show_text(const char*, uint32_t) {}
void local_eyes_handle_json(const char*, size_t) {}
uint16_t local_eyes_get_fps() { return 0; }
void local_eyes_set_backlight_pct(uint8_t) {}
uint8_t local_eyes_get_backlight_pct() { return 100; }
bool local_eyes_is_idle_sleepy() { return false; }
void local_eyes_set_frame_delay_ms(uint32_t) {}
uint32_t local_eyes_get_frame_delay_ms() { return 16; }
uint32_t local_eyes_get_spi_mhz() { return 0; }
void local_eyes_set_reading_speed(const char*) {}
const char* local_eyes_get_reading_speed() { return "normal"; }
void local_eyes_set_desk_clock(bool) {}
bool local_eyes_get_desk_clock() { return false; }

#endif
