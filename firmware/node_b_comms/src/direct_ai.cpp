#include "direct_ai.h"
#include "setup_portal.h"
#include "uart_bridge.h"

#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>

namespace {

uint32_t last_direct_hb_ms = 0;

void dispatch_tool_call(const char* name, JsonObject args) {
    if (!name) return;
    JsonDocument cmd;
    cmd["t"] = "cmd";
    cmd["seq"] = g_uart1_seq++;

    if (strcmp(name, "set_expression") == 0) {
        cmd["op"] = "emote";
        cmd["val"] = args["mood"] | "neutral";
        if (!args["duration_ms"].isNull()) {
            int ms = constrain(args["duration_ms"].as<int>(), 500, 5000);
            cmd["ms"] = ms;
        }
        if (!args["color"].isNull()) {
            cmd["color"] = args["color"].as<const char*>();
        }
    } else if (strcmp(name, "move_treads") == 0) {
        cmd["op"] = "drive";
        cmd["l"] = constrain(args["left"] | 0, -255, 255);
        cmd["r"] = constrain(args["right"] | 0, -255, 255);
        cmd["ms"] = constrain(args["duration_ms"] | 200, 100, 2000);
    } else if (strcmp(name, "move_head_and_lift") == 0) {
        if (!args["head_deg"].isNull()) {
            cmd["op"] = "head";
            cmd["deg"] = constrain(args["head_deg"].as<int>(), -20, 45);
        } else {
            return;
        }
    } else {
        return;
    }

    char buf[256];
    size_t n = serializeJson(cmd, buf, sizeof(buf));
    uart_send_json_line(buf, n);
}

String post_anthropic(const DeviceConfig& cfg, const char* prompt) {
    String url = cfg.ai_base_url;
    if (url.endsWith("/")) url.remove(url.length() - 1);
    url += "/v1/messages";

    JsonDocument req;
    req["model"] = cfg.ai_model;
    req["max_tokens"] = 256;
    req["system"] = "You are Grace, a clever, friendly desktop robot named in honor of Rear Admiral Grace Hopper. Use set_expression to react.";

    JsonArray msgs = req["messages"].to<JsonArray>();
    JsonObject usr = msgs.add<JsonObject>();
    usr["role"] = "user";
    usr["content"] = prompt;

    JsonArray tools = req["tools"].to<JsonArray>();
    JsonObject t1 = tools.add<JsonObject>();
    t1["name"] = "set_expression";
    t1["description"] = "Set robot eye mood and optional hex color.";
    t1["input_schema"]["type"] = "object";
    t1["input_schema"]["properties"]["mood"]["type"] = "string";
    t1["input_schema"]["properties"]["color"]["type"] = "string";

    String body;
    serializeJson(req, body);

    WiFiClientSecure client;
    client.setInsecure();
    HTTPClient http;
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

    JsonDocument res;
    if (deserializeJson(res, resp)) {
        return "Invalid Anthropic response";
    }
    String reply = "OK";
    for (JsonObject blk : res["content"].as<JsonArray>()) {
        const char* btype = blk["type"] | "";
        if (strcmp(btype, "tool_use") == 0) {
            dispatch_tool_call(blk["name"] | "", blk["input"].as<JsonObject>());
        } else if (strcmp(btype, "text") == 0) {
            reply = blk["text"] | "OK";
        }
    }
    return reply;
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
    sys["content"] = "You are Grace, a clever, friendly desktop robot named in honor of Rear Admiral Grace Hopper. Use set_expression and move_treads to react.";
    JsonObject usr = msgs.add<JsonObject>();
    usr["role"] = "user";
    usr["content"] = prompt;

    JsonArray tools = req["tools"].to<JsonArray>();
    JsonObject t1 = tools.add<JsonObject>();
    t1["type"] = "function";
    t1["function"]["name"] = "set_expression";
    t1["function"]["parameters"]["type"] = "object";
    t1["function"]["parameters"]["properties"]["mood"]["type"] = "string";
    t1["function"]["parameters"]["properties"]["color"]["type"] = "string";

    String body;
    serializeJson(req, body);

    WiFiClientSecure client;
    client.setInsecure();
    HTTPClient http;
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

    JsonDocument res;
    if (deserializeJson(res, resp)) {
        return "Invalid AI response";
    }
    JsonObject msg = res["choices"][0]["message"];
    for (JsonObject tc : msg["tool_calls"].as<JsonArray>()) {
        const char* fn = tc["function"]["name"];
        JsonDocument args_doc;
        deserializeJson(args_doc, tc["function"]["arguments"] | "{}");
        dispatch_tool_call(fn, args_doc.as<JsonObject>());
    }
    const char* txt = msg["content"] | "OK";
    return String(txt);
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
