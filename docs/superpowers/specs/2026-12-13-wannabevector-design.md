# WannaBeVector — Approved Design Document

**Date:** 2026-12-13  
**Approach:** Approach 1 — Full 4-Milestone Build + Verified Toolchains

## Intent & Why
Build a complete, public-safe, compile-verified dual ESP32-S3 / ESP-WROOM-32 Vector-style desktop robot repository (`ETPN/WannaBeVector`) with an on-board Node B captive Wi-Fi scanner & dual-mode setup portal (`WannaBeVector-Setup` / `http://wannabevector.local`) and an optional pluggable Python AI relay + Web Dashboard (`http://<PC-IP>:8080`) so users can configure Wi-Fi, AI APIs, eye colors, and music from any browser with zero code edits.

## Approaches Considered
1. **Full 4-Milestone Build + Verified Toolchains (Selected):** Scaffold `AGENTS.md`, `protocol/schema.json`, both Node A & Node B PlatformIO projects, and the Python relay + `pytest` suite, verifying `pio run` and `pytest` upfront with isolated hardware defaults (`240x240` ST7789, `MPU6050`).
2. **Protocol + Relay First, Firmware After Unboxing:** Faster initial setup, but leaves firmware unbuilt and unverified until hardware arrives.
3. **Node A Eyes & Safety Bench-Test First:** Quickest visible screen test, but defers Node B and Gemini Live relay integration.

## Hardware BOM (Exact Parts Used)
- **Node A (default):** AITRIP ESP-WROOM-32 (30-pin, 3-pack) — https://www.amazon.com/dp/B08D5ZD528
- **Node B (and alternate Node A):** Lonely Binary ESP32-S3 N16R8 Gold Edition (16MB Flash, 8MB PSRAM + breakout) — https://www.amazon.com/dp/B0FNQVZJ6D
- **Eyes Display (single round screen for both eyes):** Teyleten Robot 1.28" 240x240 Round IPS TFT (`GC9A01`, 3-pack) — https://www.amazon.com/dp/B0B7TFRNN1
- **Sensors & Feedback Kit:** Lonely Binary 46-Sensor TinkerBlock Kit (`TK57`, `TK43`, `TK37`, `TK30`) — https://www.amazon.com/dp/B0GF212QHL (`https://lonelybinary.com/en-us/products/esp32-s3-stem-learning-kit-46-sensor-modules`)
- **Audio, Emotion & Sensors:** EC Buying `INMP441` I2S Mic (https://www.amazon.com/dp/B0C1C64R8S), NULLLAB `NS4168` I2S Amp + 3W Speaker (https://www.amazon.com/dp/B0GV7S7V77), DIYmall `8x WS2812B` RGB LED Stick (https://www.amazon.com/dp/B0BWH95XSH, `GPIO 19`/`38`), EC Buying `LM393` IR Cliff Modules (https://www.amazon.com/dp/B0CWKWWKYL, `CLIFF_DIGITAL_ACTIVE_HIGH=1`), AELYSRC `MPU-6050` GY-521 IMU (https://www.amazon.com/dp/B0HPP7HW9Q).
- **Drivetrain & Power:** WWZMDiB `TB6612FNG` (https://www.amazon.com/dp/B0F43L7LLD) + Gebildet TT Geared Motors & 65mm Wheels (https://www.amazon.com/dp/B08D39MFN1) (Phase 2), MakerFocus 3.7V 3000mAh LiPo (https://www.amazon.com/dp/B08T6GT7DV) + Teyleten USB-C `5V 2A` Charge/Boost (https://www.amazon.com/dp/B0GCWKHQH3, `4.2V` default) + ProCircFix `3.3V 1.8A` Buck (https://www.amazon.com/dp/B0FP2TLXYW).

## Hardware Defaults & Flexibility
All hardware-specific parameters are isolated so they can be changed at any time:
- Display: `Teyleten 1.28" 240x240 Round IPS (GC9A01)` (`firmware/node_a_body/platformio.ini` & `src/config.h`).
- Default IMU: `MPU6050` (`config.h`).
- Node A targets: `esp32_wroom_node_a` (AITRIP ESP-WROOM-32, Option 1 default) and `esp32s3_node_a` (Lonely Binary ESP32-S3 N16R8).
- Node B target: `esp32s3_node_b` (Lonely Binary ESP32-S3 N16R8).
- Pinouts: `firmware/node_a_body/src/pins.h` and `firmware/node_b_comms/src/pins.h` with `static_assert` forbidden-GPIO guards.

## Verification Gates
- `pio run -d firmware/node_a_body` succeeds cleanly.
- `pio run -d firmware/node_b_comms` succeeds cleanly.
- `pytest relay/tests/test_relay.py -v` passes all unit and async WebSocket integration tests.
