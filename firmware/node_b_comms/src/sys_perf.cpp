#include "sys_perf.h"
#include "grace_power.h"
#include "local_eyes.h"

#include <WiFi.h>
#include <ArduinoJson.h>
#include <esp_freertos_hooks.h>
#include <math.h>

namespace {

volatile uint32_t idle_cnt[2] = {0, 0};
uint32_t prev_idle[2] = {0, 0};
uint32_t peak_idle[2] = {1000, 1000};
uint8_t core_pct[2] = {0, 0};
uint8_t total_cpu_pct = 0;
float cached_temp_c = 0.0f;
uint32_t last_sample_ms = 0;
bool hooks_ready = false;
volatile bool peak_reset_pending = false;

bool IRAM_ATTR idle_hook_c0() {
    idle_cnt[0]++;
    return true;
}

bool IRAM_ATTR idle_hook_c1() {
    idle_cnt[1]++;
    return true;
}

} // namespace

void sys_perf_init() {
    if (!hooks_ready) {
        esp_register_freertos_idle_hook_for_cpu(idle_hook_c0, 0);
        esp_register_freertos_idle_hook_for_cpu(idle_hook_c1, 1);
        hooks_ready = true;
    }
    cached_temp_c = temperatureRead();
    last_sample_ms = millis();
}

void sys_perf_reset_cpu_peak() {
    peak_reset_pending = true;
}

float sys_perf_get_temp_c() {
    return cached_temp_c;
}

void sys_perf_loop() {
    uint32_t now = millis();
    uint32_t dt_ms = now - last_sample_ms;
    if (dt_ms < 1000U) {
        return;
    }
    last_sample_ms = now;

    uint32_t cur0 = idle_cnt[0];
    uint32_t cur1 = idle_cnt[1];
    if (peak_reset_pending) {
        peak_reset_pending = false;
        peak_idle[0] = 1000;
        peak_idle[1] = 1000;
        prev_idle[0] = cur0;
        prev_idle[1] = cur1;
        return;
    }

    uint32_t d0 = cur0 - prev_idle[0];
    uint32_t d1 = cur1 - prev_idle[1];
    prev_idle[0] = cur0;
    prev_idle[1] = cur1;

    uint32_t rate0 = static_cast<uint32_t>((static_cast<uint64_t>(d0) * 1000ULL) / dt_ms);
    uint32_t rate1 = static_cast<uint32_t>((static_cast<uint64_t>(d1) * 1000ULL) / dt_ms);

    if (rate0 > peak_idle[0]) peak_idle[0] = rate0;
    if (rate1 > peak_idle[1]) peak_idle[1] = rate1;

    uint32_t p0 = max(peak_idle[0], 1U);
    uint32_t p1 = max(peak_idle[1], 1U);

    int c0 = 100 - static_cast<int>((rate0 * 100ULL) / p0);
    int c1 = 100 - static_cast<int>((rate1 * 100ULL) / p1);
    core_pct[0] = static_cast<uint8_t>(constrain(c0, 0, 100));
    core_pct[1] = static_cast<uint8_t>(constrain(c1, 0, 100));
    total_cpu_pct = static_cast<uint8_t>((core_pct[0] + core_pct[1]) / 2U);

    cached_temp_c = temperatureRead();
}

String sys_perf_json() {
    uint32_t heap_total = ESP.getHeapSize();
    uint32_t heap_free  = ESP.getFreeHeap();
    uint32_t heap_used  = (heap_total > heap_free) ? (heap_total - heap_free) : 0U;

    uint32_t psram_total = ESP.getPsramSize();
    uint32_t psram_free  = ESP.getFreePsram();
    uint32_t psram_used  = (psram_total > psram_free) ? (psram_total - psram_free) : 0U;

    uint32_t flash_used  = ESP.getSketchSize();
    uint32_t flash_total = flash_used + ESP.getFreeSketchSpace();

    JsonDocument doc;
    doc["t"]             = "perf";
    doc["chip"]          = ESP.getChipModel();
    doc["cpu_mhz"]       = ESP.getCpuFreqMHz();
    doc["cpu_pct"]       = total_cpu_pct;
    doc["core0_pct"]     = core_pct[0];
    doc["core1_pct"]     = core_pct[1];
    doc["temp_c"]        = roundf(cached_temp_c * 10.0f) / 10.0f;
    doc["heap_used"]     = heap_used;
    doc["heap_total"]    = heap_total;
    doc["heap_min_free"] = ESP.getMinFreeHeap();
    doc["psram_used"]    = psram_used;
    doc["psram_total"]   = psram_total;
    doc["flash_used"]    = flash_used;
    doc["flash_total"]   = flash_total;
    doc["wifi_rssi"]     = (WiFi.status() == WL_CONNECTED) ? WiFi.RSSI() : 0;
    doc["tasks"]         = static_cast<uint32_t>(uxTaskGetNumberOfTasks());
    doc["uptime_s"]      = millis() / 1000UL;
    doc["fps"]           = local_eyes_get_fps();
    doc["spi_mhz"]       = local_eyes_get_spi_mhz();
    doc["power_profile"] = grace_power_get_profile();
    doc["effective_profile"] = grace_power_get_effective_profile();
    doc["auto_battery_saver"] = grace_power_get_auto_saver();
    doc["auto_saver_active"]  = grace_power_is_auto_saver_active();
    doc["battery_pct"]   = grace_power_get_battery_pct();
    doc["vbat"]          = roundf(grace_power_get_vbat() * 100.0f) / 100.0f;
    doc["vbat_source"]   = grace_power_get_vbat_source();
    doc["backlight_pct"] = local_eyes_get_backlight_pct();
    doc["wifi_tx_dbm"]   = grace_power_get_wifi_tx_dbm();
    doc["wifi_sleep"]    = grace_power_get_wifi_sleep();
    doc["reading_speed"] = local_eyes_get_reading_speed();
    doc["desk_clock"]    = local_eyes_get_desk_clock();

    String out;
    serializeJson(doc, out);
    return out;
}
