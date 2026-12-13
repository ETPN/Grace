#include "ws_client.h"
#include "config.h"
#include "audio_i2s.h"

#include <WiFi.h>
#include <WebSocketsClient.h>
#include <ArduinoJson.h>

namespace {

WebSocketsClient ws;
volatile bool ws_connected = false;
uint32_t net_seq = 1;
uint32_t last_net_hb_ms = 0;

uint8_t tx_pcm_buf[1 + MIC_CHUNK_SAMPLES * sizeof(int16_t)];

void forward_to_node_a(const uint8_t* payload, size_t length) {
    if (!payload || length == 0) return;
    Serial1.write(payload, length);
    if (payload[length - 1] != '\n') {
        Serial1.write('\n');
    }
}

void on_ws_event(WStype_t type, uint8_t* payload, size_t length) {
    switch (type) {
        case WStype_CONNECTED:
            ws_connected = true;
            ws_send_net_status(true);
            last_net_hb_ms = millis();
            break;

        case WStype_DISCONNECTED:
            ws_connected = false;
            ws_send_net_status(false);
            break;

        case WStype_TEXT:
            forward_to_node_a(payload, length);
            break;

        case WStype_BIN:
            if (length > 1 && payload[0] == WS_FRAME_PCM) {
                audio_write_speaker(payload + 1, length - 1);
            }
            break;

        default:
            break;
    }
}

} // namespace

void ws_client_init() {
    WiFi.mode(WIFI_STA);
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

    ws.begin(RELAY_HOST, RELAY_PORT, RELAY_PATH);
    ws.onEvent(on_ws_event);
    ws.setReconnectInterval(3000);
    ws.enableHeartbeat(15000, 3000, 2);
}

void ws_client_loop() {
    ws.loop();

    uint32_t now = millis();
    if (ws_connected && (now - last_net_hb_ms >= NET_HEARTBEAT_MS)) {
        last_net_hb_ms = now;
        ws_send_net_status(true);
    }
}

bool ws_client_is_connected() {
    return ws_connected && (WiFi.status() == WL_CONNECTED);
}

bool ws_send_pcm_frame(const int16_t* samples, size_t sample_count) {
    if (!ws_client_is_connected() || !samples || sample_count == 0) return false;
    if (sample_count > MIC_CHUNK_SAMPLES) sample_count = MIC_CHUNK_SAMPLES;
    tx_pcm_buf[0] = WS_FRAME_PCM;
    memcpy(tx_pcm_buf + 1, samples, sample_count * sizeof(int16_t));
    return ws.sendBIN(tx_pcm_buf, 1 + sample_count * sizeof(int16_t));
}

bool ws_send_jpeg_frame(const uint8_t* jpeg, size_t len) {
    if (!ws_client_is_connected() || !jpeg || len == 0) return false;
    uint8_t* frame = static_cast<uint8_t*>(ps_malloc(1 + len));
    if (!frame) {
        frame = static_cast<uint8_t*>(malloc(1 + len));
    }
    if (!frame) return false;
    frame[0] = WS_FRAME_JPEG;
    memcpy(frame + 1, jpeg, len);
    bool ok = ws.sendBIN(frame, 1 + len);
    free(frame);
    return ok;
}

bool ws_send_text_line(const char* line) {
    if (!ws_client_is_connected() || !line) return false;
    return ws.sendTXT(line);
}

void ws_send_net_status(bool online) {
    JsonDocument doc;
    doc["t"] = "cmd";
    doc["seq"] = net_seq++;
    doc["op"] = "net";
    doc["online"] = online;
    serializeJson(doc, Serial1);
    Serial1.write('\n');
}
