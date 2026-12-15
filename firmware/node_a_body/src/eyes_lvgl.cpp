#include "eyes_lvgl.h"
#include "pins.h"
#include "config.h"

#include <TFT_eSPI.h>
#include <lvgl.h>
#include <math.h>

namespace {

constexpr uint8_t BLK_LEDC_CH   = 4;
constexpr uint32_t BLK_LEDC_HZ  = 5000;
constexpr uint8_t BLK_LEDC_BITS = 8;

constexpr uint32_t BG_COLOR_HEX = 0x000000;

TFT_eSPI tft = TFT_eSPI();
lv_disp_draw_buf_t draw_buf;
lv_color_t buf1[DISPLAY_WIDTH * 20];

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

struct ObjGeomCache {
    int16_t x = 0, y = 0, w = -1, h = -1, rad = -1, angle = 32767;
};
ObjGeomCache gc_eye_l, gc_eye_r, gc_lid_l, gc_lid_r, gc_cheek_l, gc_cheek_r;
ObjGeomCache gc_heart_l[3], gc_heart_r[3], gc_chev[4];

portMUX_TYPE mood_mux = portMUX_INITIALIZER_UNLOCKED;
volatile EyeMood target_mood = EyeMood::NEUTRAL;
volatile uint32_t mood_expire_ms = 0;
volatile uint32_t target_color_hex = DEFAULT_EYE_COLOR_HEX;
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
uint32_t applied_color_hex = DEFAULT_EYE_COLOR_HEX;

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
    float brow_angle_l, brow_angle_r; // tenths of a degree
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
    EyeGeometry g = {64, 80, 64, 80, 0, 0, 0, 0, 0, 0, 0, 18};
    switch (mood) {
        case EyeMood::HAPPY:
            g.lh = 52; g.rh = 52;
            g.lw = 70; g.rw = 70;
            g.offset_y = -6;
            g.cheek_lift = 24;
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
            g.lw = 66; g.lh = 64;
            g.rw = 66; g.rh = 64;
            g.lid_top_l = 28; g.lid_top_r = 28;
            g.brow_angle_l = 220;
            g.brow_angle_r = -220;
            g.radius = 10;
            break;
        case EyeMood::SAD:
            g.lh = 58; g.rh = 58;
            g.lid_top_l = 24; g.lid_top_r = 24;
            g.brow_angle_l = -180; g.brow_angle_r = 180;
            g.offset_y = 10; g.radius = 20;
            break;
        case EyeMood::FRUSTRATED:
            g.lw = 68; g.rw = 68; g.lh = 38; g.rh = 38;
            g.lid_top_l = 18; g.lid_top_r = 18;
            g.brow_angle_l = 140; g.brow_angle_r = -140;
            g.offset_x = 2.5f * sinf(now_ms * 0.055f);
            g.radius = 8;
            break;
        case EyeMood::HUNGRY:
            g.lw = 68; g.rw = 68; g.lh = 76; g.rh = 76;
            g.lid_top_l = 16; g.lid_top_r = 16;
            g.brow_angle_l = -130; g.brow_angle_r = 130;
            g.offset_y = 6.0f + 3.0f * sinf(now_ms * 0.005f);
            g.radius = 22;
            break;
        case EyeMood::LOVE: {
            float beat = 1.0f + 0.08f * powf(0.5f + 0.5f * sinf(now_ms * 0.009f), 4.0f);
            g.lw = 72 * beat; g.rw = 72 * beat; g.lh = 56 * beat; g.rh = 56 * beat;
            g.cheek_lift = 30; g.offset_y = -6; g.radius = 28;
            break;
        }
        case EyeMood::EXCITED:
            g.lw = 74; g.rw = 74; g.lh = 90; g.rh = 90;
            g.offset_y = -6.0f + 5.0f * sinf(now_ms * 0.015f);
            g.radius = 24;
            break;
        case EyeMood::CONFUSED:
            g.lw = 54; g.lh = 46; g.lid_top_l = 16; g.brow_angle_l = -100;
            g.rw = 74; g.rh = 90;
            g.offset_x = -4; g.offset_y = -2; g.radius = 16;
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

} // namespace

void eyes_init() {
    tft.begin();
    tft.setRotation(DISPLAY_ROTATION);
    tft.fillScreen(TFT_BLACK);

    // Configure LEDC backlight after tft.begin() so TFT_eSPI doesn't clobber PIN_TFT_BLK
    if (PIN_TFT_BLK >= 0) {
        ledcSetup(BLK_LEDC_CH, BLK_LEDC_HZ, BLK_LEDC_BITS);
        ledcAttachPin(PIN_TFT_BLK, BLK_LEDC_CH);
        eyes_set_brightness(85);
    }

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

    auto make_eye = [&](lv_obj_t*& eye_obj, lv_obj_t*& lid_obj, lv_obj_t*& cheek_obj) {
        eye_obj = lv_obj_create(scr);
        lv_obj_remove_style_all(eye_obj);
        lv_obj_set_style_bg_color(eye_obj, lv_color_hex(DEFAULT_EYE_COLOR_HEX), 0);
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
        chev_bars[i] = make_prim(DEFAULT_EYE_COLOR_HEX);
    }

    caption_label = lv_label_create(scr);
    lv_obj_set_style_text_color(caption_label, lv_color_hex(0xF1F5F9), 0);
    lv_obj_set_style_text_align(caption_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_bg_opa(caption_label, LV_OPA_TRANSP, 0);
    lv_obj_set_style_text_font(caption_label, LV_FONT_DEFAULT, 0);
    lv_obj_set_pos(caption_label, 30, 156);
    lv_obj_set_size(caption_label, 180, 56);
    lv_label_set_text(caption_label, "");
    lv_obj_add_flag(caption_label, LV_OBJ_FLAG_HIDDEN);

    caption_page_label = lv_label_create(scr);
    lv_obj_set_style_text_color(caption_page_label, lv_color_hex(0x64748B), 0);
    lv_obj_set_style_text_align(caption_page_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_bg_opa(caption_page_label, LV_OPA_TRANSP, 0);
    lv_obj_set_style_text_font(caption_page_label, LV_FONT_DEFAULT, 0);
    lv_obj_set_pos(caption_page_label, 96, 212);
    lv_obj_set_size(caption_page_label, 48, 16);
    lv_label_set_text(caption_page_label, "");
    lv_obj_add_flag(caption_page_label, LV_OBJ_FLAG_HIDDEN);

    last_interaction_ms = millis();
}

void eyes_set_mood(EyeMood mood, uint32_t duration_ms) {
    uint32_t now = millis();
    portENTER_CRITICAL(&mood_mux);
    target_mood = mood;
    mood_expire_ms = (duration_ms > 0) ? (now + duration_ms) : 0;
    if (duration_ms > 0 && mood_expire_ms == 0) mood_expire_ms = 1;
    last_interaction_ms = now;
    portEXIT_CRITICAL(&mood_mux);
}

EyeMood eyes_get_mood() {
    portENTER_CRITICAL(&mood_mux);
    EyeMood m = target_mood;
    portEXIT_CRITICAL(&mood_mux);
    return m;
}

void eyes_set_color(uint32_t rgb_hex) {
    uint32_t now = millis();
    portENTER_CRITICAL(&mood_mux);
    target_color_hex = rgb_hex;
    last_interaction_ms = now;
    portEXIT_CRITICAL(&mood_mux);
}

void eyes_set_brightness(uint8_t pct) {
    if (PIN_TFT_BLK < 0) return;
    if (pct > 100) pct = 100;
    uint32_t duty = (static_cast<uint32_t>(pct) * 255U) / 100U;
    ledcWrite(BLK_LEDC_CH, duty);
}

void eyes_show_text(const char* text, uint32_t duration_ms) {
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

    const size_t max_chars = 54U;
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
        if (d < 3000U) d = 3000U;
        if (d > 7500U) d = 7500U;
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
    if (target_mood == EyeMood::NEUTRAL) {
        target_mood = EyeMood::SPEAKING;
        mood_expire_ms = now + min(total_dur, static_cast<uint32_t>(5000U));
        if (mood_expire_ms == 0) mood_expire_ms = 1;
    }
    portEXIT_CRITICAL(&mood_mux);
    xSemaphoreGive(text_buf_mutex);
}

void eyes_update() {
    uint32_t now = 0;

    char cap_buf[CAP_PAGE_BUF];
    bool cap_dirty = false;
    bool caption_active = false;
    uint8_t cap_idx_snap = 0;
    uint8_t cap_cnt_snap = 0;

    portENTER_CRITICAL(&mood_mux);
    now = millis();
    EyeMood mood = target_mood;
    uint32_t desired_color = target_color_hex;
    uint32_t interacted_at = last_interaction_ms;
    bool has_expire = (mood_expire_ms > 0);
    if (mood_expire_ms > 0 && static_cast<int32_t>(now - mood_expire_ms) >= 0) {
        target_mood = EyeMood::NEUTRAL;
        mood = EyeMood::NEUTRAL;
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

    if (desired_color != applied_color_hex) {
        applied_color_hex = desired_color;
        lv_color_t c = lv_color_hex(desired_color);
        lv_obj_set_style_bg_color(left_eye, c, 0);
        lv_obj_set_style_bg_color(right_eye, c, 0);
        for (int i = 0; i < 4; ++i) {
            if (chev_bars[i]) lv_obj_set_style_bg_color(chev_bars[i], c, 0);
        }
    }

    EyeMood display_mood = mood;
    bool is_dozing = false;
    bool is_bored = false;

    if (mood == EyeMood::NEUTRAL && !has_expire) {
        uint32_t idle_ms = now - interacted_at;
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
            if (idle_phase != IdlePhase::DOZING && idle_phase != IdlePhase::CURIOUS_GLANCE) {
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
            display_mood = EyeMood::CURIOUS;
        } else if (idle_phase == IdlePhase::BORED) {
            is_bored = true;
        } else if (idle_phase == IdlePhase::SLEEPY) {
            display_mood = EyeMood::SLEEPY;
        } else if (idle_phase == IdlePhase::DOZING) {
            display_mood = EyeMood::SLEEPY;
            is_dozing = true;
        }
    } else {
        idle_phase = IdlePhase::AWAKE;
    }

    // Periodic expressive glances in calm moods
    if (static_cast<int32_t>(now - next_saccade_ms) >= 0) {
        if (display_mood == EyeMood::NEUTRAL && !is_bored) {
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
        } else if (display_mood == EyeMood::LISTENING || (display_mood == EyeMood::CURIOUS && idle_phase != IdlePhase::CURIOUS_GLANCE)) {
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

    // Periodic natural blink (with occasional double-blink)
    if (!blinking && static_cast<int32_t>(now - next_blink_ms) >= 0) {
        blinking = true;
        blink_start_ms = now;
        if (double_blink_pending) {
            double_blink_pending = false;
            next_blink_ms = now + 2600U + (esp_random() % 3200U);
        } else if (display_mood == EyeMood::SLEEPY || is_bored) {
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
        if (dt < 75) {
            blink_scale = 1.0f - (static_cast<float>(dt) / 75.0f) * 0.9f;
        } else if (dt < 150) {
            blink_scale = 0.1f + (static_cast<float>(dt - 75) / 75.0f) * 0.9f;
        } else {
            blinking = false;
        }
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
    } else if (display_mood == EyeMood::SLEEPY) {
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

    const int cx = DISPLAY_WIDTH / 2;
    const int cy = DISPLAY_HEIGHT / 2;
    const int eye_gap = 42;
    float cap_scale = 1.0f - 0.15f * caption_lift;

    bool show_hearts = (display_mood == EyeMood::LOVE);
    bool show_chevs  = (display_mood == EyeMood::FRUSTRATED);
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
        int s = max(12, static_cast<int>(38.0f * cap_scale * beat) & ~1);
        int hy = cy + static_cast<int>(-4.0f - 24.0f * caption_lift) + static_cast<int>(s * 0.10f);
        place_heart(heart_l, gc_heart_l, cx - eye_gap, hy, s);
        place_heart(heart_r, gc_heart_r, cx + eye_gap, hy, s);
    } else if (show_chevs) {
        float jx = 2.5f * sinf(now * 0.055f);
        float jy = 1.4f * cosf(now * 0.043f);
        float squeeze = 1.0f - 0.06f * (0.5f + 0.5f * sinf(now * 0.018f));
        int bar_w = max(18, static_cast<int>(56.0f * cap_scale * squeeze));
        int bar_t = max(6, static_cast<int>(13.0f * cap_scale));
        int half_len = (bar_w - bar_t) / 2;
        int dy_bar = max(4, static_cast<int>(roundf(half_len * 0.5f)));
        int by = cy + static_cast<int>(jy - 24.0f * caption_lift);
        int lcx = cx - eye_gap + static_cast<int>(jx);
        int rcx = cx + eye_gap + static_cast<int>(jx);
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

        int lw = max(6, static_cast<int>(cur_geo.lw * l_persp));
        int lh = max(6, static_cast<int>(cur_geo.lh * l_persp * cap_scale * blink_scale));
        int rw = max(6, static_cast<int>(cur_geo.rw * r_persp));
        int rh = max(6, static_cast<int>(cur_geo.rh * r_persp * cap_scale * blink_scale));

        int lx = cx - eye_gap - lw / 2 + static_cast<int>(cur_geo.offset_x);
        int ly = cy - lh / 2 + static_cast<int>(cur_geo.offset_y - 24.0f * caption_lift);
        int rx = cx + eye_gap - rw / 2 + static_cast<int>(cur_geo.offset_x);
        int ry = cy - rh / 2 + static_cast<int>(cur_geo.offset_y - 24.0f * caption_lift);

        int rad = max(4, static_cast<int>(cur_geo.radius));
        set_obj_geom(left_eye, gc_eye_l, lx, ly, lw, lh, rad);
        set_obj_geom(right_eye, gc_eye_r, rx, ry, rw, rh, rad);

        // Upper eyelids (wider + pivoted for angled angry V-brows)
        int lid_l_w = lw + 26;
        int lid_l_h = max(0, static_cast<int>(cur_geo.lid_top_l));
        set_obj_geom(left_lid, gc_lid_l, lx - 13, ly - 10, lid_l_w, lid_l_h, -1, static_cast<int>(cur_geo.brow_angle_l));

        int lid_r_w = rw + 26;
        int lid_r_h = max(0, static_cast<int>(cur_geo.lid_top_r));
        set_obj_geom(right_lid, gc_lid_r, rx - 13, ry - 10, lid_r_w, lid_r_h, -1, static_cast<int>(cur_geo.brow_angle_r));

        // Curved lower cheek crescents for HAPPY mood
        int cheek_d_l = lw + 16;
        int cheek_d_r = rw + 16;
        int lift = static_cast<int>(cur_geo.cheek_lift);
        set_obj_geom(left_cheek, gc_cheek_l, lx - 8, ly + lh + 2 - lift, cheek_d_l, cheek_d_l, -1);
        set_obj_geom(right_cheek, gc_cheek_r, rx - 8, ry + rh + 2 - lift, cheek_d_r, cheek_d_r, -1);
    }

    lv_timer_handler();
}
