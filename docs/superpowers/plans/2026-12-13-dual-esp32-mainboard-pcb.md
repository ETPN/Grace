# Grace Dual-ESP32-S3 Mainboard PCB Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Produce the complete JLCPCB-ready hardware design package (structured pin map, BOM with cost breakdown, connector/layout/bring-up guides, automated pin-invariant verifier) and the Node A `ST7735` 15-pin FPC firmware target so the Grace Dual-ESP32-S3 Mainboard Rev 1 can be captured in EasyEDA/KiCad, ordered via JLCPCB PCBA, and flashed cleanly.

**Architecture:** All hardware pin assignments live in a single machine-readable source of truth (`hardware/grace_mainboard_v1/pin_map.json`) validated by `pytest` against `firmware/node_a_body/src/pins.h` and `firmware/node_b_comms/src/pins.h`. The PCB documentation (`BOM.csv`, `CONNECTORS.md`, `LAYOUT_GUIDE.md`, `BRINGUP_CHECKLIST.md`) defines exact JLCPCB single-sided 4-layer PCBA parts and mechanical coordinates, while `firmware/node_a_body` adds an `esp32s3_node_a_st7735` PlatformIO environment for the 15-pin FPC `1.8" 128×160 ST7735` display alongside existing `GC9A01` targets.

**Tech Stack:** JSON/CSV/Markdown hardware specs, Python 3 + `pytest` (hardware invariant verification), PlatformIO (`espressif32@^6.9.0`, `TFT_eSPI`, `LVGL 8.4`) for `node_a_body`.

**Spec:** `docs/superpowers/specs/2026-12-13-dual-esp32-mainboard-pcb-design.md`

## Global Constraints
- **MCU pair:** Two identical `ESP32-S3-WROOM-1-N16R8` modules (Node A Wi-Fi OFF; Node B Wi-Fi ON).
- **Forbidden ESP32-S3 GPIOs:** `0, 3, 26-37, 43, 44, 45, 46, 48` (and `19, 20` reserved exclusively for native USB-C D-/D+).
- **UART1 Crossover:** `Node A TX=47 -> Node B RX=21` and `Node B TX=47 -> Node A RX=7` at `1000000` baud.
- **PCB Envelope:** ~`75 mm × 60 mm` (`2.95" × 2.36"`), 4-layer (`L1` Top SMD, `L2` solid GND, `L3` Power pours, `L4` routing/silkscreen), single-sided JLCPCB PCBA.
- **Power:** Dual USB-C (`A` and `B`) OR-ed into `VBUS_5V` without back-feeding; `XT30PW-M` 1S LiPo input + `DW01A` protection fallback; logic-level 2-pin `JST-SH` power switch (charges & flashes when OFF, 5V motor rail gated OFF); `5V/3A+` boost + `3.3V/2A` logic rail + `2.8V`/`1.2V` camera LDOs.
- **Verification Gates:** `pytest` passes all hardware invariant checks; `pio run` compiles `esp32_wroom_node_a`, `esp32s3_node_a`, and `esp32s3_node_a_st7735` cleanly.

## Review Focus
1. **Forbidden GPIO leakage:** Any peripheral accidentally routed to ESP32-S3 Octal PSRAM (`33-37`), strapping (`0, 3, 45, 46`), or UART0 (`43, 44`) pins — pinned by `test_no_forbidden_gpios` in Task 1.
2. **UART1 straight-through wiring bug:** Routing `TX->TX` instead of `TX->RX` between Node A (`47/7`) and Node B (`47/21`) — pinned by `test_uart1_crossover` in Task 1.
3. **Header-to-PCB pin drift:** `pin_map.json` diverging from `firmware/node_a_body/src/pins.h` or `firmware/node_b_comms/src/pins.h` — pinned by `test_pin_map_matches_firmware_headers` in Task 1.
4. **Connector polarity / pin-order mismatch:** Qwiic I2C (`GND, 3V3, SDA, SCL`), 3-pin Pet Touch (`3.3V, GND, SIG`), and `XT30PW-M` polarity — pinned by `test_connector_standards` in Task 1.
5. **Display driver regression:** Adding `ST7735` support to `node_a_body` breaking existing `GC9A01` 240×240 builds — pinned by compiling all three `node_a_body` PlatformIO environments in Task 3.

---

### Task 1: Machine-Readable Pin Map & Automated Hardware Invariant Verifier

**Files:**
- Create: `hardware/grace_mainboard_v1/pin_map.json`
- Create: `hardware/grace_mainboard_v1/tests/test_pcb_invariants.py`

**Interfaces:**
- Consumes: `firmware/node_a_body/src/pins.h`, `firmware/node_b_comms/src/pins.h`
- Produces: `hardware/grace_mainboard_v1/pin_map.json` (canonical JSON schema with `node_a.gpios`, `node_b.gpios`, `uart1_links`, `connectors`) verified by `pytest`.

- [ ] **Step 1: Write the failing hardware invariant test suite**

Create `hardware/grace_mainboard_v1/tests/test_pcb_invariants.py` with tests:
- `test_no_forbidden_gpios()` — asserts no non-USB pin in `pin_map.json` uses `{0, 3, 19, 20, 26..37, 43, 44, 45, 46, 48}` and USB uses `{19, 20}` only.
- `test_no_duplicate_gpios_per_node()` — asserts no unintended GPIO collisions (allowing documented `SERVO_LIFT`/`MOOD_LEDS` mutual exclusion on `Node A GPIO 38`).
- `test_uart1_crossover()` — asserts `node_a.PIN_UART1_TX == 47` connects to `node_b.PIN_UART1_RX == 21` and `node_b.PIN_UART1_TX == 47` connects to `node_a.PIN_UART1_RX == 7`.
- `test_pin_map_matches_firmware_headers()` — regex-parses `constexpr int PIN_* = N;` from `firmware/node_a_body/src/pins.h` (ESP32-S3 block) and `firmware/node_b_comms/src/pins.h` and asserts 100% equality with `pin_map.json`.
- `test_connector_standards()` — asserts Qwiic I2C connector is 4-pin `["GND", "3V3", "SDA", "SCL"]`, Pet Touch is 3-pin `["3V3", "GND", "SIG"]`, Battery is `XT30PW-M`, and Display has both `15-pin FPC` and optional `7-pin JST-SH`.

- [ ] **Step 2: Run pytest to verify it fails**

Run: `pytest hardware/grace_mainboard_v1/tests/test_pcb_invariants.py -v`
Expected: FAIL (`FileNotFoundError` for `pin_map.json`).

- [ ] **Step 3: Create `hardware/grace_mainboard_v1/pin_map.json`**

Populate all Node A and Node B GPIO assignments, UART1 crossover links, power rails, and all 18 edge connectors matching the approved spec verbatim.

- [ ] **Step 4: Run pytest to verify all invariants pass**

Run: `pytest hardware/grace_mainboard_v1/tests/test_pcb_invariants.py -v`
Expected: 5 passed.

- [ ] **Step 5: Commit**

```bash
git add hardware/grace_mainboard_v1/pin_map.json hardware/grace_mainboard_v1/tests/test_pcb_invariants.py
git commit -m "feat(hw): add Grace Dual-ESP32-S3 mainboard pin map and invariant tests"
```

---

### Task 2: JLCPCB-Ready BOM, Connector Spec, Layout & Bring-Up Guides

**Files:**
- Create: `hardware/grace_mainboard_v1/BOM.csv`
- Create: `hardware/grace_mainboard_v1/CONNECTORS.md`
- Create: `hardware/grace_mainboard_v1/LAYOUT_GUIDE.md`
- Create: `hardware/grace_mainboard_v1/BRINGUP_CHECKLIST.md`

**Interfaces:**
- Consumes: `hardware/grace_mainboard_v1/pin_map.json`, `docs/superpowers/specs/2026-12-13-dual-esp32-mainboard-pcb-design.md`
- Produces: Complete EasyEDA/KiCad schematic & JLCPCB PCBA handoff package.

- [ ] **Step 1: Author `hardware/grace_mainboard_v1/BOM.csv`**

Include columns `Designator,Part,Value_Spec,Package,JLCPCB_Tier,Qty,Est_Unit_USD,Notes` covering dual `ESP32-S3-WROOM-1-N16R8`, `TB6612FNG`, `MAX98357A`/`NS4168`, `MPU-6500`, `TPS61088` (5V/3A+ boost), `TPS63020` (3.3V/2A buck-boost), `BQ24074` (1S power-path charger), `DW01A` + `FS8205A` protection, `LM66200` / `SS34` USB OR-ing, `XC6206` 2.8V/1.2V camera LDOs, `USBLC6-2SC6` ESD diodes, `XT30PW-M`, dual USB-C, 15-pin & 24-pin FPC ZIF sockets, all `JST-PH`/`JST-SH`/servo connectors, and JLCPCB Basic passives.

- [ ] **Step 2: Author `hardware/grace_mainboard_v1/CONNECTORS.md`**

Document exact pin-by-pin wiring tables, mating plug part numbers, cable gauge recommendations, and pre-order verification notes (including verifying 15-pin `LB_TFT_18` FPC pin-1 orientation and top/bottom contact).

- [ ] **Step 3: Author `hardware/grace_mainboard_v1/LAYOUT_GUIDE.md` and `BRINGUP_CHECKLIST.md`**

Include the `75 × 60 mm` (`2.95" × 2.36"`) board outline, 4x M2.5 mounting hole grid, USB-C `A`/`B` rear-edge spacing for 3D-printed shell cutouts, 4-layer stackup, Node B RF keep-out, star ground/motor isolation, and a step-by-step smoke-test sequence (visual inspection → resistance check → USB-only 3.3V bring-up → flash A & B → 1S battery + 5V boost verification).

- [ ] **Step 4: Verify BOM CSV parses cleanly and matches `pin_map.json` connectors**

Run: `python -c "import csv; rows=list(csv.DictReader(open('hardware/grace_mainboard_v1/BOM.csv'))); assert len(rows) >= 25; print('BOM rows:', len(rows))"`
Expected: `BOM rows: <N>` with exit code 0.

- [ ] **Step 5: Commit**

```bash
git add hardware/grace_mainboard_v1/BOM.csv hardware/grace_mainboard_v1/CONNECTORS.md hardware/grace_mainboard_v1/LAYOUT_GUIDE.md hardware/grace_mainboard_v1/BRINGUP_CHECKLIST.md
git commit -m "docs(hw): add JLCPCB BOM, connector tables, layout guide, and bring-up checklist"
```

---

### Task 3: Add Node A 15-Pin FPC `ST7735` Firmware Build Target (`esp32s3_node_a_st7735`)

**Files:**
- Modify: `firmware/node_a_body/platformio.ini`
- Modify: `firmware/node_a_body/src/eyes_lvgl.cpp` (if hardcoded to 240×240 instead of `TFT_WIDTH`/`TFT_HEIGHT`)

**Interfaces:**
- Consumes: `firmware/node_a_body/src/pins.h` (`esp32s3_node_a` SPI2 pins `10..14, 21`)
- Produces: Working PlatformIO build target `esp32s3_node_a_st7735` for the 15-pin FPC `1.8" 128×160 ST7735` display on the custom mainboard.

- [ ] **Step 1: Inspect `firmware/node_a_body/src/eyes_lvgl.cpp` for display resolution & rotation assumptions**

Read `firmware/node_a_body/src/eyes_lvgl.cpp` to check whether eye geometry scales cleanly to `160×128` landscape (`TFT_ROTATION=3`) or uses fixed `240` constants.

- [ ] **Step 2: Add `[env:esp32s3_node_a_st7735]` to `firmware/node_a_body/platformio.ini`**

Extend `esp32s3_node_a` with `-DST7735_DRIVER=1`, `-DST7735_BLACKTAB=1`, `-DTFT_INVERSION_ON=1`, `-DTFT_WIDTH=128`, `-DTFT_HEIGHT=160`, `-DSPI_FREQUENCY=30000000`, `-DTFT_ROTATION=3` (removing `-DGC9A01_DRIVER=1`), keeping SPI pins `CS=10, MOSI=11, SCLK=12, DC=13, RST=14, BL=21`.

- [ ] **Step 3: Scale LVGL eye layout dynamically in `eyes_lvgl.cpp` (only if needed)**

Ensure both `240×240` (`GC9A01`) and `160×128` (`ST7735` landscape) render centered, proportionate eyes without clipping.

- [ ] **Step 4: Compile all three `node_a_body` PlatformIO environments**

Run: `pio run -d firmware/node_a_body -e esp32_wroom_node_a -e esp32s3_node_a -e esp32s3_node_a_st7735`
Expected: All three environments build with `SUCCESS` and 0 errors.

- [ ] **Step 5: Commit**

```bash
git add firmware/node_a_body/platformio.ini firmware/node_a_body/src/eyes_lvgl.cpp
git commit -m "feat(node_a): add esp32s3_node_a_st7735 build target for 15-pin FPC display"
```
