#include "direct_ai.h"
#include "setup_portal.h"
#include "uart_bridge.h"

#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>

namespace {

uint32_t last_direct_hb_ms = 0;

constexpr const char* DIRECT_SYSTEM_PROMPT =
    "You are Grace, a clever, friendly desktop robot named in honor of Rear Admiral Grace Hopper. "
    "Reply in 1-2 short, friendly sentences. Start your reply with a mood tag like "
    "[mood:happy], [mood:curious], [mood:excited], [mood:love], [mood:confused], [mood:sad], "
    "[mood:frustrated], [mood:sleepy], [mood:hungry], [mood:startled], [mood:angry], or [mood:neutral], "
    "followed by your answer.";

String extract_error_msg(int code, const String& resp) {
    JsonDocument doc;
    if (!deserializeJson(doc, resp)) {
        const char* msg = doc["error"]["message"] | "";
        if (msg[0] == '\0' && doc.is<JsonArray>() && doc.size() > 0) {
            msg = doc[0]["error"]["message"] | "";
        }
        if (msg[0] != '\0') {
            return "AI error (HTTP " + String(code) + "): " + String(msg);
        }
    }
    return "AI error (HTTP " + String(code) + ")";
}

String apply_inline_mood_and_clean(String text) {
    text.trim();
    if (text.length() >= 7) {
        String head = text.substring(0, 6);
        head.toLowerCase();
        if (head == "[mood:") {
            int close_idx = text.indexOf(']', 6);
            if (close_idx > 6 && close_idx <= 24) {
                String mood = text.substring(6, close_idx);
                mood.trim();
                mood.toLowerCase();
                if (!mood.isEmpty()) {
                    uart_send_emote(mood.c_str(), 4000);
                }
                text = text.substring(close_idx + 1);
                text.trim();
            }
        }
    }
    return text;
}

String post_anthropic(const DeviceConfig& cfg, const char* prompt) {
    String url = cfg.ai_base_url;
    if (url.endsWith("/")) url.remove(url.length() - 1);
    url += "/v1/messages";

    JsonDocument req;
    req["model"] = cfg.ai_model;
    req["max_tokens"] = 300;
    req["system"] = DIRECT_SYSTEM_PROMPT;

    JsonArray msgs = req["messages"].to<JsonArray>();
    JsonObject usr = msgs.add<JsonObject>();
    usr["role"] = "user";
    usr["content"] = prompt;

    String body;
    serializeJson(req, body);

    WiFiClientSecure client;
    client.setInsecure();
    HTTPClient http;
    http.setTimeout(20000);
    if (!http.begin(client, url)) {
        return "HTTP connect failed";
    }
    http.addHeader("Content-Type", "application/json");
    http.addHeader("x-api-key", cfg.ai_api_key);
    http.addHeader("anthropic-version", "2023-06-01");
    int code = http.POST(body);
    if (code <= 0) {
        http.end();
        return "Request failed";
    }
    String resp = http.getString();
    http.end();

    if (code >= 400) {
        return extract_error_msg(code, resp);
    }

    JsonDocument res;
    if (deserializeJson(res, resp)) {
        return "Invalid Anthropic response";
    }
    String reply;
    for (JsonObject blk : res["content"].as<JsonArray>()) {
        if (strcmp(blk["type"] | "", "text") == 0) {
            const char* part = blk["text"] | "";
            if (part[0] != '\0') {
                if (!reply.isEmpty()) reply += " ";
                reply += part;
            }
        }
    }
    if (reply.isEmpty()) {
        return "No text reply from AI (HTTP " + String(code) + ")";
    }
    return apply_inline_mood_and_clean(reply);
}

String post_openai_compat(const DeviceConfig& cfg, const char* prompt) {
    String url = cfg.ai_base_url;
    if (url.endsWith("/")) url.remove(url.length() - 1);
    url += "/chat/completions";

    JsonDocument req;
    req["model"] = cfg.ai_model;
    JsonArray msgs = req["messages"].to<JsonArray>();
    JsonObject sys = msgs.add<JsonObject>();
    sys["role"] = "system";
    sys["content"] = DIRECT_SYSTEM_PROMPT;
    JsonObject usr = msgs.add<JsonObject>();
    usr["role"] = "user";
    usr["content"] = prompt;

    String body;
    serializeJson(req, body);

    WiFiClientSecure client;
    client.setInsecure();
    HTTPClient http;
    http.setTimeout(20000);
    if (!http.begin(client, url)) {
        return "HTTP connect failed";
    }
    http.addHeader("Content-Type", "application/json");
    http.addHeader("Authorization", "Bearer " + cfg.ai_api_key);
    int code = http.POST(body);
    if (code <= 0) {
        http.end();
        return "Request failed";
    }
    String resp = http.getString();
    http.end();

    if (code >= 400) {
        return extract_error_msg(code, resp);
    }

    JsonDocument res;
    if (deserializeJson(res, resp)) {
        return "Invalid AI response";
    }
    JsonObject msg = res["choices"][0]["message"];
    String reply;
    if (msg["content"].is<const char*>()) {
        reply = msg["content"].as<const char*>();
    } else if (msg["content"].is<JsonArray>()) {
        for (JsonObject part : msg["content"].as<JsonArray>()) {
            const char* t = part["text"] | "";
            if (t[0] != '\0') {
                if (!reply.isEmpty()) reply += " ";
                reply += t;
            }
        }
    }
    if (reply.isEmpty()) {
        return "No text reply from AI (HTTP " + String(code) + ")";
    }
    return apply_inline_mood_and_clean(reply);
}

} // namespace

void direct_ai_init() {
    if (setup_portal_sta_connected() && setup_portal_config().conn_mode == "direct") {
        uart_send_net_status(true);
        last_direct_hb_ms = millis();
    }
}

void direct_ai_loop() {
    if (!setup_portal_sta_connected() || setup_portal_config().conn_mode != "direct") {
        return;
    }
    uint32_t now = millis();
    if (now - last_direct_hb_ms >= 2000) {
        last_direct_hb_ms = now;
        uart_send_net_status(true);
    }
}

String direct_ai_prompt(const char* prompt) {
    const DeviceConfig& cfg = setup_portal_config();
    if (cfg.ai_api_key.isEmpty()) {
        return "API key not set in setup portal.";
    }
    if (cfg.ai_provider == "anthropic") {
        return post_anthropic(cfg, prompt);
    }
    return post_openai_compat(cfg, prompt);
}

void direct_ai_handle_event(const char* evt_json) {
    JsonDocument doc;
    if (deserializeJson(doc, evt_json)) return;
    if (strcmp(doc["t"] | "", "evt") != 0) return;
    const char* ev = doc["ev"] | "";
    if (strcmp(ev, "PETTED") == 0) {
        uart_send_emote("happy", 2500);
    } else if (strcmp(ev, "CLIFF") == 0 || strcmp(ev, "PICKED_UP") == 0) {
        uart_send_emote("startled", 1500);
    }
}
