#include "grace_ota.h"
#include "grace_tls.h"
#include "uart_bridge.h"

#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <Update.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <mbedtls/base64.h>
#include <mbedtls/sha256.h>

#ifndef FW_VERSION
#define FW_VERSION "0.2.5"
#endif
#ifndef FW_TARGET
#define FW_TARGET "esp32s3_node_b"
#endif

namespace {

constexpr const char* kManifestUrl =
    "https://github.com/ETPN/Grace/releases/latest/download/manifest.json";
constexpr uint32_t kNodeAStaleMs = 15000U;
constexpr size_t kUartChunkRawBytes = 384U; // 512 base64 chars -> fits safely in 768B UART RX line
constexpr uint32_t kMaxOtaBinaryBytes = 4U * 1024U * 1024U;

struct OtaAckMsg {
    bool ok;
    int32_t idx;
    char msg[64];
};

bool is_allowed_ota_url(const String& u) {
    return u.startsWith("https://github.com/") ||
           u.startsWith("https://objects.githubusercontent.com/") ||
           u.startsWith("https://release-assets.githubusercontent.com/");
}

struct TargetRelease {
    String url;
    String sha256;
    uint32_t size = 0;
    bool valid() const { return is_allowed_ota_url(url) && sha256.length() == 64 && size > 0; }
};

SemaphoreHandle_t g_ota_mutex = nullptr;
QueueHandle_t g_ota_ack_queue = nullptr;

// Live OTA state (protected by g_ota_mutex)
String g_state = "idle"; // idle | checking | ready | updating_a | updating_b | done | error
String g_message = "Ready";
int g_progress = 0;
bool g_busy = false;

String g_latest_version;
String g_latest_tag;
TargetRelease g_rel_b;
TargetRelease g_rel_a;

bool g_node_a_seen = false;
uint32_t g_node_a_last_ms = 0;
String g_node_a_fw;
String g_node_a_target;

void set_state(const char* st, const String& msg, int pct = -1) {
    if (g_ota_mutex && xSemaphoreTake(g_ota_mutex, pdMS_TO_TICKS(100)) == pdTRUE) {
        g_state = st;
        g_message = msg;
        if (pct >= 0) g_progress = pct;
        xSemaphoreGive(g_ota_mutex);
    }
}

void bytes_to_hex(const uint8_t digest[32], char out[65]) {
    static const char kHex[] = "0123456789abcdef";
    for (int i = 0; i < 32; ++i) {
        out[i * 2]     = kHex[(digest[i] >> 4) & 0x0F];
        out[i * 2 + 1] = kHex[digest[i] & 0x0F];
    }
    out[64] = '\0';
}

bool sha256_matches(const uint8_t* buf, size_t len, const String& expected_hex) {
    uint8_t digest[32];
    mbedtls_sha256_context ctx;
    mbedtls_sha256_init(&ctx);
    mbedtls_sha256_starts(&ctx, 0);
    mbedtls_sha256_update(&ctx, buf, len);
    mbedtls_sha256_finish(&ctx, digest);
    mbedtls_sha256_free(&ctx);

    char actual[65];
    bytes_to_hex(digest, actual);
    String exp = expected_hex;
    exp.toLowerCase();
    return exp.equals(actual);
}

// Returns >0 if a > b, 0 if equal, <0 if a < b (semver x.y.z[-prerelease])
int compare_versions(const String& a, const String& b) {
    int a1 = 0, a2 = 0, a3 = 0;
    int b1 = 0, b2 = 0, b3 = 0;
    const char* sa = a.c_str();
    const char* sb = b.c_str();
    if (sa[0] == 'v' || sa[0] == 'V') sa++;
    if (sb[0] == 'v' || sb[0] == 'V') sb++;
    sscanf(sa, "%d.%d.%d", &a1, &a2, &a3);
    sscanf(sb, "%d.%d.%d", &b1, &b2, &b3);
    if (a1 != b1) return a1 - b1;
    if (a2 != b2) return a2 - b2;
    if (a3 != b3) return a3 - b3;
    const char* pa = strchr(sa, '-');
    const char* pb = strchr(sb, '-');
    if (!pa && !pb) return 0;
    if (!pa && pb) return 1;   // stable > prerelease
    if (pa && !pb) return -1;  // prerelease < stable
    return strcmp(pa + 1, pb + 1);
}

bool node_a_is_attached_locked() {
#if defined(LOCAL_EYES_ENABLED) && LOCAL_EYES_ENABLED
    return false;
#else
    return g_node_a_seen && !g_node_a_target.isEmpty() && (millis() - g_node_a_last_ms <= kNodeAStaleMs);
#endif
}

enum class AckResult : uint8_t { OK = 0, TIMEOUT = 1, NACK = 2 };

AckResult wait_for_uart_ack(int32_t expected_idx, uint32_t timeout_ms, String& err_out) {
    uint32_t start = millis();
    OtaAckMsg ack;
    while (millis() - start < timeout_ms) {
        uint32_t rem = timeout_ms - (millis() - start);
        if (xQueueReceive(g_ota_ack_queue, &ack, pdMS_TO_TICKS(rem > 100 ? 100 : rem)) == pdTRUE) {
            if (ack.idx == expected_idx) {
                if (ack.ok) return AckResult::OK;
                err_out = String("Node A NACK: ") + ack.msg;
                return AckResult::NACK;
            }
        }
    }
    err_out = "Node A ACK timeout";
    return AckResult::TIMEOUT;
}

void send_uart_ota_abort() {
    JsonDocument doc;
    doc["t"] = "cmd";
    doc["seq"] = uart_next_seq();
    doc["op"] = "ota_abort";
    char buf[96];
    size_t n = serializeJson(doc, buf, sizeof(buf));
    uart_send_json_line(buf, n);
}

bool flash_node_a_over_uart(const TargetRelease& rel, String& err_out) {
    if (rel.size == 0 || rel.size > kMaxOtaBinaryBytes) {
        err_out = "Invalid Node A binary size";
        return false;
    }
    set_state("updating_a", "Downloading Node A firmware...", 5);
    uart_send_say("Downloading Node A update...", 0);

    uint8_t* bin_buf = static_cast<uint8_t*>(ps_malloc(rel.size));
    if (!bin_buf) {
        err_out = "PSRAM alloc failed for Node A";
        return false;
    }

    WiFiClientSecure client;
    client.setCACert(kGraceRootCAs);
    HTTPClient http;
    http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
    http.setTimeout(20000);
    if (!http.begin(client, rel.url)) {
        free(bin_buf);
        err_out = "HTTPS begin failed (Node A)";
        return false;
    }

    int code = http.GET();
    if (code != HTTP_CODE_OK) {
        http.end();
        free(bin_buf);
        err_out = String("Node A download HTTP ") + code;
        return false;
    }

    WiFiClient* stream = http.getStreamPtr();
    if (!stream) {
        http.end();
        free(bin_buf);
        err_out = "Null HTTPS stream (Node A)";
        return false;
    }
    size_t got = 0;
    uint32_t last_rx = millis();
    while (got < rel.size && (http.connected() || stream->available())) {
        size_t avail = stream->available();
        if (avail > 0) {
            size_t to_read = rel.size - got;
            if (to_read > avail) to_read = avail;
            if (to_read > 2048) to_read = 2048;
            int n = stream->readBytes(bin_buf + got, to_read);
            if (n > 0) {
                got += static_cast<size_t>(n);
                last_rx = millis();
                int pct = 5 + static_cast<int>((static_cast<uint64_t>(got) * 35ULL) / rel.size);
                set_state("updating_a", "Downloading Node A firmware...", pct);
            }
            vTaskDelay(1);
        } else {
            if (millis() - last_rx > 15000U) break;
            vTaskDelay(pdMS_TO_TICKS(5));
        }
    }
    http.end();

    if (got != rel.size) {
        free(bin_buf);
        err_out = "Node A download truncated";
        return false;
    }

    set_state("updating_a", "Verifying Node A SHA-256...", 42);
    if (!sha256_matches(bin_buf, rel.size, rel.sha256)) {
        free(bin_buf);
        err_out = "Node A SHA-256 mismatch";
        return false;
    }

    // Drain any stale ACKs
    xQueueReset(g_ota_ack_queue);

    // Send ota_begin
    {
        JsonDocument doc;
        doc["t"] = "cmd";
        doc["seq"] = uart_next_seq();
        doc["op"] = "ota_begin";
        doc["size"] = rel.size;
        doc["sha256"] = rel.sha256;
        char line[192];
        size_t n = serializeJson(doc, line, sizeof(line));
        uart_send_json_line(line, n);
    }

    if (wait_for_uart_ack(-1, 10000, err_out) != AckResult::OK) {
        send_uart_ota_abort();
        free(bin_buf);
        return false;
    }

    // Stream chunks over 1 Mbps UART1
    set_state("updating_a", "Flashing Node A over UART...", 45);
    char b64[540];
    char line[700];
    int32_t idx = 0;
    for (size_t off = 0; off < rel.size; off += kUartChunkRawBytes, ++idx) {
        size_t chunk_len = rel.size - off;
        if (chunk_len > kUartChunkRawBytes) chunk_len = kUartChunkRawBytes;

        size_t b64_len = 0;
        if (mbedtls_base64_encode(
                reinterpret_cast<unsigned char*>(b64), sizeof(b64), &b64_len,
                bin_buf + off, chunk_len) != 0) {
            send_uart_ota_abort();
            free(bin_buf);
            err_out = "Base64 encode failed";
            return false;
        }
        b64[b64_len] = '\0';

        JsonDocument doc;
        doc["t"] = "cmd";
        doc["seq"] = uart_next_seq();
        doc["op"] = "ota_chunk";
        doc["idx"] = idx;
        doc["data"] = b64;
        size_t n = serializeJson(doc, line, sizeof(line));

        bool chunk_ok = false;
        for (int attempt = 0; attempt < 3; ++attempt) {
            uart_send_json_line(line, n);
            AckResult res = wait_for_uart_ack(idx, 2000, err_out);
            if (res == AckResult::OK) {
                chunk_ok = true;
                break;
            }
            if (res == AckResult::NACK) {
                break;
            }
        }
        if (!chunk_ok) {
            send_uart_ota_abort();
            free(bin_buf);
            return false;
        }

        if ((idx & 0x0F) == 0 || (off + chunk_len) >= rel.size) {
            int pct = 45 + static_cast<int>((static_cast<uint64_t>(off + chunk_len) * 50ULL) / rel.size);
            set_state("updating_a", "Flashing Node A over UART...", pct);
        }
    }

    free(bin_buf);

    // Send ota_end
    {
        JsonDocument doc;
        doc["t"] = "cmd";
        doc["seq"] = uart_next_seq();
        doc["op"] = "ota_end";
        char end_line[96];
        size_t n = serializeJson(doc, end_line, sizeof(end_line));
        uart_send_json_line(end_line, n);
    }

    if (wait_for_uart_ack(-2, 10000, err_out) != AckResult::OK) {
        return false;
    }

    set_state("updating_a", "Node A updated! Rebooting...", 100);
    vTaskDelay(pdMS_TO_TICKS(1500));
    return true;
}

bool flash_node_b_https(const TargetRelease& rel, String& err_out) {
    if (rel.size == 0 || rel.size > kMaxOtaBinaryBytes) {
        err_out = "Invalid Node B binary size";
        return false;
    }
    set_state("updating_b", "Downloading Node B firmware...", 5);
    uart_send_say("Updating Grace firmware...", 0);

    WiFiClientSecure client;
    client.setCACert(kGraceRootCAs);
    HTTPClient http;
    http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
    http.setTimeout(20000);
    if (!http.begin(client, rel.url)) {
        err_out = "HTTPS begin failed (Node B)";
        return false;
    }

    int code = http.GET();
    if (code != HTTP_CODE_OK) {
        http.end();
        err_out = String("Node B download HTTP ") + code;
        return false;
    }

    if (!Update.begin(rel.size, U_FLASH)) {
        http.end();
        err_out = String("Update.begin: ") + Update.errorString();
        return false;
    }

    mbedtls_sha256_context sha;
    mbedtls_sha256_init(&sha);
    mbedtls_sha256_starts(&sha, 0);

    WiFiClient* stream = http.getStreamPtr();
    if (!stream) {
        Update.abort();
        mbedtls_sha256_free(&sha);
        http.end();
        err_out = "Null HTTPS stream (Node B)";
        return false;
    }
    static constexpr size_t kBufSize = 2048;
    uint8_t* buf = static_cast<uint8_t*>(malloc(kBufSize));
    if (!buf) {
        Update.abort();
        mbedtls_sha256_free(&sha);
        http.end();
        err_out = "OOM allocating OTA buffer";
        return false;
    }
    size_t got = 0;
    uint32_t last_rx = millis();
    int last_pct = -1;

    while (got < rel.size && (http.connected() || stream->available())) {
        size_t avail = stream->available();
        if (avail > 0) {
            size_t to_read = rel.size - got;
            if (to_read > avail) to_read = avail;
            if (to_read > kBufSize) to_read = kBufSize;
            int n = stream->readBytes(buf, to_read);
            if (n > 0) {
                if (Update.write(buf, static_cast<size_t>(n)) != static_cast<size_t>(n)) {
                    err_out = String("Update.write: ") + Update.errorString();
                    Update.abort();
                    free(buf);
                    mbedtls_sha256_free(&sha);
                    http.end();
                    return false;
                }
                mbedtls_sha256_update(&sha, buf, static_cast<size_t>(n));
                got += static_cast<size_t>(n);
                last_rx = millis();
                int pct = static_cast<int>((static_cast<uint64_t>(got) * 100ULL) / rel.size);
                if (pct >= last_pct + 5 || pct == 100) {
                    last_pct = pct;
                    set_state("updating_b", "Flashing Node B...", pct);
                }
            }
            vTaskDelay(1);
        } else {
            if (millis() - last_rx > 15000U) break;
            vTaskDelay(pdMS_TO_TICKS(5));
        }
    }
    free(buf);
    http.end();

    if (got != rel.size) {
        Update.abort();
        mbedtls_sha256_free(&sha);
        err_out = "Node B download truncated";
        return false;
    }

    uint8_t digest[32];
    mbedtls_sha256_finish(&sha, digest);
    mbedtls_sha256_free(&sha);
    char actual[65];
    bytes_to_hex(digest, actual);
    String exp = rel.sha256;
    exp.toLowerCase();
    if (!exp.equals(actual)) {
        Update.abort();
        err_out = "Node B SHA-256 mismatch";
        return false;
    }

    if (!Update.end(true)) {
        err_out = String("Update.end: ") + Update.errorString();
        return false;
    }

    set_state("done", "Update complete! Rebooting...", 100);
    uart_send_emote("happy", 3000);
    uart_send_say("Update complete! Rebooting...", 0);
    vTaskDelay(pdMS_TO_TICKS(800));
    ESP.restart();
    return true;
}

void task_grace_ota_install(void* param) {
    (void)param;
    TargetRelease rel_a, rel_b;
    bool do_a = false, do_b = false;

    if (g_ota_mutex && xSemaphoreTake(g_ota_mutex, pdMS_TO_TICKS(200)) == pdTRUE) {
        bool a_attached = node_a_is_attached_locked();
        do_a = a_attached && g_rel_a.valid() && compare_versions(g_latest_version, g_node_a_fw) > 0;
        do_b = g_rel_b.valid() && compare_versions(g_latest_version, FW_VERSION) > 0;
        rel_a = g_rel_a;
        rel_b = g_rel_b;
        xSemaphoreGive(g_ota_mutex);
    }

    String err;
    if (do_a) {
        if (!flash_node_a_over_uart(rel_a, err)) {
            set_state("error", err, 0);
            uart_send_emote("sad", 3000);
            if (g_ota_mutex && xSemaphoreTake(g_ota_mutex, portMAX_DELAY) == pdTRUE) {
                g_busy = false;
                xSemaphoreGive(g_ota_mutex);
            }
            vTaskDelete(nullptr);
            return;
        }
    }

    if (do_b) {
        if (!flash_node_b_https(rel_b, err)) {
            set_state("error", err, 0);
            uart_send_emote("sad", 3000);
        }
    } else if (do_a) {
        set_state("done", "Node A updated successfully!", 100);
    } else {
        set_state("idle", "Already up to date", 100);
    }

    if (g_ota_mutex && xSemaphoreTake(g_ota_mutex, portMAX_DELAY) == pdTRUE) {
        g_busy = false;
        xSemaphoreGive(g_ota_mutex);
    }
    vTaskDelete(nullptr);
}

} // namespace

void grace_ota_init() {
    if (!g_ota_mutex) {
        g_ota_mutex = xSemaphoreCreateMutex();
    }
    if (!g_ota_ack_queue) {
        g_ota_ack_queue = xQueueCreate(8, sizeof(OtaAckMsg));
    }
}

bool grace_ota_on_uart_line(const char* line) {
    if (!line || line[0] != '{') return false;
    JsonDocument doc;
    if (deserializeJson(doc, line)) return false;

    const char* t = doc["t"] | "";
    if (strcmp(t, "stat") == 0) {
        const char* fw = doc["fw"] | "";
        const char* tgt = doc["target"] | "";
        if (fw[0] != '\0' && tgt[0] != '\0') {
            if (g_ota_mutex && xSemaphoreTake(g_ota_mutex, pdMS_TO_TICKS(10)) == pdTRUE) {
                g_node_a_seen = true;
                g_node_a_last_ms = millis();
                g_node_a_fw = fw;
                g_node_a_target = tgt;
                xSemaphoreGive(g_ota_mutex);
            }
        }
        return false;
    } else if (strcmp(t, "ota") == 0) {
        if (g_ota_ack_queue) {
            OtaAckMsg ack{};
            ack.ok = doc["ok"] | false;
            ack.idx = doc["idx"] | -99;
            const char* m = doc["msg"] | "";
            strncpy(ack.msg, m, sizeof(ack.msg) - 1);
            ack.msg[sizeof(ack.msg) - 1] = '\0';
            xQueueSend(g_ota_ack_queue, &ack, 0);
        }
        return true;
    }
    return false;
}

bool grace_ota_is_busy() {
    bool b = false;
    if (g_ota_mutex && xSemaphoreTake(g_ota_mutex, pdMS_TO_TICKS(20)) == pdTRUE) {
        b = g_busy;
        xSemaphoreGive(g_ota_mutex);
    }
    return b;
}

bool grace_ota_try_begin_manual() {
    if (!g_ota_mutex) g_ota_mutex = xSemaphoreCreateMutex();
    if (!g_ota_mutex || xSemaphoreTake(g_ota_mutex, pdMS_TO_TICKS(100)) != pdTRUE) return false;
    if (g_busy) {
        xSemaphoreGive(g_ota_mutex);
        return false;
    }
    g_busy = true;
    g_state = "updating_b";
    g_message = "Manual OTA upload in progress...";
    g_progress = 0;
    xSemaphoreGive(g_ota_mutex);
    return true;
}

void grace_ota_end_manual() {
    if (g_ota_mutex && xSemaphoreTake(g_ota_mutex, pdMS_TO_TICKS(100)) == pdTRUE) {
        g_busy = false;
        g_state = "idle";
        xSemaphoreGive(g_ota_mutex);
    }
}

bool grace_ota_check_now(String& err_out) {
    if (grace_ota_is_busy()) {
        err_out = "OTA update already in progress";
        return false;
    }
    if (WiFi.status() != WL_CONNECTED) {
        err_out = "Wi-Fi not connected";
        return false;
    }

    set_state("checking", "Checking GitHub Releases...", 0);

    WiFiClientSecure client;
    client.setCACert(kGraceRootCAs);
    HTTPClient http;
    http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
    http.setTimeout(15000);
    if (!http.begin(client, kManifestUrl)) {
        err_out = "Could not connect to GitHub";
        set_state("error", err_out, 0);
        return false;
    }

    int code = http.GET();
    if (code == HTTP_CODE_NOT_FOUND) {
        http.end();
        err_out = "No GitHub releases published yet";
        set_state("idle", err_out, 0);
        return false;
    }
    if (code != HTTP_CODE_OK) {
        http.end();
        err_out = String("GitHub HTTP ") + code;
        set_state("error", err_out, 0);
        return false;
    }

    int mlen = http.getSize();
    if (mlen > 65536) {
        http.end();
        err_out = "manifest.json too large";
        set_state("error", err_out, 0);
        return false;
    }
    WiFiClient* mstream = http.getStreamPtr();
    if (!mstream) {
        http.end();
        err_out = "Null HTTPS stream";
        set_state("error", err_out, 0);
        return false;
    }
    String payload;
    if (mlen > 0) payload.reserve(static_cast<size_t>(mlen) + 1);
    uint8_t mbuf[512];
    uint32_t m_last_rx = millis();
    while ((mlen < 0 || payload.length() < static_cast<size_t>(mlen)) &&
           (http.connected() || mstream->available())) {
        int avail = mstream->available();
        if (avail > 0) {
            size_t to_read = static_cast<size_t>(avail);
            if (to_read > sizeof(mbuf)) to_read = sizeof(mbuf);
            int n = mstream->readBytes(mbuf, to_read);
            if (n > 0) {
                if (payload.length() + static_cast<size_t>(n) > 65536U) {
                    http.end();
                    err_out = "manifest.json too large";
                    set_state("error", err_out, 0);
                    return false;
                }
                payload.concat(reinterpret_cast<const char*>(mbuf), static_cast<unsigned int>(n));
                m_last_rx = millis();
            }
        } else {
            if (!http.connected() || (millis() - m_last_rx > 10000U)) break;
            vTaskDelay(pdMS_TO_TICKS(5));
        }
    }
    http.end();

    JsonDocument doc;
    if (deserializeJson(doc, payload)) {
        err_out = "Invalid manifest.json";
        set_state("error", err_out, 0);
        return false;
    }

    String ver = doc["version"] | "";
    String tag = doc["tag"] | "";
    JsonObject targets = doc["targets"].as<JsonObject>();
    if (ver.isEmpty() || targets.isNull()) {
        err_out = "Manifest missing version/targets";
        set_state("error", err_out, 0);
        return false;
    }

    TargetRelease rel_b, rel_a;
    if (!targets[FW_TARGET].isNull()) {
        rel_b.url = targets[FW_TARGET]["url"] | "";
        rel_b.sha256 = targets[FW_TARGET]["sha256"] | "";
        rel_b.size = targets[FW_TARGET]["size"] | 0U;
    }

    String a_tgt;
    String a_fw;
    bool a_attached = false;
    if (g_ota_mutex && xSemaphoreTake(g_ota_mutex, pdMS_TO_TICKS(100)) == pdTRUE) {
        a_attached = node_a_is_attached_locked();
        a_tgt = g_node_a_target;
        a_fw = g_node_a_fw;
        xSemaphoreGive(g_ota_mutex);
    }
    if (a_attached && !targets[a_tgt].isNull()) {
        rel_a.url = targets[a_tgt]["url"] | "";
        rel_a.sha256 = targets[a_tgt]["sha256"] | "";
        rel_a.size = targets[a_tgt]["size"] | 0U;
    }

    bool avail_b = rel_b.valid() && compare_versions(ver, FW_VERSION) > 0;
    bool avail_a = a_attached && rel_a.valid() && compare_versions(ver, a_fw) > 0;

    if (g_ota_mutex && xSemaphoreTake(g_ota_mutex, pdMS_TO_TICKS(100)) == pdTRUE) {
        g_latest_version = ver;
        g_latest_tag = tag;
        g_rel_b = rel_b;
        g_rel_a = rel_a;
        g_state = (avail_b || avail_a) ? "ready" : "idle";
        g_message = (avail_b || avail_a)
            ? (String("Update available: v") + ver)
            : (String("Up to date (v") + FW_VERSION + ")");
        g_progress = 0;
        xSemaphoreGive(g_ota_mutex);
    }
    return true;
}

bool grace_ota_start_install(String& err_out) {
    if (WiFi.status() != WL_CONNECTED) {
        err_out = "Wi-Fi not connected";
        return false;
    }
    if (!g_ota_mutex || xSemaphoreTake(g_ota_mutex, pdMS_TO_TICKS(100)) != pdTRUE) {
        err_out = "OTA busy";
        return false;
    }
    if (g_busy) {
        xSemaphoreGive(g_ota_mutex);
        err_out = "OTA update already running";
        return false;
    }
    bool a_attached = node_a_is_attached_locked();
    bool do_a = a_attached && g_rel_a.valid() && compare_versions(g_latest_version, g_node_a_fw) > 0;
    bool do_b = g_rel_b.valid() && compare_versions(g_latest_version, FW_VERSION) > 0;
    if (!do_a && !do_b) {
        xSemaphoreGive(g_ota_mutex);
        err_out = "No update available (check GitHub first)";
        return false;
    }
    g_busy = true;
    g_state = do_a ? "updating_a" : "updating_b";
    g_message = "Starting update...";
    g_progress = 0;
    xSemaphoreGive(g_ota_mutex);

    BaseType_t rc = xTaskCreatePinnedToCore(
        task_grace_ota_install, "task_grace_ota", 12288, nullptr, 2, nullptr, 0);
    if (rc != pdPASS) {
        if (xSemaphoreTake(g_ota_mutex, pdMS_TO_TICKS(100)) == pdTRUE) {
            g_busy = false;
            g_state = "error";
            g_message = "Failed to start OTA task";
            xSemaphoreGive(g_ota_mutex);
        }
        err_out = "Failed to start OTA task";
        return false;
    }
    return true;
}

String grace_ota_status_json() {
    JsonDocument doc;
    doc["fw_version"] = FW_VERSION;
    doc["fw_target"] = FW_TARGET;
    doc["repo"] = "ETPN/Grace";

    if (g_ota_mutex && xSemaphoreTake(g_ota_mutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        bool a_attached = node_a_is_attached_locked();
        bool avail_b = g_rel_b.valid() && compare_versions(g_latest_version, FW_VERSION) > 0;
        bool avail_a = a_attached && g_rel_a.valid() && compare_versions(g_latest_version, g_node_a_fw) > 0;

        doc["state"] = g_state;
        doc["message"] = g_message;
        doc["progress"] = g_progress;
        doc["busy"] = g_busy;
        doc["latest_version"] = g_latest_version;
        doc["latest_tag"] = g_latest_tag;
        doc["update_available"] = (avail_b || avail_a);
        doc["node_b_update"] = avail_b;
        doc["node_a_attached"] = a_attached;
        doc["node_a_fw"] = a_attached ? g_node_a_fw : "";
        doc["node_a_target"] = a_attached ? g_node_a_target : "";
        doc["node_a_update"] = avail_a;
        xSemaphoreGive(g_ota_mutex);
    }

    String out;
    serializeJson(doc, out);
    return out;
}
