#include "uart_link.h"
#include "pins.h"
#include "config.h"
#include "robot_state.h"
#include "eyes_lvgl.h"
#include "motion_safety.h"
#include "uart_ota.h"

#include <ArduinoJson.h>

#ifndef FW_VERSION
#define FW_VERSION "0.2.3"
#endif
#ifndef FW_TARGET
#define FW_TARGET "esp32_wroom_node_a"
#endif

namespace {

char rx_line[1088];
size_t rx_len = 0;
bool rx_overflow = false;
char usb_line[256];
size_t usb_len = 0;
bool usb_overflow = false;

bool parse_hex_color(const char* hex, uint32_t& out) {
    if (!hex) return false;
    if (hex[0] == '#') hex++;
    if (strlen(hex) != 6) return false;
    for (int i = 0; i < 6; ++i) {
        if (!isxdigit(static_cast<unsigned char>(hex[i]))) return false;
    }
    char* end = nullptr;
    unsigned long val = strtoul(hex, &end, 16);
    if (!end || *end != '\0') return false;
    out = static_cast<uint32_t>(val & 0xFFFFFFUL);
    return true;
}

void handle_command_line(const char* line) {
    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, line);
    if (err) {
        return;
    }

    const char* t = doc["t"];
    if (!t || strcmp(t, "cmd") != 0) {
        return;
    }

    const char* op = doc["op"];
    if (!op) {
        return;
    }

    uint32_t now = millis();
    const bool is_interactive = (strcmp(op, "net") != 0 && strncmp(op, "ota_", 4) != 0);
    if (xSemaphoreTake(g_state.mutex, pdMS_TO_TICKS(5)) == pdTRUE) {
        g_state.last_net_hb_ms = now;
        if (is_interactive) {
            g_state.last_interaction_ms = now;
        }
        xSemaphoreGive(g_state.mutex);
    }

    if (strcmp(op, "emote") == 0) {
        if (uart_ota_is_active()) return;
        const char* val = doc["val"] | "neutral";
        int32_t raw_ms = doc["ms"] | 0;
        uint32_t ms = (raw_ms > 0) ? static_cast<uint32_t>(raw_ms) : 0U;
        const char* color_str = doc["color"] | nullptr;
        uint32_t rgb = 0;
        if (color_str && parse_hex_color(color_str, rgb)) {
            eyes_set_color(rgb);
        }
        eyes_set_mood(parse_eye_mood(val), ms);
    } else if (strcmp(op, "color") == 0) {
        const char* hex_str = doc["hex"] | nullptr;
        uint32_t rgb = 0;
        if (hex_str && parse_hex_color(hex_str, rgb)) {
            eyes_set_color(rgb);
        }
    } else if (strcmp(op, "drive") == 0) {
        if (uart_ota_is_active()) {
            motion_stop();
            return;
        }
        int l = doc["l"] | 0;
        int r = doc["r"] | 0;
        int32_t raw_ms = doc["ms"] | 200;
        uint32_t ms = (raw_ms > 0) ? static_cast<uint32_t>(raw_ms) : 1U;
        motion_drive(l, r, ms);
    } else if (strcmp(op, "head") == 0) {
        if (uart_ota_is_active()) return;
        int deg = doc["deg"] | 0;
        motion_set_head(deg);
    } else if (strcmp(op, "lift") == 0) {
        if (uart_ota_is_active()) return;
        int deg = doc["deg"] | 0;
        motion_set_lift(deg);
    } else if (strcmp(op, "stop") == 0) {
        motion_stop();
    } else if (strcmp(op, "say") == 0) {
        if (uart_ota_is_active()) return;
        const char* txt = doc["text"] | "";
        int32_t raw_ms = doc["ms"] | 0;
        uint32_t ms = (raw_ms > 0) ? static_cast<uint32_t>(raw_ms) : 0U;
        eyes_show_text(txt, ms);
    } else if (strcmp(op, "ota_begin") == 0) {
        uint32_t sz = doc["size"] | 0U;
        const char* sha = doc["sha256"] | "";
        uart_ota_handle_begin(sz, sha);
    } else if (strcmp(op, "ota_chunk") == 0) {
        int32_t idx = doc["idx"] | -1;
        const char* data = doc["data"] | "";
        uart_ota_handle_chunk(idx, data);
    } else if (strcmp(op, "ota_end") == 0) {
        uart_ota_handle_end();
    } else if (strcmp(op, "ota_abort") == 0) {
        uart_ota_handle_abort();
    } else if (strcmp(op, "net") == 0) {
        bool online = doc["online"] | false;
        if (xSemaphoreTake(g_state.mutex, pdMS_TO_TICKS(5)) == pdTRUE) {
            g_state.net_online = online;
            g_state.last_net_hb_ms = now;
            if (!g_state.safety_override) {
                g_state.mode = online ? RobotMode::ONLINE_AGENT : RobotMode::OFFLINE_PET;
            }
            xSemaphoreGive(g_state.mutex);
        }
    }
}

void send_event_packet(const RobotEvent& evt) {
    JsonDocument doc;
    doc["t"] = "evt";
    switch (evt.type) {
        case EventType::CLIFF:
            doc["ev"] = "CLIFF";
            doc["mask"] = evt.mask;
            break;
        case EventType::PICKED_UP:
            doc["ev"] = "PICKED_UP";
            doc["val"] = evt.flag;
            break;
        case EventType::PETTED:
            doc["ev"] = "PETTED";
            doc["ms"] = evt.ms;
            break;
        case EventType::OBSTACLE:
            doc["ev"] = "OBSTACLE";
            doc["mm"] = evt.mm;
            break;
    }
    serializeJson(doc, Serial1);
    Serial1.write('\n');
}

void send_stat_heartbeat() {
    float vbat = 0.0f;
    RobotMode mode = RobotMode::OFFLINE_PET;
    int head = 0;
    int lift = 0;

    if (xSemaphoreTake(g_state.mutex, pdMS_TO_TICKS(5)) == pdTRUE) {
        vbat = g_state.vbat;
        mode = g_state.mode;
        head = g_state.head_deg;
        lift = g_state.lift_deg;
        xSemaphoreGive(g_state.mutex);
    }

    JsonDocument doc;
    doc["t"] = "stat";
    doc["vbat"] = roundf(vbat * 100.0f) / 100.0f;
    doc["mode"] = robot_mode_str(mode);
    doc["head"] = head;
    doc["lift"] = lift;
    doc["fw"] = FW_VERSION;
    doc["target"] = FW_TARGET;
    serializeJson(doc, Serial1);
    Serial1.write('\n');
}

} // namespace

void handle_usb_bench_line(const char* line) {
    if (!line || line[0] == '\0') return;
    if (line[0] == '{') {
        handle_command_line(line);
        return;
    }
    if (strcmp(line, "tk57") == 0) {
        Serial.printf("TK57 raw=%u (threshold=%u)\n", sensor_read_tk57_raw(), TK57_ANALOG_THRESHOLD);
        return;
    }
    if (strcmp(line, "chirp") == 0) {
        feedback_chirp(EyeMood::HAPPY);
        return;
    }
    if (strcmp(line, "purr") == 0) {
        feedback_purr(500);
        return;
    }
    if (strcmp(line, "cyan") == 0)   { eyes_set_color(0x00E5FF); Serial.println("Color -> cyan"); return; }
    if (strcmp(line, "green") == 0)  { eyes_set_color(0x00FF66); Serial.println("Color -> green"); return; }
    if (strcmp(line, "amber") == 0)  { eyes_set_color(0xFFB300); Serial.println("Color -> amber"); return; }
    if (strcmp(line, "purple") == 0) { eyes_set_color(0xC060FF); Serial.println("Color -> purple"); return; }
    EyeMood mood = parse_eye_mood(line);
    eyes_set_mood(mood, 3000);
    feedback_chirp(mood);
    Serial.printf("Mood -> %s\n", line);
}

void uart_link_init() {
    Serial1.setRxBufferSize(1024);
    Serial1.begin(UART1_BAUD, SERIAL_8N1, PIN_UART1_RX, PIN_UART1_TX);
}

void task_uart(void* param) {
    (void)param;
    uint32_t last_stat_ms = 0;

    for (;;) {
        size_t budget = 1024;
        while (budget-- > 0 && Serial1.available() > 0) {
            int c = Serial1.read();
            if (c < 0) break;
            if (c == '\n') {
                if (!rx_overflow && rx_len > 0) {
                    rx_line[rx_len] = '\0';
                    handle_command_line(rx_line);
                }
                rx_len = 0;
                rx_overflow = false;
            } else if (c != '\r' && !rx_overflow) {
                if (rx_len < sizeof(rx_line) - 1) {
                    rx_line[rx_len++] = static_cast<char>(c);
                } else {
                    rx_len = 0;
                    rx_overflow = true;
                }
            }
        }

        size_t usb_budget = 256;
        while (usb_budget-- > 0 && Serial.available() > 0) {
            int c = Serial.read();
            if (c < 0) break;
            if (c == '\n') {
                if (!usb_overflow && usb_len > 0) {
                    usb_line[usb_len] = '\0';
                    handle_usb_bench_line(usb_line);
                }
                usb_len = 0;
                usb_overflow = false;
            } else if (c != '\r' && !usb_overflow) {
                if (usb_len < sizeof(usb_line) - 1) {
                    usb_line[usb_len++] = static_cast<char>(c);
                } else {
                    usb_len = 0;
                    usb_overflow = true;
                }
            }
        }

        // Check heartbeat timeout -> drop back to OFFLINE_PET
        uint32_t now = millis();
        if (xSemaphoreTake(g_state.mutex, pdMS_TO_TICKS(5)) == pdTRUE) {
            if (!g_state.safety_override &&
                g_state.mode == RobotMode::ONLINE_AGENT &&
                (now - g_state.last_net_hb_ms > HEARTBEAT_TIMEOUT_MS)) {
                g_state.net_online = false;
                g_state.mode = RobotMode::OFFLINE_PET;
            }
            xSemaphoreGive(g_state.mutex);
        }

        // Drain queued hardware events
        RobotEvent evt;
        while (g_state.event_queue != nullptr &&
               xQueueReceive(g_state.event_queue, &evt, 0) == pdTRUE) {
            send_event_packet(evt);
            if (evt.type == EventType::PETTED) {
                eyes_set_mood(EyeMood::HAPPY, 2000);
            }
        }

        // Emit 1 Hz status heartbeat (paused during active UART OTA)
        uart_ota_tick();
        if (!uart_ota_is_active() && (now - last_stat_ms >= STAT_INTERVAL_MS)) {
            last_stat_ms = now;
            send_stat_heartbeat();
        }

        vTaskDelay(pdMS_TO_TICKS(5));
    }
}
