#include "eyes_lvgl.h"
#include "pins.h"
#include "config.h"

#include <TFT_eSPI.h>
#include <lvgl.h>

namespace {

constexpr uint8_t BLK_LEDC_CH   = 4;
constexpr uint32_t BLK_LEDC_HZ  = 5000;
constexpr uint8_t BLK_LEDC_BITS = 8;

// Cyan Vector-style eye color
constexpr uint32_t EYE_COLOR_HEX = 0x00E5FF;
constexpr uint32_t BG_COLOR_HEX  = 0x000000;

TFT_eSPI tft = TFT_eSPI();
lv_disp_draw_buf_t draw_buf;
lv_color_t buf1[DISPLAY_WIDTH * 20];

lv_obj_t* left_eye  = nullptr;
lv_obj_t* right_eye = nullptr;
lv_obj_t* left_lid  = nullptr;
lv_obj_t* right_lid = nullptr;

portMUX_TYPE mood_mux = portMUX_INITIALIZER_UNLOCKED;
volatile EyeMood target_mood = EyeMood::NEUTRAL;
volatile uint32_t mood_expire_ms = 0;

struct EyeGeometry {
    float lw, lh;
    float rw, rh;
    float offset_x, offset_y;
    float lid_top_l, lid_top_r;
    int radius;
};

EyeGeometry cur_geo = {64, 80, 64, 80, 0, 0, 0, 0, 18};

uint32_t next_blink_ms = 2500;
bool blinking = false;
uint32_t blink_start_ms = 0;

uint32_t next_saccade_ms = 1800;
float saccade_x = 0.0f;
float saccade_y = 0.0f;

void disp_flush_cb(lv_disp_drv_t* disp, const lv_area_t* area, lv_color_t* color_p) {
    uint32_t w = static_cast<uint32_t>(area->x2 - area->x1 + 1);
    uint32_t h = static_cast<uint32_t>(area->y2 - area->y1 + 1);
    tft.startWrite();
    tft.setAddrWindow(area->x1, area->y1, w, h);
    tft.pushColors(reinterpret_cast<uint16_t*>(&color_p->full), w * h, true);
    tft.endWrite();
    lv_disp_flush_ready(disp);
}

EyeGeometry target_geometry_for(EyeMood mood, uint32_t now_ms) {
    EyeGeometry g = {64, 80, 64, 80, 0, 0, 0, 0, 18};
    switch (mood) {
        case EyeMood::HAPPY:
            g.lh = 52; g.rh = 52;
            g.lw = 70; g.rw = 70;
            g.offset_y = -6;
            g.radius = 26;
            break;
        case EyeMood::CURIOUS:
            g.lw = 58; g.lh = 72;
            g.rw = 72; g.rh = 88;
            g.offset_x = 4;
            g.offset_y = -4;
            break;
        case EyeMood::LISTENING:
            g.lw = 68; g.lh = 86;
            g.rw = 68; g.rh = 86;
            g.offset_y = -4;
            break;
        case EyeMood::SPEAKING: {
            float pulse = 1.0f + 0.14f * sinf(now_ms * 0.018f);
            g.lw = 64; g.rw = 64;
            g.lh = 72 * pulse; g.rh = 72 * pulse;
            break;
        }
        case EyeMood::SLEEPY:
            g.lh = 60; g.rh = 60;
            g.lid_top_l = 36; g.lid_top_r = 36;
            g.offset_y = 8;
            break;
        case EyeMood::STARTLED:
            g.lw = 74; g.lh = 96;
            g.rw = 74; g.rh = 96;
            g.radius = 22;
            break;
        case EyeMood::ANGRY:
            g.lw = 66; g.lh = 60;
            g.rw = 66; g.rh = 60;
            g.lid_top_l = 24; g.lid_top_r = 24;
            g.radius = 10;
            break;
        case EyeMood::NEUTRAL:
        default:
            break;
    }
    return g;
}

float lerp_f(float a, float b, float t) {
    return a + (b - a) * t;
}

} // namespace

void eyes_init() {
    if (PIN_TFT_BLK >= 0) {
        ledcSetup(BLK_LEDC_CH, BLK_LEDC_HZ, BLK_LEDC_BITS);
        ledcAttachPin(PIN_TFT_BLK, BLK_LEDC_CH);
        eyes_set_brightness(85);
    }

    tft.begin();
    tft.setRotation(DISPLAY_ROTATION);
    tft.fillScreen(TFT_BLACK);

    lv_init();
    lv_disp_draw_buf_init(&draw_buf, buf1, nullptr, DISPLAY_WIDTH * 20);

    static lv_disp_drv_t disp_drv;
    lv_disp_drv_init(&disp_drv);
    disp_drv.hor_res = DISPLAY_WIDTH;
    disp_drv.ver_res = DISPLAY_HEIGHT;
    disp_drv.flush_cb = disp_flush_cb;
    disp_drv.draw_buf = &draw_buf;
    lv_disp_drv_register(&disp_drv);

    lv_obj_t* scr = lv_scr_act();
    lv_obj_set_style_bg_color(scr, lv_color_hex(BG_COLOR_HEX), 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    auto make_eye = [&](lv_obj_t*& eye_obj, lv_obj_t*& lid_obj) {
        eye_obj = lv_obj_create(scr);
        lv_obj_remove_style_all(eye_obj);
        lv_obj_set_style_bg_color(eye_obj, lv_color_hex(EYE_COLOR_HEX), 0);
        lv_obj_set_style_bg_opa(eye_obj, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(eye_obj, 18, 0);

        lid_obj = lv_obj_create(scr);
        lv_obj_remove_style_all(lid_obj);
        lv_obj_set_style_bg_color(lid_obj, lv_color_hex(BG_COLOR_HEX), 0);
        lv_obj_set_style_bg_opa(lid_obj, LV_OPA_COVER, 0);
    };

    make_eye(left_eye, left_lid);
    make_eye(right_eye, right_lid);
}

void eyes_set_mood(EyeMood mood, uint32_t duration_ms) {
    uint32_t now = millis();
    portENTER_CRITICAL(&mood_mux);
    target_mood = mood;
    mood_expire_ms = (duration_ms > 0) ? (now + duration_ms) : 0;
    portEXIT_CRITICAL(&mood_mux);
}

EyeMood eyes_get_mood() {
    portENTER_CRITICAL(&mood_mux);
    EyeMood m = target_mood;
    portEXIT_CRITICAL(&mood_mux);
    return m;
}

void eyes_set_brightness(uint8_t pct) {
    if (PIN_TFT_BLK < 0) return;
    if (pct > 100) pct = 100;
    uint32_t duty = (static_cast<uint32_t>(pct) * 255U) / 100U;
    ledcWrite(BLK_LEDC_CH, duty);
}

void eyes_update() {
    uint32_t now = millis();

    portENTER_CRITICAL(&mood_mux);
    EyeMood mood = target_mood;
    if (mood_expire_ms > 0 && static_cast<int32_t>(now - mood_expire_ms) >= 0) {
        target_mood = EyeMood::NEUTRAL;
        mood = EyeMood::NEUTRAL;
        mood_expire_ms = 0;
    }
    portEXIT_CRITICAL(&mood_mux);

    // Periodic micro-saccades in calm moods
    if (now >= next_saccade_ms) {
        next_saccade_ms = now + 1500 + (esp_random() % 2500);
        if (mood == EyeMood::NEUTRAL || mood == EyeMood::CURIOUS || mood == EyeMood::LISTENING) {
            saccade_x = static_cast<float>(static_cast<int32_t>(esp_random() % 17) - 8);
            saccade_y = static_cast<float>(static_cast<int32_t>(esp_random() % 11) - 5);
        } else {
            saccade_x = 0.0f;
            saccade_y = 0.0f;
        }
    }

    // Periodic natural blink
    if (!blinking && now >= next_blink_ms) {
        blinking = true;
        blink_start_ms = now;
        next_blink_ms = now + 2600 + (esp_random() % 3200);
    }

    float blink_scale = 1.0f;
    if (blinking) {
        uint32_t dt = now - blink_start_ms;
        if (dt < 75) {
            blink_scale = 1.0f - (static_cast<float>(dt) / 75.0f) * 0.9f;
        } else if (dt < 150) {
            blink_scale = 0.1f + (static_cast<float>(dt - 75) / 75.0f) * 0.9f;
        } else {
            blinking = false;
        }
    }

    EyeGeometry tgt = target_geometry_for(mood, now);
    const float k = 0.22f;
    cur_geo.lw        = lerp_f(cur_geo.lw, tgt.lw, k);
    cur_geo.lh        = lerp_f(cur_geo.lh, tgt.lh, k);
    cur_geo.rw        = lerp_f(cur_geo.rw, tgt.rw, k);
    cur_geo.rh        = lerp_f(cur_geo.rh, tgt.rh, k);
    cur_geo.offset_x  = lerp_f(cur_geo.offset_x, tgt.offset_x + saccade_x, k);
    cur_geo.offset_y  = lerp_f(cur_geo.offset_y, tgt.offset_y + saccade_y, k);
    cur_geo.lid_top_l = lerp_f(cur_geo.lid_top_l, tgt.lid_top_l, k);
    cur_geo.lid_top_r = lerp_f(cur_geo.lid_top_r, tgt.lid_top_r, k);

    const int cx = DISPLAY_WIDTH / 2;
    const int cy = DISPLAY_HEIGHT / 2;
    const int eye_gap = 42;

    int lw = static_cast<int>(cur_geo.lw);
    int lh = max(6, static_cast<int>(cur_geo.lh * blink_scale));
    int rw = static_cast<int>(cur_geo.rw);
    int rh = max(6, static_cast<int>(cur_geo.rh * blink_scale));

    int lx = cx - eye_gap - lw / 2 + static_cast<int>(cur_geo.offset_x);
    int ly = cy - lh / 2 + static_cast<int>(cur_geo.offset_y);
    int rx = cx + eye_gap - rw / 2 + static_cast<int>(cur_geo.offset_x);
    int ry = cy - rh / 2 + static_cast<int>(cur_geo.offset_y);

    lv_obj_set_pos(left_eye, lx, ly);
    lv_obj_set_size(left_eye, lw, lh);
    lv_obj_set_style_radius(left_eye, tgt.radius, 0);

    lv_obj_set_pos(right_eye, rx, ry);
    lv_obj_set_size(right_eye, rw, rh);
    lv_obj_set_style_radius(right_eye, tgt.radius, 0);

    int lid_l = static_cast<int>(cur_geo.lid_top_l);
    int lid_r = static_cast<int>(cur_geo.lid_top_r);
    lv_obj_set_pos(left_lid, lx - 2, ly - 2);
    lv_obj_set_size(left_lid, lw + 4, max(0, lid_l));
    lv_obj_set_pos(right_lid, rx - 2, ry - 2);
    lv_obj_set_size(right_lid, rw + 4, max(0, lid_r));

    lv_timer_handler();
}
