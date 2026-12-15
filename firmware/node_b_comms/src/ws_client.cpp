#include "ws_client.h"
#include "config.h"
#include "audio_i2s.h"
#include "uart_bridge.h"
#include "sys_perf.h"

#include <WiFi.h>
#include <WebSocketsClient.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/ringbuf.h>

namespace {

WebSocketsClient ws;
SemaphoreHandle_t ws_mutex = nullptr;
RingbufHandle_t spk_rb = nullptr;
TaskHandle_t spk_task = nullptr;
volatile bool ws_enabled = false;
volatile bool ws_connected = false;
uint32_t last_net_hb_ms = 0;
uint32_t last_perf_ms = 0;

uint8_t tx_pcm_buf[1 + MIC_CHUNK_SAMPLES * sizeof(int16_t)];

void ensure_ws_mutex() {
    if (!ws_mutex) {
        ws_mutex = xSemaphoreCreateRecursiveMutex();
    }
}

#if !defined(AUDIO_ENABLED) || AUDIO_ENABLED
void task_ws_speaker(void* param) {
    (void)param;
    for (;;) {
        if (!spk_rb) {
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }
        size_t item_sz = 0;
        uint8_t* item = static_cast<uint8_t*>(
            xRingbufferReceiveUpTo(spk_rb, &item_sz, pdMS_TO_TICKS(100), 960));
        if (item && item_sz > 0) {
            audio_write_speaker_all(item, item_sz & ~static_cast<size_t>(1));
            vRingbufferReturnItem(spk_rb, item);
        }
    }
}
#endif

void on_ws_event(WStype_t type, uint8_t* payload, size_t length) {
    switch (type) {
        case WStype_CONNECTED:
            ws_connected = true;
            ws_send_net_status(true);
            last_net_hb_ms = millis();
            last_perf_ms = millis();
            ws_send_text_line(sys_perf_json().c_str());
            break;

        case WStype_DISCONNECTED:
            ws_connected = false;
            ws_send_net_status(false);
            break;

        case WStype_TEXT:
            uart_send_json_line(reinterpret_cast<const char*>(payload), length);
            break;

        case WStype_BIN:
            if (length > 1 && payload[0] == WS_FRAME_PCM) {
                size_t even_len = (length - 1) & ~static_cast<size_t>(1);
                if (even_len > 0 && spk_rb) {
                    xRingbufferSend(spk_rb, payload + 1, even_len, 0);
                }
            }
            break;

        default:
            break;
    }
}

} // namespace

void ws_client_init_mutex() {
    ensure_ws_mutex();
#if !defined(AUDIO_ENABLED) || AUDIO_ENABLED
    if (!spk_rb) {
        spk_rb = xRingbufferCreate(16384, RINGBUF_TYPE_BYTEBUF);
    }
    if (!spk_task && spk_rb) {
        xTaskCreatePinnedToCore(task_ws_speaker, "task_ws_spk", 3072, nullptr, 2, &spk_task, 1);
    }
#endif
}

void ws_client_init(const char* host, uint16_t port, const char* path) {
    ensure_ws_mutex();
    if (ws_mutex && xSemaphoreTakeRecursive(ws_mutex, pdMS_TO_TICKS(200)) == pdTRUE) {
        if (ws_enabled) {
            ws.disconnect();
            ws_connected = false;
        }
        if (!host || host[0] == '\0') {
            ws_enabled = false;
            xSemaphoreGiveRecursive(ws_mutex);
            return;
        }
        ws_enabled = true;
        ws.begin(host, port, path);
        ws.onEvent(on_ws_event);
        ws.setReconnectInterval(3000);
        ws.enableHeartbeat(15000, 3000, 2);
        xSemaphoreGiveRecursive(ws_mutex);
    }
}

void ws_client_loop() {
    if (!ws_enabled) return;
    ensure_ws_mutex();
    if (ws_mutex && xSemaphoreTakeRecursive(ws_mutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        ws.loop();
        xSemaphoreGiveRecursive(ws_mutex);
    }

    uint32_t now = millis();
    if (ws_client_is_connected() && (now - last_net_hb_ms >= NET_HEARTBEAT_MS)) {
        last_net_hb_ms = now;
        ws_send_net_status(true);
    }
    if (ws_client_is_connected() && (now - last_perf_ms >= 2000U)) {
        last_perf_ms = now;
        ws_send_text_line(sys_perf_json().c_str());
    }
}

bool ws_client_is_connected() {
    return ws_enabled && ws_connected && (WiFi.status() == WL_CONNECTED);
}

bool ws_send_pcm_frame(const int16_t* samples, size_t sample_count) {
    if (!ws_client_is_connected() || !samples || sample_count == 0) return false;
    if (sample_count > MIC_CHUNK_SAMPLES) sample_count = MIC_CHUNK_SAMPLES;
    ensure_ws_mutex();
    if (!ws_mutex || xSemaphoreTakeRecursive(ws_mutex, pdMS_TO_TICKS(20)) != pdTRUE) return false;
    if (!ws_client_is_connected()) {
        xSemaphoreGiveRecursive(ws_mutex);
        return false;
    }
    tx_pcm_buf[0] = WS_FRAME_PCM;
    memcpy(tx_pcm_buf + 1, samples, sample_count * sizeof(int16_t));
    bool ok = ws.sendBIN(tx_pcm_buf, 1 + sample_count * sizeof(int16_t));
    xSemaphoreGiveRecursive(ws_mutex);
    return ok;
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
    ensure_ws_mutex();
    bool ok = false;
    if (ws_mutex && xSemaphoreTakeRecursive(ws_mutex, pdMS_TO_TICKS(20)) == pdTRUE) {
        if (ws_client_is_connected()) {
            ok = ws.sendBIN(frame, 1 + len);
        }
        xSemaphoreGiveRecursive(ws_mutex);
    }
    free(frame);
    return ok;
}

bool ws_send_text_line(const char* line) {
    if (!ws_client_is_connected() || !line) return false;
    ensure_ws_mutex();
    if (!ws_mutex || xSemaphoreTakeRecursive(ws_mutex, pdMS_TO_TICKS(20)) != pdTRUE) return false;
    bool ok = false;
    if (ws_client_is_connected()) {
        ok = ws.sendTXT(line);
    }
    xSemaphoreGiveRecursive(ws_mutex);
    return ok;
}

void ws_send_net_status(bool online) {
    uart_send_net_status(online);
}
