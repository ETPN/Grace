#include "grace_voice.h"
#include "grace_tls.h"
#include "audio_i2s.h"
#include "config.h"
#include "direct_ai.h"
#include "setup_portal.h"
#include "uart_bridge.h"
#include "ws_client.h"

#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <math.h>
#include <mbedtls/base64.h>

namespace {

constexpr const char* VOX_NS = "grace_vox";
constexpr size_t WAV_HEADER_BYTES = 44;
constexpr size_t MAX_REC_SAMPLES = 96000; // 6.0s @ 16 kHz

enum class VoiceState : uint8_t {
    IDLE = 0,
    STARTING = 1,
    LISTENING = 2,
    PROCESSING = 3
};

portMUX_TYPE vox_mux = portMUX_INITIALIZER_UNLOCKED;
VoiceState voice_state = VoiceState::IDLE;
uint8_t* wav_buf = nullptr;
size_t rec_samples = 0;
uint32_t silence_chunks = 0;
uint8_t vad_hits = 0;
bool speech_seen = false;
bool pending_start_chime = false;
uint32_t last_turn_ms = 0;
uint32_t vad_ignore_until_ms = 0;
bool vad_cooldown_active = false;
TaskHandle_t voice_worker_task = nullptr;

bool hybrid_enabled = true;
bool tts_enabled = true;
bool vad_enabled = false;
bool initialized = false;

bool audio_hw_available() {
#if !defined(AUDIO_ENABLED) || AUDIO_ENABLED
    return audio_i2s_is_ready();
#else
    return false;
#endif
}

void write_wav_header(uint8_t* dst, uint32_t pcm_bytes) {
    const uint32_t total_size = pcm_bytes + 36U;
    const uint32_t sample_rate = MIC_SAMPLE_RATE;
    const uint32_t byte_rate = sample_rate * 2U;
    memcpy(dst + 0, "RIFF", 4);
    dst[4] = total_size & 0xFF;
    dst[5] = (total_size >> 8) & 0xFF;
    dst[6] = (total_size >> 16) & 0xFF;
    dst[7] = (total_size >> 24) & 0xFF;
    memcpy(dst + 8, "WAVEfmt ", 8);
    dst[16] = 16; dst[17] = 0; dst[18] = 0; dst[19] = 0;
    dst[20] = 1;  dst[21] = 0; // PCM
    dst[22] = 1;  dst[23] = 0; // mono
    dst[24] = sample_rate & 0xFF;
    dst[25] = (sample_rate >> 8) & 0xFF;
    dst[26] = (sample_rate >> 16) & 0xFF;
    dst[27] = (sample_rate >> 24) & 0xFF;
    dst[28] = byte_rate & 0xFF;
    dst[29] = (byte_rate >> 8) & 0xFF;
    dst[30] = (byte_rate >> 16) & 0xFF;
    dst[31] = (byte_rate >> 24) & 0xFF;
    dst[32] = 2; dst[33] = 0; // block align
    dst[34] = 16; dst[35] = 0; // bits per sample
    memcpy(dst + 36, "data", 4);
    dst[40] = pcm_bytes & 0xFF;
    dst[41] = (pcm_bytes >> 8) & 0xFF;
    dst[42] = (pcm_bytes >> 16) & 0xFF;
    dst[43] = (pcm_bytes >> 24) & 0xFF;
}

uint32_t chunk_rms(const int16_t* samples, size_t count) {
    if (!samples || count == 0) return 0;
    uint64_t sum_sq = 0;
    for (size_t i = 0; i < count; ++i) {
        int32_t v = samples[i];
        sum_sq += static_cast<uint64_t>(v * v);
    }
    return static_cast<uint32_t>(sqrtf(static_cast<float>(sum_sq) / static_cast<float>(count)));
}

class PcmStreamSink : public Stream {
public:
    int available() override { return 0; }
    int read() override { return -1; }
    int peek() override { return -1; }
    void flush() override {}
    size_t write(uint8_t b) override {
        return write(&b, 1);
    }
    size_t write(const uint8_t* data, size_t len) override {
        if (!data || len == 0) return 0;
        size_t i = 0;
        if (has_carry_) {
            uint8_t pair[2] = {carry_, data[0]};
            audio_write_speaker_all(pair, 2);
            has_carry_ = false;
            i = 1;
        }
        size_t rem = len - i;
        size_t even = rem & ~static_cast<size_t>(1);
        if (even > 0) {
            audio_write_speaker_all(data + i, even);
        }
        if (rem & 1U) {
            carry_ = data[len - 1];
            has_carry_ = true;
        }
        return len;
    }
private:
    uint8_t carry_ = 0;
    bool has_carry_ = false;
};

bool speak_openai_tts(const DeviceConfig& cfg, const String& text) {
    String base = cfg.ai_base_url;
    while (base.endsWith("/")) base.remove(base.length() - 1);
    String url = base + "/audio/speech";

    JsonDocument req;
    req["model"] = "gpt-4o-mini-tts";
    req["voice"] = "nova";
    req["input"] = text;
    req["response_format"] = "pcm";
    String body;
    serializeJson(req, body);

    WiFiClient plain_client;
    WiFiClientSecure sec_client;
    HTTPClient http;
    http.setTimeout(20000);
    bool begun = false;
    if (url.startsWith("https://")) {
        sec_client.setCACert(kGraceRootCAs);
        begun = http.begin(sec_client, url);
    } else {
        begun = http.begin(plain_client, url);
    }
    if (!begun) return false;
    http.addHeader("Content-Type", "application/json");
    http.addHeader("Authorization", "Bearer " + cfg.ai_api_key);
    int code = http.POST(body);
    if (code < 200 || code >= 300) {
        http.end();
        return false;
    }

    PcmStreamSink sink;
    int written = http.writeToStream(&sink);
    http.end();
    return written >= 0;
}

bool speak_gemini_tts(const DeviceConfig& cfg, const String& text) {
    String url = "https://generativelanguage.googleapis.com/v1beta/models/gemini-2.5-flash-preview-tts:generateContent?key=" + cfg.ai_api_key;

    JsonDocument req;
    JsonArray contents = req["contents"].to<JsonArray>();
    JsonObject c0 = contents.add<JsonObject>();
    JsonArray parts = c0["parts"].to<JsonArray>();
    JsonObject p0 = parts.add<JsonObject>();
    p0["text"] = text;

    JsonObject gcfg = req["generationConfig"].to<JsonObject>();
    JsonArray mods = gcfg["responseModalities"].to<JsonArray>();
    mods.add("AUDIO");
    JsonObject scfg = gcfg["speechConfig"]["voiceConfig"]["prebuiltVoiceConfig"].to<JsonObject>();
    scfg["voiceName"] = "Aoede";

    String body;
    serializeJson(req, body);

    WiFiClientSecure client;
    client.setCACert(kGraceRootCAs);
    HTTPClient http;
    http.setTimeout(25000);
    if (!http.begin(client, url)) return false;
    http.addHeader("Content-Type", "application/json");
    int code = http.POST(body);
    if (code < 200 || code >= 300) {
        http.end();
        return false;
    }

    String resp = http.getString();
    http.end();

    JsonDocument doc;
    if (deserializeJson(doc, resp) != DeserializationError::Ok) return false;
    const char* b64 = doc["candidates"][0]["content"]["parts"][0]["inlineData"]["data"] | "";
    if (!b64[0]) return false;

    const size_t b64_len = strlen(b64);
    const size_t max_pcm = (b64_len * 3U) / 4U + 8U;
    uint8_t* pcm_buf = static_cast<uint8_t*>(ps_malloc(max_pcm));
    if (!pcm_buf) pcm_buf = static_cast<uint8_t*>(malloc(max_pcm));
    if (!pcm_buf) return false;

    size_t out_len = 0;
    int rc = mbedtls_base64_decode(pcm_buf, max_pcm, &out_len, reinterpret_cast<const unsigned char*>(b64), b64_len);
    if (rc == 0 && out_len > 0) {
        audio_write_speaker_all(pcm_buf, out_len & ~static_cast<size_t>(1));
    }
    free(pcm_buf);
    return rc == 0 && out_len > 0;
}

}  // namespace

void grace_voice_init() {
    if (initialized) return;
    initialized = true;

    Preferences prefs;
    if (prefs.begin(VOX_NS, true)) {
        hybrid_enabled = prefs.getBool("hyb", true);
        tts_enabled = prefs.getBool("tts", true);
        vad_enabled = prefs.getBool("vad", false);
        prefs.end();
    }

#if !defined(AUDIO_ENABLED) || AUDIO_ENABLED
    if (!wav_buf) {
        const size_t total_bytes = WAV_HEADER_BYTES + MAX_REC_SAMPLES * sizeof(int16_t);
        wav_buf = static_cast<uint8_t*>(ps_malloc(total_bytes));
        if (!wav_buf) wav_buf = static_cast<uint8_t*>(malloc(total_bytes));
    }
    if (!voice_worker_task) {
        xTaskCreatePinnedToCore(
            [](void*) {
                for (;;) {
                    if (ws_client_is_connected()) {
                        portENTER_CRITICAL(&vox_mux);
                        if (voice_state == VoiceState::STARTING || voice_state == VoiceState::LISTENING) {
                            voice_state = VoiceState::IDLE;
                            rec_samples = 0;
                            silence_chunks = 0;
                            vad_hits = 0;
                            pending_start_chime = false;
                        }
                        portEXIT_CRITICAL(&vox_mux);
                    }

                    bool do_start_chime = false;
                    bool do_process = false;
                    size_t samples_snap = 0;

                    portENTER_CRITICAL(&vox_mux);
                    if (voice_state == VoiceState::STARTING && pending_start_chime) {
                        pending_start_chime = false;
                        do_start_chime = true;
                    } else if (voice_state == VoiceState::PROCESSING) {
                        do_process = true;
                        samples_snap = rec_samples;
                    }
                    portEXIT_CRITICAL(&vox_mux);

                    if (do_start_chime) {
                        audio_play_chime(true);
                        vTaskDelay(pdMS_TO_TICKS(180));
                        const bool ws_up = ws_client_is_connected();
                        portENTER_CRITICAL(&vox_mux);
                        if (voice_state == VoiceState::STARTING) {
                            voice_state = ws_up ? VoiceState::IDLE : VoiceState::LISTENING;
                        }
                        portEXIT_CRITICAL(&vox_mux);
                    } else if (do_process) {
                        audio_play_chime(false);
                        uint32_t t0 = millis();
                        const uint32_t pcm_bytes = static_cast<uint32_t>(samples_snap * sizeof(int16_t));
                        if (wav_buf && pcm_bytes > 0) {
                            write_wav_header(wav_buf, pcm_bytes);
                            String reply = direct_ai_prompt_audio(wav_buf, WAV_HEADER_BYTES + pcm_bytes);
                            if (tts_enabled && audio_hw_available() && !ws_client_is_connected() &&
                                reply.length() > 0 && !reply.startsWith("Sorry,")) {
                                grace_voice_speak(reply);
                            }
                        }
                        last_turn_ms = millis() - t0;

                        portENTER_CRITICAL(&vox_mux);
                        voice_state = VoiceState::IDLE;
                        rec_samples = 0;
                        silence_chunks = 0;
                        vad_hits = 0;
                        vad_ignore_until_ms = millis() + 350U;
                        vad_cooldown_active = true;
                        portEXIT_CRITICAL(&vox_mux);
                    } else {
                        vTaskDelay(pdMS_TO_TICKS(20));
                    }
                }
            },
            "task_voice",
            16384,
            nullptr,
            1,
            &voice_worker_task,
            0);
    }
#endif
}

bool grace_voice_is_busy() {
    portENTER_CRITICAL(&vox_mux);
    bool busy = (voice_state != VoiceState::IDLE);
    portEXIT_CRITICAL(&vox_mux);
    return busy;
}

bool grace_voice_is_hybrid_ready() {
    if (ws_client_is_connected()) return false;
    if (WiFi.status() != WL_CONNECTED || !setup_portal_has_api_key()) return false;
    return setup_portal_is_direct_mode() || hybrid_enabled;
}

bool grace_voice_trigger_listen() {
    if (!initialized) grace_voice_init();
    if (!grace_voice_is_hybrid_ready() || !audio_hw_available() || !wav_buf) {
        return false;
    }

    bool started = false;
    portENTER_CRITICAL(&vox_mux);
    if (voice_state == VoiceState::IDLE) {
        voice_state = VoiceState::STARTING;
        rec_samples = 0;
        silence_chunks = 0;
        vad_hits = 0;
        speech_seen = false;
        pending_start_chime = true;
        started = true;
    }
    portEXIT_CRITICAL(&vox_mux);

    if (started) {
        uart_send_emote("listening", 5000);
        uart_send_say("Listening...", 0);
    }
    return started;
}

void grace_voice_feed_pcm(const int16_t* samples, size_t count) {
    if (!samples || count == 0 || !wav_buf) return;
    if (ws_client_is_connected()) return;

    uint32_t rms = chunk_rms(samples, count);
    bool just_triggered_vad = false;
    const bool is_direct = setup_portal_is_direct_mode();
    const bool net_and_key_ready = (WiFi.status() == WL_CONNECTED) &&
                                   setup_portal_has_api_key();

    const uint32_t now_ms = millis();
    portENTER_CRITICAL(&vox_mux);
    if (voice_state == VoiceState::IDLE) {
        if (vad_cooldown_active && static_cast<int32_t>(now_ms - vad_ignore_until_ms) >= 0) {
            vad_cooldown_active = false;
        }
        if (vad_enabled && (hybrid_enabled || is_direct) && net_and_key_ready &&
            !vad_cooldown_active) {
            if (rms > 1400U) {
                vad_hits++;
                if (vad_hits >= 3) {
                    voice_state = VoiceState::STARTING;
                    rec_samples = 0;
                    silence_chunks = 0;
                    vad_hits = 0;
                    speech_seen = false;
                    pending_start_chime = true;
                    just_triggered_vad = true;
                }
            } else {
                vad_hits = 0;
            }
        } else {
            vad_hits = 0;
        }
    }

    if (voice_state == VoiceState::LISTENING) {
        size_t copy_n = count;
        if (rec_samples + copy_n > MAX_REC_SAMPLES) {
            copy_n = MAX_REC_SAMPLES - rec_samples;
        }
        if (copy_n > 0) {
            int16_t* pcm_dst = reinterpret_cast<int16_t*>(wav_buf + WAV_HEADER_BYTES);
            memcpy(pcm_dst + rec_samples, samples, copy_n * sizeof(int16_t));
            rec_samples += copy_n;
        }

        if (rms > 700U) {
            speech_seen = true;
            silence_chunks = 0;
        } else {
            silence_chunks++;
        }

        bool done = (rec_samples >= MAX_REC_SAMPLES);
        if (rec_samples >= 16000U) {
            if (speech_seen && silence_chunks >= 45U) done = true;
            else if (!speech_seen && silence_chunks >= 125U) done = true;
        }
        if (done) {
            voice_state = VoiceState::PROCESSING;
        }
    }
    portEXIT_CRITICAL(&vox_mux);

    if (just_triggered_vad) {
        uart_send_emote("listening", 5000);
        uart_send_say("Listening...", 0);
    }
}

void grace_voice_loop() {
    if (!initialized) grace_voice_init();
}

bool grace_voice_speak(const String& text) {
    if (!audio_hw_available() || text.isEmpty()) return false;
    const DeviceConfig& cfg = setup_portal_config();
    if (WiFi.status() != WL_CONNECTED || cfg.ai_api_key.isEmpty()) return false;

    if (cfg.ai_provider == "openai") {
        return speak_openai_tts(cfg, text);
    }
    if (cfg.ai_provider == "gemini") {
        return speak_gemini_tts(cfg, text);
    }
    return false;
}

void grace_voice_set_config(bool hybrid_en, bool tts_en, bool vad_en) {
    if (!initialized) grace_voice_init();
    hybrid_enabled = hybrid_en;
    tts_enabled = tts_en;
    vad_enabled = vad_en;
    Preferences prefs;
    if (prefs.begin(VOX_NS, false)) {
        prefs.putBool("hyb", hybrid_enabled);
        prefs.putBool("tts", tts_enabled);
        prefs.putBool("vad", vad_enabled);
        prefs.end();
    }
}

String grace_voice_status_json() {
    if (!initialized) grace_voice_init();
    const DeviceConfig& cfg = setup_portal_config();
    String active = "offline";
    if (ws_client_is_connected()) {
        active = "companion";
    } else if (WiFi.status() == WL_CONNECTED && !cfg.ai_api_key.isEmpty() &&
               (cfg.conn_mode == "direct" || hybrid_enabled)) {
        active = "standalone";
    }

    const char* st = "idle";
    portENTER_CRITICAL(&vox_mux);
    if (voice_state == VoiceState::STARTING || voice_state == VoiceState::LISTENING) st = "listening";
    else if (voice_state == VoiceState::PROCESSING) st = "processing";
    portEXIT_CRITICAL(&vox_mux);

    JsonDocument doc;
    doc["audio_hw"] = audio_hw_available();
    doc["hybrid_enabled"] = hybrid_enabled;
    doc["tts_enabled"] = tts_enabled;
    doc["vad_enabled"] = vad_enabled;
    doc["state"] = st;
    doc["active_mode"] = active;
    doc["last_turn_ms"] = last_turn_ms;
    String out;
    serializeJson(doc, out);
    return out;
}
