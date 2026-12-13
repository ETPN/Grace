# AGENTS.md — Dual ESP32-S3 Vector Desktop Robot

## Architecture
- **Node A (`firmware/node_a_body`)**: Option 1 default is **AITRIP ESP-WROOM-32** (30-pin Classic ESP32, `esp32_wroom_node_a`); also supports **ESP32-S3 N16R8** (`esp32s3_node_a`). Runs all logic at **3.3V / Option A 1S LiPo** (`MOBILITY_ENABLED=0` for Phase 1 Face & Connectivity + TinkerBlock `TK43`/`TK57`/`TK37`/`TK30`, `1` for Phase 2 Mobility). Real-time reflexes, LVGL 60 FPS eyes (`GC9A01` 1.28" 240x240 round IPS), `TB6612FNG` treads, head/lift servos, `VL53L0X` ToF, `MPU6050` IMU, cliff sensors, touch, battery ADC. **Wi-Fi MUST remain disabled.**
- **Node B (`firmware/node_b_comms`)**: Lonely Binary **ESP32-S3 N16R8**. Wi-Fi client, `INMP441` I2S0 mic (16 kHz), `MAX98357A` I2S1 amp (24 kHz), `OV2640` camera, WebSocket client to LAN relay, UART1 bridge to Node A.
- **Relay (`relay/`)**: Python `asyncio` WebSocket server bridging Node B binary audio/JPEG + JSON events to any pluggable AI backend (`relay/providers/`: Gemini Live, OpenAI Realtime, any OpenAI-compatible HTTP API such as OpenAI/OpenRouter/Groq/DeepSeek/Ollama/LM Studio, Anthropic Claude, or custom `register_provider()` adapters) with tool calling, switchable music (`relay/music.py` -> `control_music` for robot speaker or PC speakers across Spotify/Pandora/YT/YT Music/radio), and an offline fallback hook (`fallback_local_llm()`).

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
