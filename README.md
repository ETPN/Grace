# WannaBeVector

Dual ESP32-S3 N16R8 Vector-style desktop robot with LVGL procedural eyes, hardware cliff/pickup reflexes, OV2640 vision, I2S audio, and a pluggable multi-provider AI WebSocket relay.

## Hardware BOM (Exact Parts Used)

| Role | Exact Part | Link |
|---|---|---|
| **Node A** *(default)* | AITRIP ESP-WROOM-32 (30-pin Classic ESP32, 3-pack) | https://www.amazon.com/dp/B08D5ZD528 |
| **Node B** *(and alternate Node A)* | Lonely Binary ESP32-S3 N16R8 Gold Edition (16MB Flash, 8MB PSRAM + breakout) | https://www.amazon.com/dp/B0FNQVZJ6D |
| **Eyes Display** *(single round screen)* | Teyleten Robot 1.28" 240x240 Round IPS TFT (`GC9A01`, 3-pack) | https://www.amazon.com/dp/B0B7TFRNN1 |
| **Sensors & Feedback Kit** | Lonely Binary 46-Sensor TinkerBlock Kit (`TK57`, `TK43`, `TK37`, `TK30`, etc.) | https://www.amazon.com/dp/B0GF212QHL · [Kit Docs](https://lonelybinary.com/en-us/products/esp32-s3-stem-learning-kit-46-sensor-modules) |

## Architecture

- **`firmware/node_a_body/` (Node A — Body & Reflexes, Wi-Fi OFF):**
  - Default target: **AITRIP ESP-WROOM-32 (30-pin)** (`esp32_wroom_node_a`); also supports **ESP32-S3 N16R8** (`esp32s3_node_a`)
  - **Teyleten 1.28" 240x240 Round IPS (`GC9A01`)** with LVGL 8.4 procedural eyes across 8 moods
  - `TB6612FNG` dual tread driver + `HEAD_TILT` / `LIFT_ARM` 50 Hz servos
  - 4x active-LOW IR cliff sensors, `VL53L0X` ToF, `MPU6050` IMU, capacitive touch, battery ADC
  - Dedicated `task_safety` FreeRTOS reflex task + offline desk-pet behavior tree
- **`firmware/node_b_comms/` (Node B — Comms, Audio & Vision, Wi-Fi ON):**
  - `INMP441` I2S0 mic (16 kHz mono -> WS `0x01`)
  - `MAX98357A` I2S1 amp (24 kHz mono <- WS `0x01`)
  - `OV2640` DVP camera (320x240 JPEG @ 1 FPS -> WS `0x02`)
  - WebSocket client + 1 Mbps NDJSON UART1 bridge to Node A
- **`relay/` (LAN Python Bridge — Any AI API):**
  - Pluggable `AIProvider` registry (`relay/providers/`) supporting:
    - `gemini_live`: Google Gemini Live API (native audio + vision + tools)
    - `openai_realtime`: OpenAI Realtime WebSocket API (native audio + tools)
    - `openai_compat`: Any OpenAI-compatible Chat Completions API (OpenAI, OpenRouter, Groq, DeepSeek, Ollama, LM Studio, vLLM)
    - `anthropic`: Anthropic Claude Messages API
    - Custom adapters via `register_provider(name, factory)`
  - Translates tool calls (`set_expression`, `move_treads`, `move_head_and_lift`, `control_music`) into clamped Node A NDJSON commands, plus `fallback_local_llm()` when offline.
  - **Switchable Music (`relay/music.py`):** Play/pause/skip across Spotify, Pandora, YouTube, YouTube Music, and radio—switchable between the robot's speaker (24 kHz PCM with auto-ducking when the AI speaks) and PC/room speakers.
- **`protocol/schema.json`:** Single source of truth for NDJSON commands/events and binary WebSocket framing.

## Pinout Summary (ESP32-S3 N16R8)

Both boards avoid `0, 3, 19, 20, 26-37, 43, 44, 45, 46, 48`.

### Node A — AITRIP ESP-WROOM-32 (`firmware/node_a_body/src/pins.h`, default `esp32_wroom_node_a`)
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

### 2. Optional TinkerBlock 3.3V Modules (from 46-piece kit)
| Module | ESP-WROOM-32 Pin | Purpose (Phase 1 `MOBILITY_ENABLED=0`) |
|---|---|---|
| `TK43` (TTP223 Touch) | `GPIO 33` | Head-petting sensor (`3V3`, `GND`, `SIGNAL -> 33`) |
| `TK57` (Analog Optical) | `GPIO 34` (ADC1) | Front cliff/proximity (`3V3`, `GND`, `SIGNAL -> 34`; set `CLIFF_SENSORS_ENABLED=1`) |
| `TK37` (Passive Buzzer) | `GPIO 25` | Vector-style mood chirps |
| `TK30` (Vibration Motor) | `GPIO 26` | Physical purring when petted |

### 3. Inter-ESP32 UART1 Link (Node A ↔ Node B)
- `Node A GPIO 16 (RX)` ← `Node B GPIO 47 (TX)`
- `Node A GPIO 17 (TX)` → `Node B GPIO 21 (RX)`
- `Node A GND` ↔ `Node B GND`

### 4. USB Serial Bench Test Commands (`115200` baud)
Open Node A's Serial Monitor and type: `happy`, `curious`, `startled`, `angry`, `sleepy`, `neutral`, `chirp`, `purr`, `tk57` (prints live `TK57` ADC value), or raw NDJSON like `{"t":"cmd","seq":1,"op":"emote","val":"happy","ms":3000}`.

## Power Rail (Option A — All-3.3V / 1S LiPo, Zero 5V Boost)
- **Phase 1 (Bench / Face & Connectivity):** Power over USB-C and run display + sensors on the **3.3V** rail.
- **Phase 2 (Mobility & Navigation):** Use a single **1S LiPo (3.7V nominal)** with a **3.3V buck-boost** for logic/sensors (`Node A`, `Node B`, `INMP441`, `MAX98357A`, `GC9A01`) and feed raw **1S (3.0V–4.2V)** to `TB6612FNG` `VM` (3V N20 motors) and 1S micro servos—with a common star ground.

## Customizing Hardware After Unboxing
- Display resolution/orientation & IMU options live in `firmware/node_a_body/src/config.h` (and `firmware/node_a_body/platformio.ini` build flags).
- Pin assignments live in `firmware/node_a_body/src/pins.h` and `firmware/node_b_comms/src/pins.h` with compile-time forbidden-GPIO checks.

## Setup, Build & Test

### 1. Secrets & AI Provider (never commit!)
- Copy `relay/.env.example` to `relay/.env`, pick `AI_PROVIDER` (`gemini_live`, `openai_realtime`, `openai_compat`, `anthropic`, or `offline`), and set your API key / `AI_BASE_URL`.
- Copy `firmware/node_b_comms/src/secrets.h.example` to `firmware/node_b_comms/src/secrets.h` and set your Wi-Fi SSID, password, and relay IP.

### 2. Build Firmware
```powershell
.\.pio-venv\Scripts\pio.exe run -d firmware\node_a_body -e esp32_wroom_node_a
.\.pio-venv\Scripts\pio.exe run -d firmware\node_a_body -e esp32s3_node_a
.\.pio-venv\Scripts\pio.exe run -d firmware\node_b_comms
```

### 3. Run Relay Tests & Server
```powershell
.\.venv\Scripts\pytest.exe -c relay\pytest.ini relay\tests\test_relay.py -v
.\.venv\Scripts\python.exe relay\server.py
```
