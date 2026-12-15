#include "grace_power.h"
#include "local_eyes.h"
#include "sys_perf.h"
#include "uart_bridge.h"

#include <ArduinoJson.h>
#include <Preferences.h>
#include <WiFi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <math.h>

namespace {

SemaphoreHandle_t pwr_mutex = nullptr;
void ensure_pwr_mutex() {
    if (!pwr_mutex) pwr_mutex = xSemaphoreCreateRecursiveMutex();
}

constexpr const char* PWR_NS = "grace_pwr";
constexpr const char* PWR_KEY_PROF = "prof";
constexpr const char* PWR_KEY_AUTO20 = "auto20";
constexpr const char* PWR_KEY_RSPD = "rspd";
constexpr const char* PWR_KEY_DCLK = "dclk";

String user_profile = "balanced";
bool auto_saver_enabled = true;
bool auto_saver_active = false;
String reading_speed = "normal";
bool desk_clock_enabled = true;
int last_batt_pct = -1;
float last_vbat_seen = 0.0f;
String vbat_source = "usb";
uint32_t last_node_a_vbat_ms = 0;
uint32_t last_local_vbat_ms = 0;

uint32_t applied_cpu_mhz = 0;
int applied_wifi_sleep = -1;
int applied_tx_enum = -1;
float current_tx_dbm = 15.0f;
bool current_wifi_sleep = true;
uint32_t last_eval_ms = 0;
bool initialized = false;

int calc_lipo_pct(float vbat) {
    if (vbat <= 0.5f) return -1;
    float c = (vbat > 5.0f) ? (vbat * 0.5f) : vbat;
    static constexpr float V[] = {3.30f, 3.50f, 3.70f, 3.85f, 4.00f, 4.20f};
    static constexpr int P[] = {0, 10, 35, 60, 82, 100};
    if (c <= V[0]) return 0;
    if (c >= V[5]) return 100;
    for (int i = 1; i < 6; ++i) {
        if (c <= V[i]) {
            float frac = (c - V[i - 1]) / (V[i] - V[i - 1]);
            return static_cast<int>(P[i - 1] + frac * (P[i] - P[i - 1]) + 0.5f);
        }
    }
    return 100;
}

String effective_profile_name() {
    if (auto_saver_enabled && auto_saver_active) {
        return "battery_saver";
    }
    return user_profile;
}

void apply_hardware_state(bool force = false) {
    String eff = effective_profile_name();
    bool sleepy = local_eyes_is_idle_sleepy();

    uint32_t cpu_mhz = 240;
    bool wifi_sleep = true;
    wifi_power_t tx_enum = WIFI_POWER_15dBm;
    float tx_dbm = 15.0f;
    uint32_t frame_ms = 16;
    uint8_t bl_pct = 90;

    if (eff == "performance") {
        cpu_mhz = 240;
        wifi_sleep = false;
        tx_enum = WIFI_POWER_19_5dBm;
        tx_dbm = 19.5f;
        frame_ms = sleepy ? 33U : 16U;
        bl_pct = sleepy ? 45U : 100U;
    } else if (eff == "battery_saver") {
        cpu_mhz = 80;
        wifi_sleep = true;
        tx_enum = WIFI_POWER_11dBm;
        tx_dbm = 11.0f;
        frame_ms = sleepy ? 66U : 33U;
        bl_pct = sleepy ? 15U : 55U;
    } else {
        // balanced
        cpu_mhz = sleepy ? 160U : 240U;
        wifi_sleep = true;
        tx_enum = WIFI_POWER_15dBm;
        tx_dbm = 15.0f;
        frame_ms = sleepy ? 40U : 16U;
        bl_pct = sleepy ? 30U : 90U;
    }

    if (force || applied_cpu_mhz != cpu_mhz) {
        if (ESP.getCpuFreqMHz() != cpu_mhz) {
            setCpuFrequencyMhz(cpu_mhz);
            sys_perf_reset_cpu_peak();
        }
        applied_cpu_mhz = cpu_mhz;
    }

    if (WiFi.getMode() != WIFI_MODE_NULL) {
        int ws = wifi_sleep ? 1 : 0;
        if (force || applied_wifi_sleep != ws) {
            WiFi.setSleep(wifi_sleep);
            applied_wifi_sleep = ws;
        }
        if (force || applied_tx_enum != static_cast<int>(tx_enum)) {
            WiFi.setTxPower(tx_enum);
            applied_tx_enum = static_cast<int>(tx_enum);
        }
    }
    current_wifi_sleep = wifi_sleep;
    current_tx_dbm = tx_dbm;

    local_eyes_set_frame_delay_ms(frame_ms);
    local_eyes_set_backlight_pct(bl_pct);
}

void apply_battery_reading(float vbat, const char* src) {
    last_vbat_seen = vbat;
    last_batt_pct = calc_lipo_pct(vbat);
    vbat_source = src ? String(src) : "usb";

    if (!auto_saver_enabled || last_batt_pct < 0) {
        if (auto_saver_active) {
            auto_saver_active = false;
            apply_hardware_state(false);
        }
        return;
    }

    if (!auto_saver_active && last_batt_pct <= 20) {
        auto_saver_active = true;
        apply_hardware_state(false);
        uart_send_emote("hungry", 5000);
        uart_send_say("Battery at 20% or below! Switching to Battery Saver.", 0);
    } else if (auto_saver_active && last_batt_pct >= 25) {
        auto_saver_active = false;
        apply_hardware_state(false);
    }
}

#ifdef VBAT_ADC_PIN
#ifndef VBAT_DIVIDER_RATIO
#define VBAT_DIVIDER_RATIO 2.0f
#endif

float sample_local_vbat() {
    static bool vbat_probed = false;
    static bool vbat_present = false;
    if (!vbat_probed) {
        pinMode(VBAT_ADC_PIN, INPUT_PULLDOWN);
        delayMicroseconds(250);
        uint32_t mv_pd = analogReadMilliVolts(VBAT_ADC_PIN);
        pinMode(VBAT_ADC_PIN, INPUT);
        vTaskDelay(pdMS_TO_TICKS(15));
        vbat_present = (mv_pd >= 500U);
        vbat_probed = true;
    }
    if (!vbat_present) {
        return 0.0f;
    }

    uint32_t sum_mv = 0;
    for (int i = 0; i < 8; ++i) {
        sum_mv += analogReadMilliVolts(VBAT_ADC_PIN);
    }
    float raw_v = (static_cast<float>(sum_mv) / 8000.0f) * static_cast<float>(VBAT_DIVIDER_RATIO);
    if (raw_v < 2.60f || raw_v > 9.00f) {
        vbat_probed = false;
        vbat_present = false;
        return 0.0f;
    }
    if (last_vbat_seen > 0.5f && vbat_source == "local") {
        return last_vbat_seen * 0.75f + raw_v * 0.25f;
    }
    return raw_v;
}
#endif

}  // namespace

void grace_power_init() {
    ensure_pwr_mutex();
    if (pwr_mutex) xSemaphoreTakeRecursive(pwr_mutex, portMAX_DELAY);
    if (initialized) {
        if (pwr_mutex) xSemaphoreGiveRecursive(pwr_mutex);
        return;
    }
    initialized = true;

#ifdef VBAT_ADC_PIN
    analogReadResolution(12);
    analogSetPinAttenuation(VBAT_ADC_PIN, ADC_11db);
#endif

    Preferences prefs;
    if (prefs.begin(PWR_NS, true)) {
        String p = prefs.getString(PWR_KEY_PROF, "balanced");
        if (p == "performance" || p == "balanced" || p == "battery_saver") {
            user_profile = p;
        }
        auto_saver_enabled = prefs.getBool(PWR_KEY_AUTO20, true);
        String rspd = prefs.getString(PWR_KEY_RSPD, "normal");
        if (rspd == "slow" || rspd == "normal" || rspd == "fast") {
            reading_speed = rspd;
        }
        desk_clock_enabled = prefs.getBool(PWR_KEY_DCLK, true);
        prefs.end();
    }
    local_eyes_set_reading_speed(reading_speed.c_str());
    local_eyes_set_desk_clock(desk_clock_enabled);
    apply_hardware_state(true);
    last_eval_ms = millis();
    if (pwr_mutex) xSemaphoreGiveRecursive(pwr_mutex);
}

void grace_power_loop() {
    if (!initialized) grace_power_init();
    if (pwr_mutex && xSemaphoreTakeRecursive(pwr_mutex, pdMS_TO_TICKS(20)) != pdTRUE) return;
    uint32_t now = millis();
#ifdef VBAT_ADC_PIN
    if ((last_node_a_vbat_ms == 0 || (now - last_node_a_vbat_ms) >= 10000U) &&
        (last_local_vbat_ms == 0 || (now - last_local_vbat_ms) >= 2000U)) {
        last_local_vbat_ms = now;
        float v = sample_local_vbat();
        apply_battery_reading(v, (v > 0.5f) ? "local" : "usb");
    }
#endif
    if (now - last_eval_ms < 500U) {
        if (pwr_mutex) xSemaphoreGiveRecursive(pwr_mutex);
        return;
    }
    last_eval_ms = now;
    apply_hardware_state(false);
    if (pwr_mutex) xSemaphoreGiveRecursive(pwr_mutex);
}

bool grace_power_set_profile(const String& profile) {
    if (!initialized) grace_power_init();
    if (profile != "performance" && profile != "balanced" && profile != "battery_saver") {
        return false;
    }
    if (pwr_mutex) xSemaphoreTakeRecursive(pwr_mutex, portMAX_DELAY);
    user_profile = profile;
    Preferences prefs;
    if (prefs.begin(PWR_NS, false)) {
        prefs.putString(PWR_KEY_PROF, user_profile);
        prefs.end();
    }
    apply_hardware_state(false);
    if (pwr_mutex) xSemaphoreGiveRecursive(pwr_mutex);
    return true;
}

void grace_power_set_auto_saver(bool enabled) {
    if (!initialized) grace_power_init();
    if (pwr_mutex) xSemaphoreTakeRecursive(pwr_mutex, portMAX_DELAY);
    auto_saver_enabled = enabled;
    if (!auto_saver_enabled) {
        auto_saver_active = false;
    } else if (last_batt_pct >= 0 && last_batt_pct <= 20) {
        auto_saver_active = true;
    }
    Preferences prefs;
    if (prefs.begin(PWR_NS, false)) {
        prefs.putBool(PWR_KEY_AUTO20, auto_saver_enabled);
        prefs.end();
    }
    apply_hardware_state(false);
    if (pwr_mutex) xSemaphoreGiveRecursive(pwr_mutex);
}

void grace_power_update_vbat(float vbat) {
    if (!initialized) grace_power_init();
    if (pwr_mutex && xSemaphoreTakeRecursive(pwr_mutex, pdMS_TO_TICKS(50)) != pdTRUE) return;
    if (vbat > 0.5f) {
        last_node_a_vbat_ms = millis();
        apply_battery_reading(vbat, "node_a");
    } else if (vbat_source == "node_a") {
        apply_battery_reading(0.0f, "usb");
    }
    if (pwr_mutex) xSemaphoreGiveRecursive(pwr_mutex);
}

bool grace_power_set_reading_speed(const String& spd) {
    if (!initialized) grace_power_init();
    if (spd != "slow" && spd != "normal" && spd != "fast") {
        return false;
    }
    reading_speed = spd;
    local_eyes_set_reading_speed(reading_speed.c_str());
    Preferences prefs;
    if (prefs.begin(PWR_NS, false)) {
        prefs.putString(PWR_KEY_RSPD, reading_speed);
        prefs.end();
    }
    return true;
}

String grace_power_get_reading_speed() { return reading_speed; }

void grace_power_set_desk_clock(bool enabled) {
    if (!initialized) grace_power_init();
    desk_clock_enabled = enabled;
    local_eyes_set_desk_clock(desk_clock_enabled);
    Preferences prefs;
    if (prefs.begin(PWR_NS, false)) {
        prefs.putBool(PWR_KEY_DCLK, desk_clock_enabled);
        prefs.end();
    }
}

bool grace_power_get_desk_clock() { return desk_clock_enabled; }

String grace_display_json() {
    JsonDocument doc;
    doc["reading_speed"] = reading_speed;
    doc["desk_clock"] = desk_clock_enabled;
    String out;
    serializeJson(doc, out);
    return out;
}

String grace_power_get_profile() {
    ensure_pwr_mutex();
    String out = "balanced";
    if (pwr_mutex && xSemaphoreTakeRecursive(pwr_mutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        out = user_profile;
        xSemaphoreGiveRecursive(pwr_mutex);
    }
    return out;
}
String grace_power_get_effective_profile() {
    ensure_pwr_mutex();
    String out = "balanced";
    if (pwr_mutex && xSemaphoreTakeRecursive(pwr_mutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        out = effective_profile_name();
        xSemaphoreGiveRecursive(pwr_mutex);
    }
    return out;
}
bool grace_power_get_auto_saver() { return auto_saver_enabled; }
bool grace_power_is_auto_saver_active() { return auto_saver_active; }
int grace_power_get_battery_pct() { return last_batt_pct; }
float grace_power_get_vbat() { return last_vbat_seen; }
String grace_power_get_vbat_source() {
    ensure_pwr_mutex();
    String out = "usb";
    if (pwr_mutex && xSemaphoreTakeRecursive(pwr_mutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        out = vbat_source;
        xSemaphoreGiveRecursive(pwr_mutex);
    }
    return out;
}
float grace_power_get_wifi_tx_dbm() { return current_tx_dbm; }
bool grace_power_get_wifi_sleep() { return current_wifi_sleep; }

String grace_power_json() {
    ensure_pwr_mutex();
    JsonDocument doc;
    if (pwr_mutex && xSemaphoreTakeRecursive(pwr_mutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        doc["profile"] = user_profile;
        doc["effective_profile"] = effective_profile_name();
        doc["auto_battery_saver"] = auto_saver_enabled;
        doc["auto_saver_active"] = auto_saver_active;
        doc["battery_pct"] = last_batt_pct;
        doc["vbat"] = roundf(last_vbat_seen * 100.0f) / 100.0f;
        doc["vbat_source"] = vbat_source;
        doc["cpu_mhz"] = ESP.getCpuFreqMHz();
        doc["backlight_pct"] = local_eyes_get_backlight_pct();
        doc["wifi_tx_dbm"] = current_tx_dbm;
        doc["wifi_sleep"] = current_wifi_sleep;
        xSemaphoreGiveRecursive(pwr_mutex);
    }
    String out;
    serializeJson(doc, out);
    return out;
}
