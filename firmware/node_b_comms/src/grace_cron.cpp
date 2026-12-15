#include "grace_cron.h"
#include "uart_bridge.h"

#include <ArduinoJson.h>
#include <Preferences.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <time.h>
#include <vector>

namespace {

constexpr const char* CRON_NAMESPACE = "grace_cron";
constexpr const char* CRON_KEY_TZ = "tz";
constexpr const char* CRON_KEY_JOBS = "jobs";
constexpr const char* DEFAULT_TZ = "EST5EDT,M3.2.0,M11.1.0";
constexpr size_t MAX_JOBS = 8;
constexpr size_t MAX_MSG_LEN = 120;

struct CronJob {
    uint32_t id = 0;
    bool is_daily = false;
    int hour = 0;
    int minute = 0;
    int last_fired_yday = -1;
    uint32_t fire_at_ms = 0;
    String message;
    String mood;
};

std::vector<CronJob> jobs;
String current_tz = DEFAULT_TZ;
uint32_t next_id = 1;
uint32_t last_tick_ms = 0;
bool initialized = false;
SemaphoreHandle_t cron_mutex = nullptr;

struct ScopedCronLock {
    ScopedCronLock() {
        if (!cron_mutex) cron_mutex = xSemaphoreCreateRecursiveMutex();
        if (cron_mutex) xSemaphoreTakeRecursive(cron_mutex, portMAX_DELAY);
    }
    ~ScopedCronLock() {
        if (cron_mutex) xSemaphoreGiveRecursive(cron_mutex);
    }
};

String sanitize_msg(const String& raw) {
    String out = raw;
    out.trim();
    out.replace("\r", " ");
    out.replace("\n", " ");
    if (out.length() > MAX_MSG_LEN) {
        size_t cut = MAX_MSG_LEN;
        while (cut > 0 && (static_cast<uint8_t>(out[cut]) & 0xC0U) == 0x80U) {
            cut--;
        }
        out = out.substring(0, cut);
        out.trim();
    }
    return out;
}

String sanitize_mood(const String& raw) {
    String out = raw;
    out.trim();
    out.toLowerCase();
    if (out.length() == 0) return "happy";
    return out;
}

void save_daily_jobs_to_nvs() {
    JsonDocument doc;
    JsonArray arr = doc.to<JsonArray>();
    for (const auto& j : jobs) {
        if (!j.is_daily) continue;
        JsonObject obj = arr.add<JsonObject>();
        obj["h"] = j.hour;
        obj["m"] = j.minute;
        obj["msg"] = j.message;
        obj["mood"] = j.mood;
    }
    String json;
    serializeJson(doc, json);

    Preferences prefs;
    if (prefs.begin(CRON_NAMESPACE, false)) {
        prefs.putString(CRON_KEY_JOBS, json);
        prefs.end();
    }
}

void apply_ntp_tz() {
    configTzTime(current_tz.c_str(), "pool.ntp.org", "time.nist.gov", "time.google.com");
}

}  // namespace

void grace_cron_init() {
    ScopedCronLock lock;
    if (initialized) return;
    initialized = true;
    jobs.clear();

    Preferences prefs;
    if (prefs.begin(CRON_NAMESPACE, true)) {
        current_tz = prefs.getString(CRON_KEY_TZ, DEFAULT_TZ);
        if (current_tz.length() == 0) current_tz = DEFAULT_TZ;
        String json = prefs.getString(CRON_KEY_JOBS, "[]");
        prefs.end();

        JsonDocument doc;
        if (deserializeJson(doc, json) == DeserializationError::Ok && doc.is<JsonArray>()) {
            for (JsonObject obj : doc.as<JsonArray>()) {
                if (jobs.size() >= MAX_JOBS) break;
                int h = obj["h"] | -1;
                int m = obj["m"] | -1;
                String msg = sanitize_msg(obj["msg"] | "");
                String mood = sanitize_mood(obj["mood"] | "happy");
                if (h >= 0 && h <= 23 && m >= 0 && m <= 59 && msg.length() > 0) {
                    CronJob j;
                    j.id = next_id++;
                    j.is_daily = true;
                    j.hour = h;
                    j.minute = m;
                    j.message = msg;
                    j.mood = mood;
                    jobs.push_back(j);
                }
            }
        }
    }

    apply_ntp_tz();
}

bool grace_cron_set_tz(const String& tz) {
    ScopedCronLock lock;
    grace_cron_init();
    String clean = tz;
    clean.trim();
    if (clean.length() == 0 || clean.length() > 64) return false;
    current_tz = clean;
    Preferences prefs;
    if (prefs.begin(CRON_NAMESPACE, false)) {
        prefs.putString(CRON_KEY_TZ, current_tz);
        prefs.end();
    }
    apply_ntp_tz();
    return true;
}

String grace_cron_get_tz() {
    ScopedCronLock lock;
    grace_cron_init();
    return current_tz;
}

bool grace_cron_is_synced() {
    return time(nullptr) > 1700000000;
}

String grace_cron_time_string() {
    ScopedCronLock lock;
    if (!grace_cron_is_synced()) return "unsynced";
    struct tm tm_info;
    if (!getLocalTime(&tm_info, 0)) return "unsynced";
    char buf[48];
    strftime(buf, sizeof(buf), "%a %Y-%m-%d %H:%M:%S %Z", &tm_info);
    return String(buf);
}

String grace_cron_short_time() {
    ScopedCronLock lock;
    if (!grace_cron_is_synced()) return "";
    struct tm tm_info;
    if (!getLocalTime(&tm_info, 0)) return "";
    int h = tm_info.tm_hour;
    const char* ampm = (h >= 12) ? "PM" : "AM";
    int h12 = h % 12;
    if (h12 == 0) h12 = 12;
    char buf[16];
    snprintf(buf, sizeof(buf), "%d:%02d %s", h12, tm_info.tm_min, ampm);
    return String(buf);
}

uint32_t grace_cron_add_timer(uint32_t delay_seconds, const String& message, const String& mood) {
    ScopedCronLock lock;
    grace_cron_init();
    if (delay_seconds == 0 || delay_seconds > 86400UL) return 0;
    if (jobs.size() >= MAX_JOBS) return 0;
    String msg = sanitize_msg(message);
    if (msg.length() == 0) return 0;

    CronJob j;
    j.id = next_id++;
    j.is_daily = false;
    j.fire_at_ms = millis() + (delay_seconds * 1000UL);
    j.message = msg;
    j.mood = sanitize_mood(mood);
    jobs.push_back(j);
    return j.id;
}

uint32_t grace_cron_add_daily(int hour, int minute, const String& message, const String& mood) {
    ScopedCronLock lock;
    grace_cron_init();
    if (hour < 0 || hour > 23 || minute < 0 || minute > 59) return 0;
    if (jobs.size() >= MAX_JOBS) return 0;
    String msg = sanitize_msg(message);
    if (msg.length() == 0) return 0;

    CronJob j;
    j.id = next_id++;
    j.is_daily = true;
    j.hour = hour;
    j.minute = minute;
    j.message = msg;
    j.mood = sanitize_mood(mood);
    jobs.push_back(j);
    save_daily_jobs_to_nvs();
    return j.id;
}

bool grace_cron_delete(uint32_t id) {
    ScopedCronLock lock;
    grace_cron_init();
    for (size_t i = 0; i < jobs.size(); ++i) {
        if (jobs[i].id == id) {
            bool was_daily = jobs[i].is_daily;
            jobs.erase(jobs.begin() + static_cast<ptrdiff_t>(i));
            if (was_daily) save_daily_jobs_to_nvs();
            return true;
        }
    }
    return false;
}

void grace_cron_clear_daily() {
    ScopedCronLock lock;
    grace_cron_init();
    for (size_t i = 0; i < jobs.size();) {
        if (jobs[i].is_daily) {
            jobs.erase(jobs.begin() + static_cast<ptrdiff_t>(i));
        } else {
            ++i;
        }
    }
    save_daily_jobs_to_nvs();
}

void grace_cron_loop() {
    struct FiredJob {
        uint32_t id;
        bool is_daily;
        String mood;
        String message;
    };
    std::vector<FiredJob> fired;
    {
        ScopedCronLock lock;
        grace_cron_init();
        uint32_t now = millis();
        if (now - last_tick_ms < 1000) return;
        last_tick_ms = now;

        bool synced = grace_cron_is_synced();
        struct tm tm_info;
        if (synced && !getLocalTime(&tm_info, 0)) {
            synced = false;
        }

        for (size_t i = 0; i < jobs.size();) {
            CronJob& j = jobs[i];
            if (!j.is_daily) {
                if (static_cast<int32_t>(now - j.fire_at_ms) >= 0) {
                    fired.push_back({j.id, false, j.mood, j.message});
                    jobs.erase(jobs.begin() + static_cast<ptrdiff_t>(i));
                    continue;
                }
            } else if (synced) {
                int now_min = tm_info.tm_hour * 60 + tm_info.tm_min;
                int job_min = j.hour * 60 + j.minute;
                if (now_min >= job_min && (now_min - job_min) <= 2 &&
                    j.last_fired_yday != tm_info.tm_yday) {
                    j.last_fired_yday = tm_info.tm_yday;
                    fired.push_back({j.id, true, j.mood, j.message});
                }
            }
            ++i;
        }
    }

    for (const auto& f : fired) {
        Serial.printf("[cron] %s #%u fired: %s\n",
                      f.is_daily ? "daily" : "timer",
                      f.id,
                      f.message.c_str());
        uart_send_emote(f.mood.c_str(), 4000);
        uart_send_say(f.message.c_str(), 0);
    }
}

String grace_cron_list_json() {
    ScopedCronLock lock;
    grace_cron_init();
    JsonDocument doc;
    bool synced = grace_cron_is_synced();
    doc["synced"] = synced;
    doc["time"] = grace_cron_time_string();
    doc["tz"] = current_tz;

    uint32_t now = millis();
    JsonArray arr = doc["jobs"].to<JsonArray>();
    for (const auto& j : jobs) {
        JsonObject obj = arr.add<JsonObject>();
        obj["id"] = j.id;
        obj["kind"] = j.is_daily ? "daily" : "timer";
        obj["message"] = j.message;
        obj["mood"] = j.mood;
        if (j.is_daily) {
            obj["hour"] = j.hour;
            obj["minute"] = j.minute;
        } else {
            int32_t rem_ms = static_cast<int32_t>(j.fire_at_ms - now);
            obj["remaining_s"] = rem_ms > 0 ? static_cast<uint32_t>((rem_ms + 999) / 1000) : 0;
        }
    }
    String out;
    serializeJson(doc, out);
    return out;
}
