# AGENTS.md — Dual ESP32-S3 Vector Desktop Robot

## Architecture
- **Node A (`firmware/node_a_body`)**: ESP32-S3 N16R8. Real-time reflexes, LVGL 60 FPS eyes (`ST7789`), `TB6612FNG` treads, head/lift servos, `VL53L0X` ToF, `MPU6050` IMU, 4x IR cliff sensors, capacitive touch, battery ADC. **Wi-Fi MUST remain disabled.**
- **Node B (`firmware/node_b_comms`)**: ESP32-S3 N16R8. Wi-Fi client, `INMP441` I2S0 mic (16 kHz), `MAX98357A` I2S1 amp (24 kHz), `OV2640` camera, WebSocket client to LAN relay, UART1 bridge to Node A.
- **Relay (`relay/`)**: Python `asyncio` WebSocket server bridging Node B binary audio/JPEG + JSON events to any pluggable AI backend (`relay/providers/`: Gemini Live, OpenAI Realtime, any OpenAI-compatible HTTP API such as OpenAI/OpenRouter/Groq/DeepSeek/Ollama/LM Studio, Anthropic Claude, or custom `register_provider()` adapters) with tool calling and an offline fallback hook (`fallback_local_llm()`).

## Hard Hardware Invariants (NEVER VIOLATE)
1. **Forbidden GPIOs on both ESP32-S3 N16R8 boards:** `0, 3, 19, 20, 26-37, 43, 44, 45, 46, 48`. (GPIO 33-37 are Octal PSRAM; 0/3/45/46 are strapping; 19/20 are native USB; 43/44 are UART0; 48 is onboard RGB LED).
2. **Pin definitions** must match `pins.h` exactly:
   - Node A UART1: `TX=47, RX=7` @ `1000000` baud.
   - Node B UART1: `TX=47, RX=21` @ `1000000` baud.
3. **Safety Reflex Priority:** On Node A, cliff sensors (`GPIO 39-42`, active-LOW) and IMU pickup detection must run in a dedicated FreeRTOS task at higher priority than UART command parsing and LVGL rendering. Incoming `drive` commands must be rejected while `SAFETY_OVERRIDE` is active and clamped to `duration_ms <= 2000`.
4. **Protocol Sync:** Any change to UART/WebSocket JSON keys must be updated in `protocol/schema.json`, `node_a_body`, `node_b_comms`, and `relay/server.py` together.

## Verification Gates
- Firmware changes must compile cleanly with `pio run` (both `node_a_body` and `node_b_comms`).
- Relay changes must pass `pytest` with a mocked WebSocket client verifying binary `0x01`/`0x02` framing and Gemini tool-call translation to Node A NDJSON commands.
