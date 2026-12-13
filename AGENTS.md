# AGENTS.md — Grace Dual-ESP32 Desktop Robot

## Architecture
- **Node A (`firmware/node_a_body`)**: Option 1 default is **AITRIP ESP-WROOM-32** (30-pin Classic ESP32, `esp32_wroom_node_a`); also supports **ESP32-S3 N16R8** (`esp32s3_node_a`). Runs on 1S 3.7V LiPo + 5V UPS/boost + 3.3V buck (`MOBILITY_ENABLED=0` for Phase 1 Face & Connectivity + `8x WS2812B` mood strip on `GPIO 19`/`38` + TinkerBlock `TK43`/`TK57`/`TK37`/`TK30`, `1` for Phase 2 TT motors + `TB6612FNG`). Real-time reflexes, LVGL 60 FPS eyes (`GC9A01` 1.28" 240x240 round IPS), `MPU-6050` IMU, `LM393` cliff sensors (active-HIGH when `CLIFF_DIGITAL_ACTIVE_HIGH=1`), touch, battery ADC. **Wi-Fi MUST remain disabled.**
- **Node B (`firmware/node_b_comms`)**: Lonely Binary **ESP32-S3 N16R8**. Also provides first-class **Single-ESP32 All-in-One** builds (`esp32s3_all_in_one` for 240x240 `GC9A01` + I2S audio; `esp32s3_lb_base` for Lonely Binary Expansion Base + 15-pin `ST7735`) with local LVGL eyes, word-wrapped paged subtitles, NVS memory (`/api/memory`), NTP local cron/timers (`/api/cron`), and multi-turn direct-cloud tool calling — plus Wi-Fi client + NVS-backed captive Wi-Fi scanner portal (`Grace-Setup` @ `192.168.4.1`, `http://grace.local`) with Standalone Direct-Cloud vs. Optional Relay mode switching, `INMP441` I2S0 mic (16 kHz), `NS4168` / `MAX98357A` I2S1 amp (24 kHz), optional `OV2640` camera, WebSocket client to LAN relay, and UART1 bridge to Node A.
- **Relay (`relay/`)**: Python `asyncio` WebSocket server (`8765`) + Web Dashboard (`8080`, `relay/web_ui.py`) bridging Node B binary audio/JPEG + JSON events to any pluggable AI backend (`relay/providers/`: Gemini Live, OpenAI Realtime, any OpenAI-compatible HTTP API such as OpenAI/OpenRouter/Groq/DeepSeek/Ollama/LM Studio, Anthropic Claude, or custom `register_provider()` adapters) with tool calling, switchable music (`relay/music.py` -> `control_music` for robot speaker or PC speakers across Spotify/Pandora/YT/YT Music/radio), and an offline fallback hook (`fallback_local_llm()`).

## Hard Hardware Invariants (NEVER VIOLATE)
1. **Forbidden GPIOs:**
   - **ESP32-S3 N16R8:** `0, 3, 19, 20, 26-37, 43, 44, 45, 46, 48` (GPIO 33-37 are Octal PSRAM; 0/3/45/46 are strapping; 19/20 are native USB; 43/44 are UART0; 48 is onboard RGB LED).
   - **AITRIP ESP-WROOM-32 (30-pin):** `0, 1, 3, 6-11, 20, 24, 28-31, 37, 38` (6-11 are internal flash; 34/35/36/39 are input-only with no internal pull-ups).
2. **Pin definitions** must match `pins.h` exactly:
   - Node A UART1 (`esp32_wroom_node_a`): `TX=17, RX=16` @ `1000000` baud (or `TX=47, RX=7` on `esp32s3_node_a`).
   - Node B UART1 (`esp32s3_node_b`): `TX=47, RX=21` @ `1000000` baud.
3. **Safety Reflex Priority:** On Node A, cliff sensors (`GPIO 34, 35, 36, 39` on WROOM-32; `GPIO 39-42` on S3, active-LOW) and IMU pickup detection must run in a dedicated FreeRTOS task at higher priority than UART command parsing and LVGL rendering. Incoming `drive` commands must be rejected while `SAFETY_OVERRIDE` is active and clamped to `duration_ms <= 2000`.
4. **Protocol Sync:** Any change to UART/WebSocket JSON keys must be updated in `protocol/schema.json`, `node_a_body`, `node_b_comms`, and `relay/server.py` together.

## Verification Gates
- Firmware changes must compile cleanly with `pio run` (both `node_a_body` and `node_b_comms`).
- Relay changes must pass `pytest` with a mocked WebSocket client verifying binary `0x01`/`0x02` framing and Gemini tool-call translation to Node A NDJSON commands.
