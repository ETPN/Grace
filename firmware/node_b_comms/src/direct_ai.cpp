#include "direct_ai.h"
#include "grace_cron.h"
#include "grace_memory.h"
#include "grace_tls.h"
#include "grace_voice.h"
#include "setup_portal.h"
#include "sys_perf.h"
#include "uart_bridge.h"
#include "ws_client.h"

#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <mbedtls/base64.h>

namespace {

constexpr int MAX_TOOL_TURNS = 4;
constexpr uint32_t DIRECT_HB_INTERVAL_MS = 2000;
uint32_t last_direct_hb_ms = 0;
bool turn_mood_set = false;
SemaphoreHandle_t direct_ai_mutex = nullptr;

struct ScopedDirectAiLock {
    ScopedDirectAiLock() {
        if (!direct_ai_mutex) direct_ai_mutex = xSemaphoreCreateMutex();
        if (direct_ai_mutex) xSemaphoreTake(direct_ai_mutex, portMAX_DELAY);
    }
    ~ScopedDirectAiLock() {
        if (direct_ai_mutex) xSemaphoreGive(direct_ai_mutex);
    }
};

struct ToolDef {
    const char* name;
    const char* description;
};

constexpr ToolDef TOOL_DEFS[] = {
    {"set_expression", "Change Grace's facial expression, eye color, and mood LED bar."},
    {"save_memory", "Save a persistent fact or preference about the user in NVS memory."},
    {"forget_memory", "Delete a saved fact from NVS memory by key."},
    {"set_timer", "Set a one-shot countdown timer in seconds that triggers a reminder on Grace."},
    {"schedule_daily", "Schedule a recurring daily reminder at a 24-hour time (hour and minute)."},
    {"delete_schedule", "Delete an active timer or daily schedule by its numeric ID."},
    {"get_device_status", "Read Grace's live chip temperature, RAM, CPU, uptime, local time, schedules, and memories."}
};

void populate_tool_schema(const char* name, JsonObject schema) {
    schema["type"] = "object";
    JsonObject props = schema["properties"].to<JsonObject>();

    if (strcmp(name, "set_expression") == 0) {
        JsonObject p1 = props["mood"].to<JsonObject>();
        p1["type"] = "string";
        p1["description"] = "One of: neutral, happy, excited, curious, confused, listening, speaking, sleepy, startled, angry, love, sad, frustrated, hungry";
        JsonObject p2 = props["color"].to<JsonObject>();
        p2["type"] = "string";
        p2["description"] = "Optional hex color like #00E5FF";
        JsonObject p3 = props["duration_ms"].to<JsonObject>();
        p3["type"] = "integer";
        p3["description"] = "Duration in milliseconds (default 4000)";
        JsonArray req = schema["required"].to<JsonArray>();
        req.add("mood");
    } else if (strcmp(name, "save_memory") == 0) {
        JsonObject p1 = props["key"].to<JsonObject>();
        p1["type"] = "string";
        p1["description"] = "Short snake_case key (max 32 chars), e.g. favorite_cookie";
        JsonObject p2 = props["value"].to<JsonObject>();
        p2["type"] = "string";
        p2["description"] = "Concise value to remember (max 120 chars)";
        JsonArray req = schema["required"].to<JsonArray>();
        req.add("key");
        req.add("value");
    } else if (strcmp(name, "forget_memory") == 0) {
        JsonObject p1 = props["key"].to<JsonObject>();
        p1["type"] = "string";
        p1["description"] = "Key of the memory to delete";
        JsonArray req = schema["required"].to<JsonArray>();
        req.add("key");
    } else if (strcmp(name, "set_timer") == 0) {
        JsonObject p1 = props["delay_seconds"].to<JsonObject>();
        p1["type"] = "integer";
        p1["description"] = "Delay in seconds (1 to 86400)";
        JsonObject p2 = props["message"].to<JsonObject>();
        p2["type"] = "string";
        p2["description"] = "Reminder message to display when timer fires";
        JsonObject p3 = props["mood"].to<JsonObject>();
        p3["type"] = "string";
        p3["description"] = "Optional mood when firing (default happy)";
        JsonArray req = schema["required"].to<JsonArray>();
        req.add("delay_seconds");
        req.add("message");
    } else if (strcmp(name, "schedule_daily") == 0) {
        JsonObject p1 = props["hour"].to<JsonObject>();
        p1["type"] = "integer";
        p1["description"] = "24-hour clock hour (0-23)";
        JsonObject p2 = props["minute"].to<JsonObject>();
        p2["type"] = "integer";
        p2["description"] = "Minute (0-59)";
        JsonObject p3 = props["message"].to<JsonObject>();
        p3["type"] = "string";
        p3["description"] = "Reminder message to display";
        JsonObject p4 = props["mood"].to<JsonObject>();
        p4["type"] = "string";
        p4["description"] = "Optional mood when firing (default happy)";
        JsonArray req = schema["required"].to<JsonArray>();
        req.add("hour");
        req.add("minute");
        req.add("message");
    } else if (strcmp(name, "delete_schedule") == 0) {
        JsonObject p1 = props["id"].to<JsonObject>();
        p1["type"] = "integer";
        p1["description"] = "Numeric ID of the timer or daily schedule";
        JsonArray req = schema["required"].to<JsonArray>();
        req.add("id");
    }
}

void add_openai_tools(JsonArray tools) {
    for (const auto& t : TOOL_DEFS) {
        JsonObject item = tools.add<JsonObject>();
        item["type"] = "function";
        JsonObject fn = item["function"].to<JsonObject>();
        fn["name"] = t.name;
        fn["description"] = t.description;
        populate_tool_schema(t.name, fn["parameters"].to<JsonObject>());
    }
}

void add_anthropic_tools(JsonArray tools) {
    for (const auto& t : TOOL_DEFS) {
        JsonObject item = tools.add<JsonObject>();
        item["name"] = t.name;
        item["description"] = t.description;
        populate_tool_schema(t.name, item["input_schema"].to<JsonObject>());
    }
}

String execute_local_tool(const String& name, JsonObjectConst args) {
    JsonDocument res;
    if (name == "set_expression") {
        String mood = args["mood"] | "happy";
        String color = args["color"] | "";
        uint32_t dur = args["duration_ms"] | 4000;
        uart_send_emote(mood.c_str(), dur);
        turn_mood_set = true;
        if (color.length() == 7 && color[0] == '#') {
            uart_send_color(color.c_str());
        }
        res["ok"] = true;
        res["mood"] = mood;
    } else if (name == "save_memory") {
        String key = args["key"] | "";
        String val = args["value"] | "";
        bool ok = grace_memory_set(key, val);
        res["ok"] = ok;
        res["key"] = key;
        res["value"] = val;
    } else if (name == "forget_memory") {
        String key = args["key"] | "";
        bool ok = grace_memory_delete(key);
        res["ok"] = ok;
        res["key"] = key;
    } else if (name == "set_timer") {
        uint32_t delay_s = args["delay_seconds"] | 0;
        String msg = args["message"] | "";
        String mood = args["mood"] | "happy";
        uint32_t id = grace_cron_add_timer(delay_s, msg, mood);
        res["ok"] = (id > 0);
        res["id"] = id;
        res["delay_seconds"] = delay_s;
        res["message"] = msg;
    } else if (name == "schedule_daily") {
        int h = args["hour"] | -1;
        int m = args["minute"] | -1;
        String msg = args["message"] | "";
        String mood = args["mood"] | "happy";
        uint32_t id = grace_cron_add_daily(h, m, msg, mood);
        res["ok"] = (id > 0);
        res["id"] = id;
        res["hour"] = h;
        res["minute"] = m;
        res["message"] = msg;
    } else if (name == "delete_schedule") {
        uint32_t id = args["id"] | 0;
        bool ok = grace_cron_delete(id);
        res["ok"] = ok;
        res["id"] = id;
    } else if (name == "get_device_status") {
        JsonDocument perf_doc, cron_doc, mem_doc;
        deserializeJson(perf_doc, sys_perf_json());
        deserializeJson(cron_doc, grace_cron_list_json());
        deserializeJson(mem_doc, grace_memory_list_json());
        res["ok"] = true;
        res["perf"] = perf_doc.as<JsonVariantConst>();
        res["cron"] = cron_doc.as<JsonVariantConst>();
        res["memories"] = mem_doc["memories"].as<JsonVariantConst>();
    } else {
        res["ok"] = false;
        res["error"] = "unknown tool";
    }

    String out;
    serializeJson(res, out);
    Serial.printf("[direct_ai] tool %s -> %s\n", name.c_str(), out.c_str());
    return out;
}

String build_system_prompt() {
    String p =
        "You are Grace, a friendly, curious, expressive desktop robot (named after Admiral Grace Hopper). "
        "Keep replies concise (1-3 sentences) and natural, without markdown formatting. "
        "You have local tools to change your expression, save or forget NVS memories about the user, "
        "set countdown timers or daily schedules, and read your live device status (chip temperature, RAM, CPU, uptime, time, schedules). "
        "When the user asks you to remember something, set a timer/reminder, or check your hardware/status, ALWAYS call the appropriate tool(s) first, then answer naturally using the tool results.\n";
    p += "Current local time: ";
    p += grace_cron_time_string();
    p += "\n";
    String mem = grace_memory_prompt_block();
    if (mem.length() > 0) {
        p += mem;
    }
    return p;
}

String extract_error_msg(int code, const String& body) {
    if (code <= 0) {
        return "Network error (" + String(code) + ")";
    }
    JsonDocument doc;
    if (deserializeJson(doc, body) == DeserializationError::Ok) {
        const char* msg = doc["error"]["message"] | doc["message"] | "";
        if (msg[0] == '\0' && doc.is<JsonArray>() && doc.size() > 0) {
            msg = doc[0]["error"]["message"] | "";
        }
        if (msg[0] != '\0') {
            return "HTTP " + String(code) + ": " + String(msg);
        }
    }
    String snip = body;
    snip.trim();
    if (snip.length() > 140) snip = snip.substring(0, 140);
    return snip.length() ? ("HTTP " + String(code) + ": " + snip) : ("HTTP " + String(code));
}

String apply_inline_mood_and_clean(String text) {
    text.trim();
    if (text.startsWith("[MOOD:")) {
        int end_idx = text.indexOf(']');
        if (end_idx > 6) {
            String mood = text.substring(6, end_idx);
            mood.trim();
            mood.toLowerCase();
            if (mood.length() > 0) {
                uart_send_emote(mood.c_str(), 4000);
                turn_mood_set = true;
            }
            text = text.substring(end_idx + 1);
            text.trim();
        }
    }
    return text;
}

bool https_post_json(const String& url, const char* auth_header_name, const String& auth_header_val,
                     bool is_anthropic, const String& payload, int& out_code, String& out_body) {
    WiFiClient plain_client;
    WiFiClientSecure sec_client;
    HTTPClient http;
    http.setTimeout(20000);
    bool begun = false;
    if (url.startsWith("https://")) {
        sec_client.setCACert(kGraceRootCAs);
        begun = http.begin(sec_client, url);
    } else {
        begun = http.begin(plain_client, url);
    }
    if (!begun) {
        out_code = -1;
        out_body = "HTTP begin failed";
        return false;
    }
    http.addHeader("Content-Type", "application/json");
    http.addHeader(auth_header_name, auth_header_val);
    if (is_anthropic) {
        http.addHeader("anthropic-version", "2023-06-01");
    }
    out_code = http.POST(payload);
    out_body = http.getString();
    http.end();
    return out_code >= 200 && out_code < 300;
}

String run_openai_compat_doc(const DeviceConfig& cfg, JsonDocument& req_doc) {
    String base = cfg.ai_base_url;
    while (base.endsWith("/")) base.remove(base.length() - 1);
    String url = base + "/chat/completions";
    String auth = "Bearer " + cfg.ai_api_key;

    JsonArray messages = req_doc["messages"];
    for (int turn = 0; turn < MAX_TOOL_TURNS; ++turn) {
        String payload;
        serializeJson(req_doc, payload);

        int code = 0;
        String resp_body;
        if (!https_post_json(url, "Authorization", auth, false, payload, code, resp_body)) {
            return "Sorry, AI error: " + extract_error_msg(code, resp_body);
        }

        JsonDocument resp_doc;
        if (deserializeJson(resp_doc, resp_body) != DeserializationError::Ok) {
            return "Sorry, I couldn't parse the AI response.";
        }

        JsonObject msg = resp_doc["choices"][0]["message"];
        if (msg.isNull()) {
            return "Sorry, the AI returned an empty response.";
        }

        JsonArray tool_calls = msg["tool_calls"];
        if (!tool_calls.isNull() && tool_calls.size() > 0) {
            messages.add(msg);
            for (JsonObject tc : tool_calls) {
                String tc_id = tc["id"] | "call_0";
                String fn_name = tc["function"]["name"] | "";
                String args_str = tc["function"]["arguments"] | "{}";

                JsonDocument args_doc;
                deserializeJson(args_doc, args_str);
                String tool_res = execute_local_tool(fn_name, args_doc.as<JsonObjectConst>());

                JsonObject tool_msg = messages.add<JsonObject>();
                tool_msg["role"] = "tool";
                tool_msg["tool_call_id"] = tc_id;
                tool_msg["name"] = fn_name;
                tool_msg["content"] = tool_res;
            }
            continue;
        }

        String text = msg["content"] | "";
        text = apply_inline_mood_and_clean(text);
        if (text.length() > 0) return text;
        return "Done!";
    }

    return "Done! I finished updating everything.";
}

String post_anthropic(const DeviceConfig& cfg, const String& user_prompt) {
    String base = cfg.ai_base_url;
    while (base.endsWith("/")) base.remove(base.length() - 1);
    String url = base.endsWith("/v1") ? (base + "/messages") : (base + "/v1/messages");

    JsonDocument req_doc;
    req_doc["model"] = cfg.ai_model;
    req_doc["max_tokens"] = 1024;
    req_doc["system"] = build_system_prompt();

    JsonArray messages = req_doc["messages"].to<JsonArray>();
    JsonObject usr_msg = messages.add<JsonObject>();
    usr_msg["role"] = "user";
    usr_msg["content"] = user_prompt;

    add_anthropic_tools(req_doc["tools"].to<JsonArray>());

    for (int turn = 0; turn < MAX_TOOL_TURNS; ++turn) {
        String payload;
        serializeJson(req_doc, payload);

        int code = 0;
        String resp_body;
        if (!https_post_json(url, "x-api-key", cfg.ai_api_key, true, payload, code, resp_body)) {
            return "Sorry, AI error: " + extract_error_msg(code, resp_body);
        }

        JsonDocument resp_doc;
        if (deserializeJson(resp_doc, resp_body) != DeserializationError::Ok) {
            return "Sorry, I couldn't parse the AI response.";
        }

        JsonArray content = resp_doc["content"];
        if (content.isNull() || content.size() == 0) {
            return "Sorry, the AI returned an empty response.";
        }

        JsonObject asst_msg = messages.add<JsonObject>();
        asst_msg["role"] = "assistant";
        asst_msg["content"] = content;

        String final_text;
        JsonDocument tr_doc;
        JsonArray tool_results = tr_doc.to<JsonArray>();

        for (JsonObject blk : content) {
            String type = blk["type"] | "";
            if (type == "text") {
                String t = blk["text"] | "";
                if (t.length() > 0) {
                    if (final_text.length() > 0) final_text += " ";
                    final_text += t;
                }
            } else if (type == "tool_use") {
                String id = blk["id"] | "";
                String name = blk["name"] | "";
                JsonObjectConst input = blk["input"];
                String tool_res = execute_local_tool(name, input);

                JsonObject tr = tool_results.add<JsonObject>();
                tr["type"] = "tool_result";
                tr["tool_use_id"] = id;
                tr["content"] = tool_res;
            }
        }

        if (tool_results.size() > 0) {
            JsonObject res_msg = messages.add<JsonObject>();
            res_msg["role"] = "user";
            res_msg["content"] = tool_results;
            continue;
        }

        final_text = apply_inline_mood_and_clean(final_text);
        if (final_text.length() > 0) return final_text;
        return "Done!";
    }

    return "Done! I finished updating everything.";
}

String post_openai_compat(const DeviceConfig& cfg, const String& user_prompt) {
    JsonDocument req_doc;
    req_doc["model"] = cfg.ai_model;
    req_doc["max_tokens"] = 1024;

    JsonArray messages = req_doc["messages"].to<JsonArray>();
    JsonObject sys_msg = messages.add<JsonObject>();
    sys_msg["role"] = "system";
    sys_msg["content"] = build_system_prompt();

    JsonObject usr_msg = messages.add<JsonObject>();
    usr_msg["role"] = "user";
    usr_msg["content"] = user_prompt;

    add_openai_tools(req_doc["tools"].to<JsonArray>());
    return run_openai_compat_doc(cfg, req_doc);
}

bool base64_encode_psram(const uint8_t* data, size_t len, String& out) {
    size_t max_b64 = ((len + 2U) / 3U) * 4U + 4U;
    unsigned char* b64 = static_cast<unsigned char*>(ps_malloc(max_b64));
    if (!b64) b64 = static_cast<unsigned char*>(malloc(max_b64));
    if (!b64) return false;
    size_t olen = 0;
    int rc = mbedtls_base64_encode(b64, max_b64, &olen, data, len);
    bool ok = false;
    if (rc == 0 && out.reserve(olen + 1)) {
        out.concat(reinterpret_cast<const char*>(b64), olen);
        ok = true;
    }
    free(b64);
    return ok;
}

String transcribe_openai_whisper(const DeviceConfig& cfg, const uint8_t* wav, size_t wav_len) {
    String base = cfg.ai_base_url;
    while (base.endsWith("/")) base.remove(base.length() - 1);
    String url = base + "/audio/transcriptions";

    const char* boundary = "----GraceVoiceBoundary7f2a";
    String head = "--";
    head += boundary;
    head += "\r\nContent-Disposition: form-data; name=\"model\"\r\n\r\nwhisper-1\r\n--";
    head += boundary;
    head += "\r\nContent-Disposition: form-data; name=\"file\"; filename=\"voice.wav\"\r\nContent-Type: audio/wav\r\n\r\n";
    String tail = "\r\n--";
    tail += boundary;
    tail += "--\r\n";

    size_t total_len = head.length() + wav_len + tail.length();
    uint8_t* body = static_cast<uint8_t*>(ps_malloc(total_len));
    if (!body) body = static_cast<uint8_t*>(malloc(total_len));
    if (!body) return "";

    memcpy(body, head.c_str(), head.length());
    memcpy(body + head.length(), wav, wav_len);
    memcpy(body + head.length() + wav_len, tail.c_str(), tail.length());

    WiFiClient plain_client;
    WiFiClientSecure sec_client;
    HTTPClient http;
    http.setTimeout(25000);
    bool begun = false;
    if (url.startsWith("https://")) {
        sec_client.setCACert(kGraceRootCAs);
        begun = http.begin(sec_client, url);
    } else {
        begun = http.begin(plain_client, url);
    }
    String transcript;
    if (begun) {
        String ctype = "multipart/form-data; boundary=";
        ctype += boundary;
        http.addHeader("Content-Type", ctype);
        http.addHeader("Authorization", "Bearer " + cfg.ai_api_key);
        int code = http.POST(body, total_len);
        if (code >= 200 && code < 300) {
            JsonDocument doc;
            if (deserializeJson(doc, http.getString()) == DeserializationError::Ok) {
                transcript = doc["text"] | "";
            }
        }
        http.end();
    }
    free(body);
    transcript.trim();
    return transcript;
}

String post_openai_compat_audio(const DeviceConfig& cfg, const uint8_t* wav, size_t wav_len) {
    String b64;
    if (!base64_encode_psram(wav, wav_len, b64)) {
        return "Sorry, I ran out of memory encoding audio.";
    }

    JsonDocument req_doc;
    req_doc["model"] = cfg.ai_model;
    req_doc["max_tokens"] = 1024;

    JsonArray messages = req_doc["messages"].to<JsonArray>();
    JsonObject sys_msg = messages.add<JsonObject>();
    sys_msg["role"] = "system";
    sys_msg["content"] = build_system_prompt();

    JsonObject usr_msg = messages.add<JsonObject>();
    usr_msg["role"] = "user";
    JsonArray parts = usr_msg["content"].to<JsonArray>();

    JsonObject p0 = parts.add<JsonObject>();
    p0["type"] = "text";
    p0["text"] = "Listen to the user's spoken request and reply concisely as Grace. Call any needed tools first.";

    JsonObject p1 = parts.add<JsonObject>();
    p1["type"] = "input_audio";
    JsonObject ia = p1["input_audio"].to<JsonObject>();
    ia["data"] = b64;
    ia["format"] = "wav";

    add_openai_tools(req_doc["tools"].to<JsonArray>());
    return run_openai_compat_doc(cfg, req_doc);
}

}  // namespace

void direct_ai_init() {
    if (!direct_ai_mutex) direct_ai_mutex = xSemaphoreCreateMutex();
    last_direct_hb_ms = 0;
}

void direct_ai_loop() {
    if (ws_client_is_connected()) return;
    const auto& cfg = setup_portal_config();
    if (cfg.conn_mode != "direct" && !grace_voice_is_hybrid_ready()) return;
    uint32_t now = millis();
    if (now - last_direct_hb_ms >= DIRECT_HB_INTERVAL_MS) {
        last_direct_hb_ms = now;
        uart_send_net_status(WiFi.status() == WL_CONNECTED);
    }
}

String direct_ai_prompt(const char* text) {
    ScopedDirectAiLock ai_lock;
    const auto& cfg = setup_portal_config();
    if (WiFi.status() != WL_CONNECTED) {
        String err = "I'm not connected to Wi-Fi yet.";
        uart_send_say(err.c_str(), 0);
        return err;
    }
    if (cfg.ai_api_key.length() == 0) {
        String err = "Please add an AI API key in Grace Setup first.";
        uart_send_say(err.c_str(), 0);
        return err;
    }

    turn_mood_set = false;
    uart_send_emote("curious", 5000);
    String reply;
    if (cfg.ai_provider == "anthropic") {
        reply = post_anthropic(cfg, String(text));
    } else {
        reply = post_openai_compat(cfg, String(text));
    }

    if (!turn_mood_set) {
        uart_send_emote("speaking", 4000);
    }
    uart_send_say(reply.c_str(), 0);
    return reply;
}

String direct_ai_prompt_audio(const uint8_t* wav_bytes, size_t wav_len) {
    ScopedDirectAiLock ai_lock;
    const auto& cfg = setup_portal_config();
    if (WiFi.status() != WL_CONNECTED) {
        String err = "I'm not connected to Wi-Fi yet.";
        uart_send_say(err.c_str(), 0);
        return err;
    }
    if (cfg.ai_api_key.length() == 0) {
        String err = "Please add an AI API key in Grace Setup first.";
        uart_send_say(err.c_str(), 0);
        return err;
    }
    if (!wav_bytes || wav_len <= 44) {
        return "";
    }

    turn_mood_set = false;
    uart_send_emote("curious", 5000);
    String reply;
    if (cfg.ai_provider == "openai") {
        String transcript = transcribe_openai_whisper(cfg, wav_bytes, wav_len);
        if (transcript.isEmpty()) {
            reply = "Sorry, I didn't catch that.";
        } else {
            reply = post_openai_compat(cfg, transcript);
        }
    } else if (cfg.ai_provider == "anthropic") {
        reply = "Sorry, Claude direct voice needs OpenAI or Gemini selected.";
    } else {
        reply = post_openai_compat_audio(cfg, wav_bytes, wav_len);
    }

    if (!turn_mood_set) {
        uart_send_emote("speaking", 5000);
    }
    uart_send_say(reply.c_str(), 0);
    return reply;
}

void direct_ai_handle_event(const char* json_line) {
    if (!json_line || !json_line[0]) return;
    JsonDocument doc;
    if (deserializeJson(doc, json_line) != DeserializationError::Ok) return;
    const char* ev = doc["ev"] | doc["event"] | "";
    if (strcmp(ev, "PETTED") == 0 || strcmp(ev, "wake") == 0) {
        if (grace_voice_is_busy()) {
            return;
        }
        if (grace_voice_is_hybrid_ready() && grace_voice_trigger_listen()) {
            return;
        }
        uart_send_emote("happy", 3000);
    }
}
