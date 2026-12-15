#include <Arduino.h>
#include <WiFi.h>
#include "pins.h"
#include "config.h"
#include "audio_i2s.h"
#include "camera_dvp.h"
#include "uart_bridge.h"
#include "setup_portal.h"
#include "direct_ai.h"
#include "grace_cron.h"
#include "grace_memory.h"
#include "grace_ota.h"
#include "grace_power.h"
#include "grace_voice.h"
#include "local_eyes.h"
#include "sys_perf.h"
#include "ws_client.h"

namespace {

int16_t mic_pcm[MIC_CHUNK_SAMPLES];
char uart_rx_buf[512];
size_t uart_rx_len = 0;

#if !defined(AUDIO_ENABLED) || AUDIO_ENABLED
void task_audio_tx(void* param) {
    (void)param;
    for (;;) {
        size_t samples = audio_read_mic_20ms(mic_pcm);
        if (samples > 0) {
            if (ws_client_is_connected()) {
                ws_send_pcm_frame(mic_pcm, samples);
            } else {
                grace_voice_feed_pcm(mic_pcm, samples);
            }
        } else {
            vTaskDelay(pdMS_TO_TICKS(5));
        }
    }
}
#endif

#if !defined(CAMERA_ENABLED) || CAMERA_ENABLED
void task_camera_tx(void* param) {
    (void)param;
    for (;;) {
        if (ws_client_is_connected() && camera_is_ready()) {
            camera_fb_t* fb = nullptr;
            if (camera_capture_jpeg(&fb)) {
                ws_send_jpeg_frame(fb->buf, fb->len);
                camera_release_fb(fb);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(CAMERA_INTERVAL_MS));
    }
}
#endif

#if defined(LOCAL_EYES_ENABLED) && LOCAL_EYES_ENABLED
void task_local_eyes(void* param) {
    (void)param;
    for (;;) {
        local_eyes_update();
        vTaskDelay(pdMS_TO_TICKS(local_eyes_get_frame_delay_ms()));
    }
}
#endif

void task_net_loop(void* param) {
    (void)param;
    for (;;) {
        setup_portal_loop();
        ws_client_loop();
        direct_ai_loop();
        grace_cron_loop();
        grace_power_loop();
        grace_voice_loop();
        sys_perf_loop();
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

void task_uart_rx(void* param) {
    (void)param;
    bool uart_rx_overflow = false;
    for (;;) {
        while (Serial1.available() > 0) {
            int c = Serial1.read();
            if (c < 0) break;
            if (c == '\n') {
                if (!uart_rx_overflow && uart_rx_len > 0) {
                    uart_rx_buf[uart_rx_len] = '\0';
                    if (!grace_ota_on_uart_line(uart_rx_buf)) {
                        setup_portal_update_node_a_stat(uart_rx_buf);
                        if (ws_client_is_connected()) {
                            ws_send_text_line(uart_rx_buf);
                        } else if (setup_portal_is_direct_mode() || grace_voice_is_hybrid_ready()) {
                            direct_ai_handle_event(uart_rx_buf);
                        }
                    }
                }
                uart_rx_len = 0;
                uart_rx_overflow = false;
            } else if (c != '\r' && !uart_rx_overflow) {
                if (uart_rx_len < sizeof(uart_rx_buf) - 1) {
                    uart_rx_buf[uart_rx_len++] = static_cast<char>(c);
                } else {
                    uart_rx_overflow = true;
                }
            }
        }
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

} // namespace

void setup() {
    Serial.begin(115200);
    Serial.println("[Grace] Booting...");
    uart_bridge_init(UART1_BAUD, PIN_UART1_RX, PIN_UART1_TX);

#if !defined(AUDIO_ENABLED) || AUDIO_ENABLED
    audio_i2s_init();
#endif
#if !defined(CAMERA_ENABLED) || CAMERA_ENABLED
    camera_dvp_init();
#endif
#if defined(LOCAL_EYES_ENABLED) && LOCAL_EYES_ENABLED
    local_eyes_init();
    Serial.println("[Grace] Local eyes ready");
#endif
    setup_portal_init();
    ws_client_init_mutex();
    grace_ota_init();
    grace_power_init();
    grace_voice_init();
    sys_perf_init();
    grace_memory_init();
    grace_cron_init();
    direct_ai_init();
    Serial.printf("[Grace] Portal ready (STA=%d, IP=%s)\n",
                  setup_portal_sta_connected() ? 1 : 0,
                  setup_portal_sta_connected() ? WiFi.localIP().toString().c_str() : WiFi.softAPIP().toString().c_str());

    // Sync saved eye color to Node A (and local eyes in all-in-one mode) on boot
    uart_send_color(setup_portal_config().eye_color.c_str());

    const DeviceConfig& cfg = setup_portal_config();
    if (setup_portal_sta_connected()) {
        if (cfg.conn_mode == "relay" && !cfg.relay_host.isEmpty()) {
            ws_client_init(cfg.relay_host.c_str(), cfg.relay_port, RELAY_PATH);
        }
        if (cfg.conn_mode == "direct" || grace_voice_is_hybrid_ready()) {
            direct_ai_init();
        }
    }

#if !defined(AUDIO_ENABLED) || AUDIO_ENABLED
    xTaskCreatePinnedToCore(task_audio_tx,  "task_audio_tx",  8192, nullptr, 3, nullptr, 1);
#endif
#if !defined(CAMERA_ENABLED) || CAMERA_ENABLED
    xTaskCreatePinnedToCore(task_camera_tx, "task_camera_tx", 4096, nullptr, 2, nullptr, 1);
#endif
#if defined(LOCAL_EYES_ENABLED) && LOCAL_EYES_ENABLED
    xTaskCreatePinnedToCore(task_local_eyes, "task_local_eyes", 6144, nullptr, 3, nullptr, 1);
#endif
    xTaskCreatePinnedToCore(task_uart_rx,   "task_uart_rx",   8192, nullptr, 3, nullptr, 0);
    xTaskCreatePinnedToCore(task_net_loop,  "task_net_loop", 16384, nullptr, 1, nullptr, 0);
}

void loop() {
    vTaskDelay(pdMS_TO_TICKS(1000));
}
