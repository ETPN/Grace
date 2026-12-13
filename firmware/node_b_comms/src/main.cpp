#include <Arduino.h>
#include "pins.h"
#include "config.h"
#include "audio_i2s.h"
#include "camera_dvp.h"
#include "uart_bridge.h"
#include "setup_portal.h"
#include "direct_ai.h"
#include "ws_client.h"

namespace {

int16_t mic_pcm[MIC_CHUNK_SAMPLES];
char uart_rx_buf[512];
size_t uart_rx_len = 0;

void task_audio_tx(void* param) {
    (void)param;
    for (;;) {
        size_t samples = audio_read_mic_20ms(mic_pcm);
        if (samples > 0 && ws_client_is_connected()) {
            ws_send_pcm_frame(mic_pcm, samples);
        } else {
            vTaskDelay(pdMS_TO_TICKS(5));
        }
    }
}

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

void task_uart_rx(void* param) {
    (void)param;
    for (;;) {
        while (Serial1.available() > 0) {
            int c = Serial1.read();
            if (c < 0) break;
            if (c == '\n') {
                uart_rx_buf[uart_rx_len] = '\0';
                if (uart_rx_len > 0) {
                    setup_portal_update_node_a_stat(uart_rx_buf);
                    if (ws_client_is_connected()) {
                        ws_send_text_line(uart_rx_buf);
                    } else if (setup_portal_config().conn_mode == "direct") {
                        direct_ai_handle_event(uart_rx_buf);
                    }
                }
                uart_rx_len = 0;
            } else if (c != '\r') {
                if (uart_rx_len < sizeof(uart_rx_buf) - 1) {
                    uart_rx_buf[uart_rx_len++] = static_cast<char>(c);
                } else {
                    uart_rx_len = 0;
                }
            }
        }
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

} // namespace

void setup() {
    Serial.begin(115200);
    uart_bridge_init(UART1_BAUD, PIN_UART1_RX, PIN_UART1_TX);

    audio_i2s_init();
    camera_dvp_init();
    setup_portal_init();

    // Sync saved eye color to Node A on boot
    uart_send_color(setup_portal_config().eye_color.c_str());

    const DeviceConfig& cfg = setup_portal_config();
    if (setup_portal_sta_connected()) {
        if (cfg.conn_mode == "relay") {
            ws_client_init(cfg.relay_host.c_str(), cfg.relay_port, RELAY_PATH);
        } else {
            direct_ai_init();
        }
    }

    xTaskCreatePinnedToCore(task_audio_tx,  "task_audio_tx",  4096, nullptr, 3, nullptr, 1);
    xTaskCreatePinnedToCore(task_camera_tx, "task_camera_tx", 4096, nullptr, 2, nullptr, 1);
    xTaskCreatePinnedToCore(task_uart_rx,   "task_uart_rx",   4096, nullptr, 3, nullptr, 0);
}

void loop() {
    setup_portal_loop();
    ws_client_loop();
    direct_ai_loop();
    vTaskDelay(pdMS_TO_TICKS(5));
}
