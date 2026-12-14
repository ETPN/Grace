# Grace Dual-ESP32-S3 Mainboard PCB — Hardware Design Specification

**Date:** 2026-12-13  
**Status:** Approved  
**Target Firmware:** `firmware/node_a_body` (`esp32s3_node_a`) + `firmware/node_b_comms` (`esp32s3_node_b`)  
**Target Manufacturing:** 4-layer FR-4 PCB, JLCPCB SMT Assembly (PCBA), small-batch kits (5–20 units)

---

## 1. Intent & Why

Grace currently uses two separate ESP32 dev boards and ~8 discrete breakout modules wired together with jumper cables. That works for bench prototyping, but it is too tall and bulky for a tight Vector-style 3D-printed shell and too slow/error-prone to assemble repeatedly.

This PCB consolidates the full **Phase 2 Mobile Grace** electronics onto a **single compact, factory-assembled (PCBA) mainboard** so that:
1. The electronics shrink to fit cleanly inside a tighter 3D-printed chassis.
2. Building a handful of units for friends or kits is fast and solder-free: snap the mainboard into the shell and plug in keyed cables (battery, display ribbon, camera ribbon, motors, servos, cliff sensors, mic, speaker).

---

## 2. Goals, Non-Goals, and Anti-Goals

### Goals
- **100% firmware pin-compatibility** with existing `esp32s3_node_a` (`firmware/node_a_body/src/pins.h`) and `esp32s3_node_b` (`firmware/node_b_comms/src/pins.h`) — zero pin remapping required to flash existing firmware.
- **Zero-solder kit assembly:** Every off-board peripheral connects via a keyed `XT30`, `JST-PH`, `JST-SH`, 2.54mm servo header, or `FPC` ZIF socket.
- **Full Phase 2 mobile capability:** Onboard `TB6612FNG` dual motor driver, 2x servo headers, 4x cliff sensor ports, onboard IMU (`MPU-6500`, register-compatible with `MPU-6050`), external Qwiic/STEMMA QT I2C ToF port (`VL53L0X`), onboard I2S speaker amp, external I2S mic port, `OV2640` camera FPC, and dual display footprints (15-pin FPC ZIF + optional 7-pin `JST-SH`).
- **Clean dual USB-C flashing & charging:** Two USB-C ports along the rear edge (labeled `A` and `B` on the 3D-printed shell) — either port charges the 1S LiPo and flashes its ESP32-S3 even when the main power switch is OFF; each port connects directly to its ESP32-S3's native USB (`GPIO 19/20`).
- **Brownout-proof power architecture:** High-current `XT30PW-M` 1S LiPo input with onboard protection fallback, power-path charger, logic-gated power switch, 5V/3A+ boost rail for motors/servos/amp, and clean 3.3V/2A rail for both ESP32-S3 modules and sensors.

### Non-Goals
- Designing the 3D-printed enclosure CAD (the 3D-printed shell will be designed around this PCB's finalized outline, mounting holes, and rear/front edge connectors).
- Supporting Classic `ESP-WROOM-32` footprints on this PCB (standardized on dual `ESP32-S3-WROOM-1`).
- Mounting the display directly on the mainboard (display connects via ribbon to the face bezel).

### Anti-Goals (Failure Conditions)
- **Motor/servo brownouts:** A TT motor stall or servo spike resetting either ESP32-S3.
- **Wi-Fi interference or deaf antenna:** Placing Node B's PCB antenna over copper/ground planes or right next to motors/battery.
- **Back-feeding USB ports:** Plugging USB into Port A must never back-power Port B's VBUS (and vice versa).
- **Forbidden GPIO violations:** Any signal routed to ESP32-S3 forbidden pins (`0, 3, 26-37, 43, 44, 45, 46, 48`, or `19/20` for anything other than native USB).

---

## 3. Approaches Considered

| Approach | Summary | Trade-offs | Decision |
|---|---|---|---|
| **1. Single Integrated PCBA Mainboard** | One 4-layer single-sided SMD board (~75×60 mm / 2.95"×2.36") with bare dual `ESP32-S3-WROOM-1` modules, onboard `TB6612FNG`, amp, IMU, and 1S LiPo/5V/3.3V power; keyed edge connectors + ribbon display. | Compact credit-card-scale footprint, lowest vertical profile, cheapest single-sided PCBA setup (~$15–$25/board in qty 5–10), zero soldering for kit builders. Requires routing display/camera/mic cables to the head. | **Picked** |
| **2. Two-Board "Body + Head" Split PCBA** | Body PCB (Node A + motors + power) linked via one 10-pin FFC ribbon to a Head PCB (Node B + display + camera + mic). | Best mechanical hinge routing for a motorized tilting head, but 1.5–2× Rev 1 design & PCBA stencil/setup cost. | Rejected for Rev 1 |
| **3. Hybrid Semi-Carrier (Solder-Down Modules)** | 2-layer carrier PCB with keyed JSTs where off-the-shelf ESP32 dev boards and power/motor breakouts are hand-soldered flat. | Lowest Rev 1 circuit risk and cheapest bare PCB, but too tall for a tight shell and slow to hand-solder for friend kits. | Rejected |

---

## 4. Hardware Decisions Locked In

- **MCUs:** Two identical **`ESP32-S3-WROOM-1-N16R8`** modules (Node A = Body/Reflexes with Wi-Fi OFF; Node B = Comms/Audio/Vision with Wi-Fi ON). Using identical modules avoids a second JLCPCB extended-part feeder fee for 5–20 unit batches; Node A can drop-in swap to `ESP32-S3-WROOM-1-N4` later at 50+ volume with zero PCB changes.
- **USB-C Ports:** **Two USB-C ports** side-by-side along the rear edge (annotated `A` and `B` on the 3D-printed shell and PCB silkscreen). No USB mux switch needed. Each ESP32-S3 uses native USB (`GPIO 19` = D-, `GPIO 20` = D+), eliminating `CH340`/`CP2102` bridge ICs.
- **Display Interface (on Node A):**
  - Primary: **15-pin 0.5mm FPC ZIF socket** wired for the Lonely Binary `LB_TFT_18` (1.8" 128×160 `ST7735`) display ribbon, including an onboard N-MOSFET/transistor backlight driver controlled by `GPIO 21` (`PIN_TFT_BLK`).
  - Optional secondary footprint: **7-pin `JST-SH` (1.0mm)** header in parallel on the same SPI2 signals (`CS, MOSI, SCLK, DC, RST, 3V3, GND`) for optional `GC9A01` 1.28" round breakout compatibility. *(Only one display is populated/connected per build.)*

---

## 5. Electrical Architecture & Pinout

### 5.1 Node A — Body & Reflexes (`ESP32-S3-WROOM-1-N16R8`, Wi-Fi OFF)
Matches `firmware/node_a_body/src/pins.h` (`CONFIG_IDF_TARGET_ESP32S3`):

| Function | GPIO | Net / Destination | Notes |
|---|---|---|---|
| Display SPI2 | `10, 11, 12, 13, 14` | `CS, MOSI, SCLK, DC, RST` → 15-pin FPC + 7-pin JST-SH | 30–40 MHz SPI; keep traces short & matched |
| Display Backlight | `21` | `TFT_BLK` → Backlight N-MOSFET gate (10kΩ pulldown) | Drives LED-A/LED-K on 15-pin FPC |
| Motor Driver (`TB6612FNG`) | `4, 5, 6` | `PWMA, AIN1, AIN2` | Left TT motor (VM = 5V rail) |
| Motor Driver (`TB6612FNG`) | `15, 16, 17` | `BIN1, BIN2, PWMB` | Right TT motor (`STBY` pulled to 3.3V via 10kΩ) |
| Servos (50 Hz PWM) | `18, 38` | `SERVO_HEAD`, `SERVO_LIFT` → 2x 3-pin 2.54mm headers | Powered by 5V rail; `GPIO 38` also has a 3-pin `JST-SH` pad for optional WS2812B mood strip when lift servo is omitted |
| I2C Bus (400 kHz) | `8, 9` | `SDA, SCL` → Onboard `MPU-6500` + 4-pin `JST-SH` Qwiic/STEMMA QT (ToF) | 4.7kΩ pull-ups to 3.3V; Qwiic pin order `GND, 3V3, SDA, SCL`; `MPU-6500` is JLCPCB-stocked & register-compatible with `MPU-6050` accel/gyro |
| Cliff Sensors (4x IR) | `39, 40, 41, 42` | `CLIFF_FL, FR, RL, RR` → 4x 3-pin `JST-SH` | 3.3V, GND, SIG; 100nF ESD/debounce cap pads |
| Pet Touch | `2` | `PET_TOUCH` → 3-pin `JST-SH` (`3.3V, GND, SIG`) | Supports both bare capacitive electrode (`touchRead`) and active `TTP223`/`TK43` touch modules |
| Battery Voltage ADC | `1` | `VBAT_ADC` ← 100kΩ / 100kΩ (1%) divider from `VBAT` | 100nF filter cap to GND; reads 0–2.1V (ratio 2.0) |
| Inter-ESP32 UART1 | `47 (TX), 7 (RX)` | Crossed to Node B `RX=21, TX=47` (1 Mbps, 8N1) | 22Ω series damping resistors + silkscreen test points |
| USB-C Port A | `19 (D-), 20 (D+)` | Native USB + `USBLC6-2SC6` ESD protection | `BOOT` (`GPIO 0`) + `RST` (`EN`) micro-tact buttons |

### 5.2 Node B — Comms, Audio & Vision (`ESP32-S3-WROOM-1-N16R8`, Wi-Fi ON)
Matches `firmware/node_b_comms/src/pins.h`:

| Function | GPIO | Net / Destination | Notes |
|---|---|---|---|
| Camera (`OV2640` 24-pin FPC) | `4, 5` | `SIOD, SIOC` (4.7kΩ pull-ups to 3.3V) | Freenove ESP32-S3-CAM compatible pinout |
| Camera Sync/Clock | `6, 7, 15, 13` | `VSYNC, HREF, XCLK, PCLK` | 22Ω series resistor on `XCLK`/`PCLK` |
| Camera Data D0–D7 | `11, 9, 8, 10, 12, 18, 17, 16` | `Y2..Y9` → 24-pin 0.5mm FPC | `PWDN` = GND; `RESET` = 10kΩ to 3.3V + 100nF; dedicated 2.8V & 1.2V LDOs |
| Mic (`INMP441`, I2S0) | `39, 40, 41` | `SCK, WS, SD` → 5-pin `JST-SH` (3.3V, GND, SCK, WS, SD) | Off-board cable so mic mounts away from motor/speaker noise |
| Amp (`MAX98357A` / `NS4168`) | `1, 2, 42` | `BCLK, LRC, DIN` → Onboard I2S amp → 2-pin `JST-PH` speaker | Powered by 5V rail (100µF + 10µF + 100nF decoupling); 4Ω 3W speaker |
| Inter-ESP32 UART1 | `47 (TX), 21 (RX)` | Crossed to Node A `RX=7, TX=47` (1 Mbps, 8N1) | Shared solid ground return on Layer 2 |
| Spare Expansion | `14, 38` | 4-pin `JST-SH` (3.3V, GND, IO14, IO38) | Future sensors / status LED |
| USB-C Port B | `19 (D-), 20 (D+)` | Native USB + `USBLC6-2SC6` ESD protection | `BOOT` (`GPIO 0`) + `RST` (`EN`) micro-tact buttons |

### 5.3 Power Tree (1S LiPo + Dual USB-C)
- **Dual USB-C Input OR-ing:** Port A VBUS and Port B VBUS each have 5.1kΩ CC1/CC2 pulldown resistors and feed a shared `VBUS_5V` node through dual ideal diodes (e.g., `LM66200`) or low-Vf Schottky diodes (`SS34` / `B5819W`) to prevent back-feeding between ports.
- **High-Current Battery Input (`XT30PW-M`):** Board-mount keyed `XT30PW-M` connector (15A+ continuous, impossible to reverse-plug) for a 1S 3.7V LiPo pack (target 1800–3000 mAh pouch or single 18650 cell). Includes an onboard 1S protection IC (`DW01A` + dual N-MOSFET `FS8205A` or parallel pair) as a safety net for unprotected cells.
- **1S LiPo Charger + Power Path:** 1.5A switching or linear LiPo charger with integrated power-path (e.g., `BQ24074` / `BQ25895`, with programmable charge-current resistor defaulted to 1A–1.5A for safe charging of ≥1500 mAh cells).
- **Logic-Level External Power Switch (2-pin `JST-SH`):** Does **not** carry high-current `VBAT`. Instead, pulls the enable pins of the 5V boost (`SYS_5V`) and battery-to-3.3V path:
  - **Switch OFF + USB-C plugged in:** LiPo charges normally, and both ESP32-S3s receive 3.3V logic power from USB-C for flashing/debugging while the 5V motor/servo rail remains **disabled** (safe bench flashing without wheels spinning).
  - **Switch ON:** Full system enabled (5V/3A+ motor/servo/amp boost + 3.3V/2A logic rail).
- **5V / 3A+ Boost Converter (`SYS_5V`):** Synchronous boost IC (e.g., `TPS61088` or `MP3429`) powering `TB6612FNG` VM, 2x servos, and the I2S speaker amp. Minimum 220µF–470µF low-ESR bulk capacitance near motor/servo connectors.
- **3.3V / 2A Rail (`SYS_3V3`):** High-efficiency synchronous buck-boost converter (e.g., `TPS63020`) or buck from `VSYS` powering both ESP32-S3 modules (peak Wi-Fi TX + dual-core spikes), display, IMU, ToF, cliff sensors, and mic.
- **Camera LDOs:** Dedicated `2.8V` (`XC6206P282MR`) and `1.2V` (`XC6206P122MR`) low-noise LDOs fed from `SYS_3V3` for `OV2640`.

---

## 6. PCB Stackup, Layout & Mechanical Constraints

- **Target Dimensions:** ~**75 mm × 60 mm** (~**2.95 in × 2.36 in** — roughly credit-card footprint; 3D-printed shell CAD will be designed around this board). Includes 4x M2.5 mounting holes at corners with 5 mm keep-out rings.
- **Layer Stackup (4-Layer, Single-Sided PCBA, JLCPCB JLC04161H-7628 or 3313):**
  - **L1 (Top):** All SMD components, both `ESP32-S3-WROOM-1` modules, edge connectors, USB-C ports, buttons (single-sided PCBA to avoid double-sided assembly surcharges).
  - **L2 (Inner 1):** Solid uninterrupted **GND** plane (critical for 1 Mbps UART, 40 MHz SPI, DVP camera, and RF).
  - **L3 (Inner 2):** Power pours (`SYS_3V3`, `SYS_5V`, `VBAT`) with isolated high-current motor return path.
  - **L4 (Bottom):** Routing overflow, silkscreen pinout legend, and test points only (no SMD parts).
- **RF Antenna Keep-Out:** Node B's `ESP32-S3-WROOM-1` PCB antenna MUST overhang the board edge (or have a full 4-layer copper keep-out underneath and 15 mm clearance from motors/battery). Node A's Wi-Fi is disabled in firmware, so its placement is flexible.
- **Edge Connector Grouping (for clean 3D-printed shell cable routing):**
  - **Rear edge:** USB-C Port A, USB-C Port B (annotated `A` and `B` on silkscreen + 3D-printed shell), `XT30PW-M` battery input, 2-pin `JST-SH` logic power switch header.
  - **Front edge:** 15-pin Display FPC ZIF (+ optional 7-pin `JST-SH`), 24-pin `OV2640` Camera FPC, 4-pin Qwiic `VL53L0X` I2C `JST-SH`, 5-pin `INMP441` Mic `JST-SH`.
  - **Left & Right edges:** Left/Right TT Motor `JST-PH`, 4x Cliff Sensor 3-pin `JST-SH`, 2x Servo 2.54mm headers, Speaker 2-pin `JST-PH`, Pet Touch 3-pin `JST-SH`.

---

## 7. What's Left to the Builder / Schematic Engineer

1. Exact passive values, compensation networks, and inductor selection per the chosen 5V boost (`TPS61088`/`MP3429`), 3.3V regulator, and LiPo charger datasheets — selecting **JLCPCB Basic Parts** wherever possible to minimize extended-part fees.
2. Verifying the exact **15-pin FPC pinout** (pin 1 orientation, top-contact vs. bottom-contact ZIF, 0.5mm vs. 1.0mm pitch) against the physical Lonely Binary `LB_TFT_18` ribbon before ordering Rev 1.
3. Adding optional 0Ω jumper resistors on `UART1` (`TX`/`RX`) and `SYS_3V3` power rails for easy Rev 1 bring-up and current measurement.
4. Adding a PlatformIO build environment (`esp32s3_node_a_st7735` or flag in `firmware/node_a_body/platformio.ini`) so Node A can drive the 15-pin `ST7735` display directly in addition to `GC9A01`.
