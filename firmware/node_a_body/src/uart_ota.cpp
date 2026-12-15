#include "uart_ota.h"
#include "eyes_lvgl.h"
#include "motion_safety.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <Update.h>
#include <mbedtls/base64.h>
#include <mbedtls/sha256.h>
#include <ctype.h>
#include <string.h>

namespace {

constexpr uint32_t OTA_IDLE_TIMEOUT_MS = 15000U;

volatile bool g_ota_active = false;
uint32_t g_expected_size = 0;
uint32_t g_received_bytes = 0;
int32_t g_expected_idx = 0;
int g_last_pct_shown = -1;
uint32_t g_last_activity_ms = 0;
char g_expected_sha256[65] = {0};
mbedtls_sha256_context g_sha_ctx;
bool g_sha_initialized = false;

void send_ota_ack(bool ok, int32_t idx, const char* msg = nullptr) {
    JsonDocument doc;
    doc["t"] = "ota";
    doc["ok"] = ok;
    doc["idx"] = idx;
    if (msg && msg[0] != '\0') {
        doc["msg"] = msg;
    }
    serializeJson(doc, Serial1);
    Serial1.write('\n');
    Serial1.flush();
}

void cleanup_ota() {
    if (g_ota_active) {
        Update.abort();
        g_ota_active = false;
    }
    if (g_sha_initialized) {
        mbedtls_sha256_free(&g_sha_ctx);
        g_sha_initialized = false;
    }
    g_expected_size = 0;
    g_received_bytes = 0;
    g_expected_idx = 0;
    g_last_pct_shown = -1;
    g_expected_sha256[0] = '\0';
}

bool is_valid_sha256_hex(const char* s) {
    if (!s || strlen(s) != 64) return false;
    for (int i = 0; i < 64; ++i) {
        if (!isxdigit(static_cast<unsigned char>(s[i]))) return false;
    }
    return true;
}

} // namespace

bool uart_ota_is_active() {
    return g_ota_active;
}

void uart_ota_handle_begin(uint32_t size, const char* sha256_hex) {
    g_ota_active = true;
    motion_stop();
    if (g_sha_initialized) {
        mbedtls_sha256_free(&g_sha_ctx);
        g_sha_initialized = false;
    }
    Update.abort();
    g_expected_size = 0;
    g_received_bytes = 0;
    g_expected_idx = 0;
    g_last_pct_shown = -1;
    g_expected_sha256[0] = '\0';

    if (size == 0 || !is_valid_sha256_hex(sha256_hex)) {
        g_ota_active = false;
        send_ota_ack(false, -1, "invalid begin args");
        return;
    }

    if (!Update.begin(size, U_FLASH)) {
        g_ota_active = false;
        send_ota_ack(false, -1, "Update.begin failed");
        return;
    }

    mbedtls_sha256_init(&g_sha_ctx);
    mbedtls_sha256_starts(&g_sha_ctx, 0);
    g_sha_initialized = true;

    g_expected_size = size;
    g_received_bytes = 0;
    g_expected_idx = 0;
    g_last_pct_shown = -1;
    g_last_activity_ms = millis();
    for (int i = 0; i < 64; ++i) {
        g_expected_sha256[i] = static_cast<char>(tolower(static_cast<unsigned char>(sha256_hex[i])));
    }
    g_expected_sha256[64] = '\0';

    eyes_show_text("Updating A: 0%", 0);
    send_ota_ack(true, -1, "ready");
}

void uart_ota_handle_chunk(int32_t idx, const char* b64_data) {
    if (!g_ota_active) {
        send_ota_ack(false, idx, "not active");
        return;
    }
    g_last_activity_ms = millis();

    // Idempotent ACK if Node B retried the previous chunk after a dropped ACK
    if (idx == g_expected_idx - 1 && idx >= 0) {
        send_ota_ack(true, idx, "dup");
        return;
    }
    if (idx != g_expected_idx) {
        send_ota_ack(false, idx, "seq mismatch");
        return;
    }
    if (!b64_data || b64_data[0] == '\0') {
        send_ota_ack(false, idx, "empty chunk");
        return;
    }

    uint8_t raw[400];
    size_t out_len = 0;
    int dec_rc = mbedtls_base64_decode(
        raw, sizeof(raw), &out_len,
        reinterpret_cast<const unsigned char*>(b64_data),
        strlen(b64_data));
    if (dec_rc != 0 || out_len == 0) {
        send_ota_ack(false, idx, "b64 decode failed");
        return;
    }

    if (g_received_bytes + out_len > g_expected_size) {
        cleanup_ota();
        send_ota_ack(false, idx, "size overflow");
        return;
    }

    size_t written = Update.write(raw, out_len);
    if (written != out_len) {
        cleanup_ota();
        send_ota_ack(false, idx, "flash write failed");
        return;
    }

    mbedtls_sha256_update(&g_sha_ctx, raw, out_len);
    g_received_bytes += static_cast<uint32_t>(out_len);
    g_expected_idx++;

    int pct = static_cast<int>((static_cast<uint64_t>(g_received_bytes) * 100ULL) / g_expected_size);
    if (pct >= g_last_pct_shown + 10 || pct == 100) {
        g_last_pct_shown = pct;
        char msg[32];
        snprintf(msg, sizeof(msg), "Updating A: %d%%", pct);
        eyes_show_text(msg, 0);
    }

    send_ota_ack(true, idx);
}

void uart_ota_handle_end() {
    if (!g_ota_active) {
        send_ota_ack(false, -2, "not active");
        return;
    }
    if (g_received_bytes != g_expected_size) {
        cleanup_ota();
        eyes_show_text("OTA incomplete", 3000);
        send_ota_ack(false, -2, "size mismatch");
        return;
    }

    uint8_t digest[32];
    mbedtls_sha256_finish(&g_sha_ctx, digest);
    mbedtls_sha256_free(&g_sha_ctx);
    g_sha_initialized = false;

    char actual_hex[65];
    static const char kHex[] = "0123456789abcdef";
    for (int i = 0; i < 32; ++i) {
        actual_hex[i * 2]     = kHex[(digest[i] >> 4) & 0x0F];
        actual_hex[i * 2 + 1] = kHex[digest[i] & 0x0F];
    }
    actual_hex[64] = '\0';

    if (strcmp(actual_hex, g_expected_sha256) != 0) {
        Update.abort();
        g_ota_active = false;
        eyes_show_text("OTA hash error", 3000);
        send_ota_ack(false, -2, "sha256 mismatch");
        return;
    }

    if (!Update.end(true)) {
        cleanup_ota();
        eyes_show_text("OTA commit failed", 3000);
        send_ota_ack(false, -2, "Update.end failed");
        return;
    }

    eyes_show_text("Updated! Rebooting...", 0);
    send_ota_ack(true, -2, "rebooting");
    delay(250);
    ESP.restart();
}

void uart_ota_handle_abort() {
    cleanup_ota();
    eyes_show_text("OTA cancelled", 2000);
    send_ota_ack(true, -3, "aborted");
}

void uart_ota_tick() {
    if (g_ota_active && (millis() - g_last_activity_ms > OTA_IDLE_TIMEOUT_MS)) {
        cleanup_ota();
        eyes_show_text("OTA timeout", 2500);
    }
}
