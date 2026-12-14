# Grace

Single-ESP32-S3 All-in-One (or optional Dual-ESP32) desktop robot named in honor of U.S. Navy Rear Admiral Grace Hopper — with LVGL procedural eyes, word-wrapped paged subtitles, on-device NVS memory, NTP local cron/timers, multi-turn AI tool calling, I2S/buzzer audio, and an optional Python WebSocket companion hub.

> **Only 1 ESP32 Needed:** A single **Lonely Binary ESP32-S3 N16R8** running `firmware/node_b_comms` (`esp32s3_all_in_one` or `esp32s3_lb_base`) runs Grace's eyes, Wi-Fi setup portal, direct-cloud AI, memory, and timers on-chip with zero second ESP32 required. Dual-ESP32 (`node_a_body` + `node_b_comms`) is only needed when adding a dedicated real-time motor/cliff/IMU safety controller.

> **Quick Start — Grace Companion (Windows):** Download [`Start Grace Companion.bat`](https://raw.githubusercontent.com/ETPN/WannaBeVector/main/Start%20Grace%20Companion.bat) to any folder (even `Downloads`) and double-click it — it automatically downloads the Companion app, installs dependencies, opens `http://localhost:8080`, and shows your PC's IP for Grace.

## Hardware BOM (Exact Parts Used)

| Role | Exact Part | Link |
|---|---|---|
| **Node A** *(default)* | AITRIP ESP-WROOM-32 (30-pin Classic ESP32, 3-pack) | https://www.amazon.com/dp/B08D5ZD528 |
| **Node B** *(and alternate Node A)* | Lonely Binary ESP32-S3 N16R8 Gold Edition (16MB Flash, 8MB PSRAM + breakout) | https://www.amazon.com/dp/B0FNQVZJ6D |
| **Single-Board Test Base & LCD** *(`esp32s3_lb_base`)* | Lonely Binary ESP32-S3 Expansion Base + 15-pin FPC 1.8" 128×160 `ST7735` LCD (`LB_TFT_18`) | Included with Lonely Binary ESP32-S3 Expansion Kit |
| **Eyes Display** *(single round screen)* | Teyleten Robot 1.28" 240x240 Round IPS TFT (`GC9A01`, 3-pack) | https://www.amazon.com/dp/B0B7TFRNN1 |
| **Camera** *(optional, Node B)* | `OV2640` 24-pin DVP Camera Module (`320×240` JPEG @ 1 FPS) | Standard Freenove ESP32-S3-CAM compatible module |
| **Sensors & Feedback Kit** | Lonely Binary 46-Sensor TinkerBlock Kit (`TK57`, `TK43`, `TK37`, `TK30`, etc.) | https://www.amazon.com/dp/B0GF212QHL · [Kit Docs](https://lonelybinary.com/en-us/products/esp32-s3-stem-learning-kit-46-sensor-modules) |
| **I2S Microphone** | EC Buying `INMP441` MEMS I2S Mic (5-pack) | https://www.amazon.com/dp/B0C1C64R8S |
| **I2S Amp + Speaker** | NULLLAB `NS4168` I2S Amp + 3W Speaker Kit (2-pack, MAX98357A-compatible) | https://www.amazon.com/dp/B0GV7S7V77 |
| **Emotion Backpack** | DIYmall `8x WS2812B` RGB LED Stick (10-pack, `GPIO 19`) | https://www.amazon.com/dp/B0BWH95XSH |
| **Cliff / Obstacle Sensors** | EC Buying `LM393` IR Obstacle Avoidance Modules (20-pack, 3.3V digital) | https://www.amazon.com/dp/B0CWKWWKYL |
| **IMU (6-Axis)** | AELYSRC `MPU-6050` GY-521 (3-pack, I2C `0x68`) | https://www.amazon.com/dp/B0HPP7HW9Q |
| **ToF & Servos** *(Phase 2 optional)* | `VL53L0X` I2C Time-of-Flight Sensor + 2× `SG90` / `MG90S` Micro Servos (`HEAD_TILT`, `LIFT_ARM`) | Standard I2C `0x29` breakout + 50 Hz 5V servos |
| **Drivetrain** *(Phase 2)* | WWZMDiB `TB6612FNG` Dual Driver (4-pack) + Gebildet Yellow TT Motors & 65mm Wheels (4-pack) | [TB6612FNG](https://www.amazon.com/dp/B0F43L7LLD) · [TT Motors](https://www.amazon.com/dp/B08D39MFN1) |
| **Power System** | MakerFocus 3.7V 3000mAh LiPo (4-pack) + Teyleten USB-C 5V 2A Charge/Boost (10-pack, keep at `4.2V`) + ProCircFix `4.5-24V -> 3.3V` 1.8A Buck (5-pack) | [LiPo 4-pack](https://www.amazon.com/dp/B08T6GT7DV) · [5V 2A Boost/UPS](https://www.amazon.com/dp/B0GCWKHQH3) · [3.3V Buck](https://www.amazon.com/dp/B0FP2TLXYW) |
| **Passives** | `1000 µF` electrolytic capacitor (5V rail decoupling) + `2× 100kΩ` 1% resistors (`VBAT_ADC` 1:1 voltage divider) | Standard through-hole / SMD passives |

## Architecture

- **Single-ESP32 All-in-One (`firmware/node_b_comms` — Recommended Minimal Build, Only 1 ESP32 Needed):**
  - **`esp32s3_all_in_one`:** Single **ESP32-S3 N16R8** running 1.28" 240×240 round `GC9A01` LVGL eyes (14 moods), word-wrapped paged subtitles, `INMP441` I2S0 mic + `NS4168`/`MAX98357A` I2S1 amp, onboard `GPIO 48` mood RGB LED, captive Wi-Fi setup portal, standalone Direct-Cloud multi-turn AI tool loop, persistent NVS memory (`/api/memory`), NTP local cron & timers (`/api/cron`), and live Task Manager telemetry (`/api/perf`).
  - **`esp32s3_lb_base`:** Single **Lonely Binary ESP32-S3 N16R8** + **Expansion Base** + 15-pin 1.8" 128×160 `ST7735` LCD (zero jumper wires) + `TK37` passive buzzer mood chirps + `TK27` analog wake mic, with the same on-device eyes, paged subtitles, portal, Direct-Cloud AI, NVS memory, and NTP cron/timers.
- **`firmware/node_a_body/` (Optional Node A — Dedicated Body & Reflexes, Wi-Fi OFF):**
  - Default target: **AITRIP ESP-WROOM-32 (30-pin)** (`esp32_wroom_node_a`); also supports **ESP32-S3 N16R8** (`esp32s3_node_a`)
  - **Teyleten 1.28" 240x240 Round IPS (`GC9A01`)** with LVGL 8.4 procedural eyes across 14 moods (`neutral`, `happy`, `excited`, `love`, `curious`, `confused`, `listening`, `speaking`, `sleepy`, `sad`, `frustrated`, `hungry`, `startled`, `angry`)
  - `TB6612FNG` dual tread driver + `HEAD_TILT` / `LIFT_ARM` 50 Hz servos
  - 4x active-LOW IR cliff sensors, `VL53L0X` ToF, `MPU6050` IMU, capacitive touch, battery ADC
  - Dedicated `task_safety` FreeRTOS reflex task + offline desk-pet behavior tree
- **`firmware/node_b_comms/` (Node B — Comms, Audio, Vision & Setup Portal, Wi-Fi ON):**
  - **First-Boot Captive Wi-Fi Portal (`Grace-Setup` @ `192.168.4.1`) & `http://grace.local`:** Scans 2.4 GHz Wi-Fi networks, saves credentials & settings to NVS flash, provides an offline/online **Eyes & Color Studio**, and switches between **Standalone Direct-Cloud** (no PC required) and **Optional LAN Relay** with **Automatic Hybrid Voice Fallback** (PC Companion live voice when connected; tap `TK43` head sensor or `/api/voice` for PSRAM voice + Direct-Cloud tools + I2S TTS when PC is off).
  - `INMP441` I2S0 mic (16 kHz mono -> WS `0x01`)
  - `NS4168` / `MAX98357A` I2S1 amp (24 kHz mono <- WS `0x01`)
  - `OV2640` DVP camera (320x240 JPEG @ 1 FPS -> WS `0x02`)
  - WebSocket client + 1 Mbps NDJSON UART1 bridge to Node A
- **`relay/` (Optional LAN Python Bridge & Web Dashboard — Any AI API):**
  - **Relay Web Dashboard (`http://<PC-IP>:8080`):** Zero-code setup & live control UI for AI providers/API keys (saved safely to `relay/.env`), live eye color & mood studio, switchable music, and battery/event telemetry.
  - Pluggable `AIProvider` registry (`relay/providers/`) supporting:
    - `gemini_live`: Google Gemini Live API (native audio + vision + tools)
    - `openai_realtime`: OpenAI Realtime WebSocket API (native audio + tools)
    - `openai_compat`: Any OpenAI-compatible Chat Completions API (OpenAI, OpenRouter, Groq, DeepSeek, Ollama, LM Studio, vLLM)
    - `anthropic`: Anthropic Claude Messages API
    - Custom adapters via `register_provider(name, factory)`
  - Translates tool calls (`set_expression`, `move_treads`, `move_head_and_lift`, `control_music`, `save_memory`, `forget_memory`, `set_timer`, `schedule_daily`, `delete_schedule`, `get_device_status`) into clamped Node A NDJSON commands and Node B HTTP API calls, plus `fallback_local_llm()` when offline.
  - **Switchable Music (`relay/music.py`):** Play/pause/skip across Spotify, Pandora, YouTube, YouTube Music, and radio—switchable between the robot's speaker (24 kHz PCM with auto-ducking when the AI speaks) and PC/room speakers.
- **`protocol/schema.json`:** Single source of truth for NDJSON commands/events and binary WebSocket framing.

## Pinout Summary (ESP32-S3 N16R8)

Both boards avoid `0, 3, 19, 20, 26-37, 43, 44, 45, 46, 48` for external peripherals (`GPIO 48` is the onboard RGB LED, used exclusively as the mood LED on Single-ESP32 builds).

### Single-ESP32 All-in-One — `esp32s3_all_in_one` (`firmware/node_b_comms/platformio.ini` — Recommended Minimal Build)
| Subsystem | Signal | GPIO |
|---|---|---|
| `GC9A01` 1.28" 240×240 Round IPS | CS / MOSI / SCLK / DC / RST | `10 / 11 / 12 / 13 / 14` |
| `INMP441` I2S Mic (I2S0) | SCK / WS / SD | `39 / 40 / 41` |
| `NS4168` / `MAX98357A` I2S Amp (I2S1) | BCLK / LRC / DIN | `1 / 2 / 42` |
| Battery ADC (1S LiPo via `100kΩ / 100kΩ` divider) | `VBAT+ -> 100kΩ -> GPIO 5 -> 100kΩ -> GND` | `5` (`ADC1_CH4`) |
| Onboard Mood RGB LED | Data | `48` |

### Node A (Optional Dual-ESP32) — AITRIP ESP-WROOM-32 (`firmware/node_a_body/src/pins.h`, default `esp32_wroom_node_a`)
*(Alternate `esp32s3_node_a` pinout for ESP32-S3 N16R8 bench-testing is also in `pins.h`.)*

| Subsystem | Signal | GPIO |
|---|---|---|
| GC9A01 1.28" Round IPS | CS / MOSI / SCLK / DC / RST | `5 / 23 / 18 / 2 / 4` (BLK tied internally) |
| TB6612FNG | PWMA / AIN1 / AIN2 / BIN1 / BIN2 / PWMB | `25 / 26 / 27 / 14 / 12 / 13` |
| Servos | HEAD_TILT / LIFT_ARM | `19 / 15` |
| I2C (400 kHz) | SDA / SCL | `21 / 22` |
| Cliff IR (4x, input-only) | FL / FR / RL / RR | `34 / 35 / 36 / 39` |
| Touch / ADC | PET_TOUCH / VBAT_ADC | `33 / 32` |
| UART1 (1 Mbps, crossed to Node B) | RX / TX | `16 / 17` |

### Node B (`firmware/node_b_comms/src/pins.h`)
| Subsystem | Signal | GPIO |
|---|---|---|
| OV2640 DVP | SIOD / SIOC / VSYNC / HREF / XCLK / PCLK | `4 / 5 / 6 / 7 / 15 / 13` |
| OV2640 Data | D0–D7 (Y2–Y9) | `11, 9, 8, 10, 12, 18, 17, 16` |
| INMP441 (I2S0) | SCK / WS / SD | `39 / 40 / 41` |
| MAX98357A (I2S1) | BCLK / LRC / DIN | `1 / 2 / 42` |
| UART1 (1 Mbps) | TX / RX | `47 / 21` |
| Spare | FREE_1 / FREE_2 | `14 / 38` |

## Phase 1 Day-1 Bench Wiring (3.3V — Face & Connectivity)

Everything in Phase 1 runs natively at **3.3V** (zero 5V boost needed).

### 1. Round Display (`Teyleten 1.28" GC9A01`) → Node A (`AITRIP ESP-WROOM-32`)
| GC9A01 Pin | ESP-WROOM-32 Pin | Notes |
|---|---|---|
| `VCC` | `3V3` | 3.3V logic power |
| `GND` | `GND` | Common ground |
| `SCL` | `GPIO 18` | VSPI SCLK |
| `SDA` | `GPIO 23` | VSPI MOSI |
| `DC` | `GPIO 2` | Data/Command |
| `CS` | `GPIO 5` | Chip Select |
| `RST` | `GPIO 4` | Reset |

### 2. Emotion Backpack & TinkerBlock / Sensors
| Module | ESP-WROOM-32 Pin | Power & Notes |
|---|---|---|
| `8x WS2812B` LED Stick | `GPIO 19` (`DIN`) | `VCC -> 5V/VIN`, `GND -> GND` (mood-synced emotion backpack) |
| `MPU-6050` GY-521 IMU | `SDA=21`, `SCL=22` | `VCC -> 3.3V`, `GND -> GND` (pickup tilt reflex) |
| `TK43` (TTP223 Touch) | `GPIO 33` | `VCC -> 3.3V`, `GND -> GND` (head-petting sensor) |
| `TK37` (Passive Buzzer) | `GPIO 25` | `VCC -> 3.3V` (Phase 1 chirps when `MOBILITY_ENABLED=0`) |
| `TK30` (Vibration Motor) | `GPIO 26` | `VCC -> 3.3V` (Phase 1 purring when `MOBILITY_ENABLED=0`) |
| `LM393` IR Cliff (up to 4x) | `34 / 35 / 36 / 39` | `VCC -> 3.3V`; set `CLIFF_SENSORS_ENABLED=1` (`CLIFF_DIGITAL_ACTIVE_HIGH=1`) |

### 3. Node B Audio (`Lonely Binary ESP32-S3 N16R8`)
- **`INMP441` Mic (I2S0):** `SCK=39`, `WS=40`, `SD=41`, `L/R -> GND`, `VDD -> 3.3V`
- **`NS4168` Amp + 3W Speaker (I2S1):** `BCLK=1`, `LRC=2`, `DIN=42`, `CTRL -> 3.3V`, `VCC -> 5V` (or `3.3V` for quieter bench tests)

### 4. Inter-ESP32 UART1 Link (Node A ↔ Node B)
- `Node A GPIO 16 (RX)` ← `Node B GPIO 47 (TX)`
- `Node A GPIO 17 (TX)` → `Node B GPIO 21 (RX)`
- `Node A GND` ↔ `Node B GND`

### 5. USB Serial Bench Test Commands (`115200` baud)
Open Node A's Serial Monitor and type: `happy`, `curious`, `startled`, `angry`, `sleepy`, `neutral`, `chirp`, `purr`, `tk57` (prints live `TK57` ADC value), or raw NDJSON like `{"t":"cmd","seq":1,"op":"emote","val":"happy","ms":3000}`.

### 6. Single-Board Bench Test (`esp32s3_lb_base` — Lonely Binary Expansion Base + 15-pin LCD)
When testing on a single **Lonely Binary ESP32-S3 N16R8** with the **Expansion Base** and 15-pin FPC 1.8" `ST7735` LCD:
| Module | Expansion Base Pin | Notes |
|---|---|---|
| `TK37` (Passive Buzzer) | `VCC -> 3V3`, `GND -> GND`, `Signal -> GPIO 18`, `NC -> leave open` | Plays Vector-style mood chirps |
| `TK27` (Analog Mic Sensor) | `VCC -> 3V3`, `GND -> GND`, `Signal -> GPIO 8`, `NC -> leave open` | Sound/clap wake-up (`ADC1`); use `INMP441` for full AI voice |
| Battery ADC *(optional LiPo)* | `GPIO 5` (`ADC1_CH4`) | `VBAT+ -> 100kΩ -> GPIO 5 -> 100kΩ -> GND`; feeds `≤ 20%` Auto Battery Saver directly on Single-ESP32 builds |

## Power Rail (1S 3000mAh LiPo + Teyleten 5V 2A UPS + ProCircFix 3.3V Buck)
- **Charger / Boost:** Leave Teyleten `5V 2A` USB-C board at default **`4.2V`** (do **not** bridge `4.35V`) with a **1000 µF** capacitor across `5V`/`GND`.
- **5V Rail:** Feeds `Node A VIN/5V`, `Node B 5V`, `NS4168 VCC`, `8x WS2812B VCC`, and `ProCircFix 3.3V Buck IN` (plus optional 2nd Teyleten 5V 2A board dedicated to `TB6612FNG VM` + TT motors in Phase 2).
- **3.3V Rail (`ProCircFix 1.8A Buck`):** Feeds external 3.3V sensors (`GC9A01`, `INMP441`, `MPU-6050`, `LM393`s, `TK43`), sharing common `GND`.

## Customizing Hardware After Unboxing
- Display resolution/orientation & IMU options live in `firmware/node_a_body/src/config.h` (and `firmware/node_a_body/platformio.ini` build flags).
- Pin assignments live in `firmware/node_a_body/src/pins.h` and `firmware/node_b_comms/src/pins.h` with compile-time forbidden-GPIO checks.

## Setup, Build & Test

### 1. First-Boot Setup (No Code Edits Required!)
- **Option 1 — Captive Wi-Fi Portal (Recommended):** Flash Node B, connect your phone/PC to the **`Grace-Setup`** Wi-Fi hotspot (`http://192.168.4.1`), walk through the guided setup (Eye Color -> 2.4 GHz Wi-Fi -> AI Mode -> Music), and click **Finish & Connect**. Once on Wi-Fi, visit `http://grace.local/`.
- **Option 2 — Relay Web Dashboard:** Start `.\.venv\Scripts\python.exe relay\server.py` and open `http://localhost:8080` (or `http://<PC-IP>:8080`) in your browser to configure AI providers/keys, eye colors/moods, and music.
- *(Manual fallback: copy `relay/.env.example` -> `relay/.env` and `firmware/node_b_comms/src/secrets.h.example` -> `firmware/node_b_comms/src/secrets.h`; both are gitignored.)*

### 2. Build & Flash Firmware
```powershell
# Single-ESP32 All-in-One (Recommended — 1.28" 240x240 Round GC9A01 + I2S Audio):
.\.pio-venv\Scripts\pio.exe run -d firmware\node_b_comms -e esp32s3_all_in_one -t upload

# Single-ESP32 All-in-One (Lonely Binary Expansion Base + 15-pin ST7735 LCD):
.\.pio-venv\Scripts\pio.exe run -d firmware\node_b_comms -e esp32s3_lb_base -t upload

# Build all three node_b_comms targets (esp32s3_node_b, esp32s3_all_in_one, esp32s3_lb_base):
.\.pio-venv\Scripts\pio.exe run -d firmware\node_b_comms

# Optional Dual-ESP32 Body Node A:
.\.pio-venv\Scripts\pio.exe run -d firmware\node_a_body -e esp32_wroom_node_a
.\.pio-venv\Scripts\pio.exe run -d firmware\node_a_body -e esp32s3_node_a
```

### 3. Run Relay Tests & Server
```powershell
.\.venv\Scripts\pytest.exe -c relay\pytest.ini relay\tests\test_relay.py -v
.\.venv\Scripts\python.exe relay\server.py
```

## Node B HTTP API Reference

All endpoints are served on Grace's local web server (`http://192.168.4.1` in setup AP mode, or `http://<GRACE-IP>/` / `http://grace.local/` on Wi-Fi) with CORS enabled for Companion Hub bridging:

| Endpoint | Methods | Purpose |
|---|---|---|
| `/` | `GET` | Captive setup portal, Eyes & Color Studio, Chat, Power/Display/Memory/Cron controls |
| `/api/scan` | `GET` | Scan nearby 2.4 GHz Wi-Fi networks |
| `/api/config` | `GET` | Read current NVS configuration (secrets masked) |
| `/api/save` | `POST` | Save Wi-Fi, AI mode/provider, eye color, and music settings to NVS |
| `/api/status` | `GET` | Wi-Fi/WS connection state, IP, mood, color, and battery telemetry |
| `/api/perf` | `GET` | Live Task Manager JSON (`cpu_pct`, `core0_pct`, `core1_pct`, `temp_c`, heap/PSRAM/flash, `fps`, `spi_mhz`, power & battery state) |
| `/api/power` | `GET`, `POST` | Get/set power profile (`performance`, `balanced`, `battery_saver`) and `≤ 20%` Auto Battery Saver |
| `/api/display` | `GET`, `POST` | Get/set subtitle `reading_speed` (`slow`, `normal`, `fast`) and `desk_clock` Glance mode |
| `/api/voice` | `GET`, `POST` | Get voice status (`mic_ready`, `amp_ready`, `voice_busy`) or trigger a PSRAM voice capture + Direct-Cloud reply |
| `/api/memory` | `GET`, `POST` | List, save, or delete persistent NVS memories (`key`/`value`) |
| `/api/cron` | `GET`, `POST` | List, add, or delete NTP-backed timers and daily schedules |
| `/api/backup` | `GET`, `POST` | Export or restore full JSON backup (config, memories, schedules) |
| `/api/face` | `POST` | Trigger an eye mood (`val`, `ms`) or color (`hex`) |
| `/api/chat` | `POST` | Send a text prompt to Direct-Cloud AI (multi-turn tool loop) |
| `/api/say` | `POST` | Display paged subtitles (`text`, optional `ms`) on Grace's screen |
| `/api/pair` | `POST` | Live-pair Grace's WebSocket client to a Companion Hub IP |
| `/update` | `POST` | Wi-Fi OTA `.bin` firmware upload |

## Custom Dual-ESP32-S3 Mainboard PCB (Rev 1 Design)

Hardware design specs and implementation plan for consolidating the Phase 2 Dual-ESP32 wiring onto a single 4-layer JLCPCB PCBA mainboard:
- [Dual-ESP32-S3 Mainboard PCB Design Spec](docs/superpowers/specs/2026-12-13-dual-esp32-mainboard-pcb-design.md)
- [Dual-ESP32-S3 Mainboard PCB Implementation Plan](docs/superpowers/plans/2026-12-13-dual-esp32-mainboard-pcb.md)
