#include "grace_memory.h"

#include <ArduinoJson.h>
#include <Preferences.h>
#include <vector>

namespace {

constexpr const char* MEM_NAMESPACE = "grace_mem";
constexpr const char* MEM_KEY_ITEMS = "items";
constexpr size_t MAX_MEMORIES = 16;
constexpr size_t MAX_KEY_LEN = 32;
constexpr size_t MAX_VAL_LEN = 120;

struct MemoryEntry {
    String key;
    String value;
};

std::vector<MemoryEntry> memories;
bool initialized = false;

String sanitize_key(const String& raw) {
    String out;
    out.reserve(MAX_KEY_LEN);
    for (size_t i = 0; i < raw.length() && out.length() < MAX_KEY_LEN; ++i) {
        char c = raw[i];
        if (c >= 'A' && c <= 'Z') {
            out += static_cast<char>(c - 'A' + 'a');
        } else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-') {
            out += c;
        } else if (c == ' ') {
            if (out.length() > 0 && out[out.length() - 1] != '_') {
                out += '_';
            }
        }
    }
    while (out.length() > 0 && out[out.length() - 1] == '_') {
        out.remove(out.length() - 1);
    }
    return out;
}

String sanitize_value(const String& raw) {
    String out = raw;
    out.trim();
    out.replace("\r", " ");
    out.replace("\n", " ");
    if (out.length() > MAX_VAL_LEN) {
        out = out.substring(0, MAX_VAL_LEN);
        out.trim();
    }
    return out;
}

void save_to_nvs() {
    JsonDocument doc;
    JsonArray arr = doc.to<JsonArray>();
    for (const auto& entry : memories) {
        JsonObject obj = arr.add<JsonObject>();
        obj["k"] = entry.key;
        obj["v"] = entry.value;
    }
    String json;
    serializeJson(doc, json);

    Preferences prefs;
    if (prefs.begin(MEM_NAMESPACE, false)) {
        prefs.putString(MEM_KEY_ITEMS, json);
        prefs.end();
    }
}

}  // namespace

void grace_memory_init() {
    if (initialized) return;
    initialized = true;
    memories.clear();

    Preferences prefs;
    if (!prefs.begin(MEM_NAMESPACE, true)) return;
    String json = prefs.getString(MEM_KEY_ITEMS, "[]");
    prefs.end();

    JsonDocument doc;
    if (deserializeJson(doc, json) != DeserializationError::Ok || !doc.is<JsonArray>()) {
        return;
    }
    for (JsonObject obj : doc.as<JsonArray>()) {
        if (memories.size() >= MAX_MEMORIES) break;
        String k = sanitize_key(obj["k"] | "");
        String v = sanitize_value(obj["v"] | "");
        if (k.length() > 0 && v.length() > 0) {
            memories.push_back({k, v});
        }
    }
}

bool grace_memory_set(const String& key, const String& value) {
    grace_memory_init();
    String k = sanitize_key(key);
    String v = sanitize_value(value);
    if (k.length() == 0 || v.length() == 0) return false;

    for (size_t i = 0; i < memories.size(); ++i) {
        if (memories[i].key == k) {
            memories.erase(memories.begin() + static_cast<ptrdiff_t>(i));
            break;
        }
    }
    if (memories.size() >= MAX_MEMORIES) {
        memories.erase(memories.begin());
    }
    memories.push_back({k, v});
    save_to_nvs();
    return true;
}

bool grace_memory_delete(const String& key) {
    grace_memory_init();
    String k = sanitize_key(key);
    if (k.length() == 0) return false;
    for (size_t i = 0; i < memories.size(); ++i) {
        if (memories[i].key == k) {
            memories.erase(memories.begin() + static_cast<ptrdiff_t>(i));
            save_to_nvs();
            return true;
        }
    }
    return false;
}

void grace_memory_clear() {
    grace_memory_init();
    memories.clear();
    save_to_nvs();
}

String grace_memory_list_json() {
    grace_memory_init();
    JsonDocument doc;
    JsonArray arr = doc["memories"].to<JsonArray>();
    for (const auto& entry : memories) {
        JsonObject obj = arr.add<JsonObject>();
        obj["key"] = entry.key;
        obj["value"] = entry.value;
    }
    String out;
    serializeJson(doc, out);
    return out;
}

String grace_memory_prompt_block() {
    grace_memory_init();
    if (memories.empty()) return "";
    String out = "Saved user memories:\n";
    for (const auto& entry : memories) {
        out += "- ";
        out += entry.key;
        out += ": ";
        out += entry.value;
        out += "\n";
    }
    return out;
}
