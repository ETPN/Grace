#pragma once

#include "local_eyes.h"
#include <Arduino.h>
#include <ArduinoJson.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

extern SemaphoreHandle_t g_uart1_tx_mutex;
extern uint32_t g_uart1_seq;
uint32_t uart_next_seq();

inline void uart_bridge_init(uint32_t baud, int rx_pin, int tx_pin) {
    if (g_uart1_tx_mutex == nullptr) {
        g_uart1_tx_mutex = xSemaphoreCreateMutex();
    }
    Serial1.setRxBufferSize(1024);
    Serial1.begin(baud, SERIAL_8N1, rx_pin, tx_pin);
}

inline void uart_send_json_line(const char* line, size_t len) {
    if (!line || len == 0) return;
    local_eyes_handle_json(line, len);
    if (g_uart1_tx_mutex && xSemaphoreTake(g_uart1_tx_mutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        Serial1.write(reinterpret_cast<const uint8_t*>(line), len);
        if (line[len - 1] != '\n') {
            Serial1.write('\n');
        }
        xSemaphoreGive(g_uart1_tx_mutex);
    }
}

inline void uart_send_emote(const char* mood, uint32_t ms = 3000) {
    JsonDocument doc;
    doc["t"] = "cmd";
    doc["seq"] = uart_next_seq();
    doc["op"] = "emote";
    doc["val"] = mood ? mood : "neutral";
    if (ms >= 500) {
        doc["ms"] = (ms > 5000U) ? 5000U : ms;
    }

    char buf[160];
    size_t n = serializeJson(doc, buf, sizeof(buf));
    uart_send_json_line(buf, n);
}

inline void uart_send_color(const char* hex) {
    if (!hex || strlen(hex) < 6) return;
    JsonDocument doc;
    doc["t"] = "cmd";
    doc["seq"] = uart_next_seq();
    doc["op"] = "color";
    doc["hex"] = hex;

    char buf[128];
    size_t n = serializeJson(doc, buf, sizeof(buf));
    uart_send_json_line(buf, n);
}

inline void uart_send_say(const char* text, uint32_t ms = 0) {
    if (!text || text[0] == '\0') return;
    char clipped[481];
    size_t i = 0;
    for (; i < 480 && text[i] != '\0'; ++i) {
        unsigned char uc = static_cast<unsigned char>(text[i]);
        clipped[i] = (uc < 0x20U) ? ' ' : static_cast<char>(uc);
    }
    clipped[i] = '\0';

    JsonDocument doc;
    doc["t"] = "cmd";
    doc["seq"] = uart_next_seq();
    doc["op"] = "say";
    doc["text"] = clipped;
    if (ms > 30000U) ms = 30000U;
    if (ms >= 1000U) doc["ms"] = ms;

    char buf[1088];
    size_t n = serializeJson(doc, buf, sizeof(buf));
    uart_send_json_line(buf, n);
}

inline void uart_send_net_status(bool online) {
    JsonDocument doc;
    doc["t"] = "cmd";
    doc["seq"] = uart_next_seq();
    doc["op"] = "net";
    doc["online"] = online;

    char buf[128];
    size_t n = serializeJson(doc, buf, sizeof(buf));
    uart_send_json_line(buf, n);
}
