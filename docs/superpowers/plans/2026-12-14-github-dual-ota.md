# Grace Full Dual-Node GitHub OTA Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add end-to-end GitHub Releases OTA updates for all 5 Grace firmware targets, including zero-extra-wire Node A flashing over the existing 1 Mbps UART1 link from Node B's PSRAM, plus a GitHub Actions release workflow and `http://grace.local` UI controls.

**Architecture:** A GitHub Actions workflow builds all 5 PlatformIO targets on `v*` tags and publishes `.bin` artifacts + `manifest.json` to `ETPN/Grace` Releases. Node A embeds `FW_VERSION`/`FW_TARGET`, reports them in `stat`, and implements an NDJSON UART1 `Update` receiver (`ota_begin`/`ota_chunk`/`ota_end`/`ota_abort` -> `ota` ACK). Node B adds `grace_ota.h/.cpp` to fetch `manifest.json`, update Node A first over UART1 (via PSRAM + SHA-256 verification), then self-update over HTTPS, controlled via `/api/ota/*` in `setup_portal.cpp`.

**Tech Stack:** Arduino-ESP32 (`Update.h`, `HTTPClient`, `WiFiClientSecure`, `mbedtls/sha256.h`, `mbedtls/base64.h`), ArduinoJson v7, PlatformIO, GitHub Actions, Python `pytest` + JSON Schema.

**Spec:** `docs/superpowers/specs/2026-12-14-github-dual-ota-design.md`

## Global Constraints
- **Repository:** `https://github.com/ETPN/Grace` (public; manifest URL `https://github.com/ETPN/Grace/releases/latest/download/manifest.json`).
- **Node A Wi-Fi OFF:** Node A must never enable Wi-Fi; all OTA data arrives over existing 1 Mbps UART1 (`PIN_UART1_TX`/`RX` unchanged).
- **Protocol Sync:** `protocol/schema.json`, `firmware/node_a_body`, `firmware/node_b_comms`, and `relay/server.py` must stay in sync for new `ota_*` commands, `ota` ACK packet, and optional `fw`/`target` on `stat`.
- **Line buffer limit:** Node A `rx_line` is `768` bytes — `ota_chunk` raw payload must be `<= 384` bytes (`<= 512` base64 chars) so the full JSON line stays comfortably under `600` bytes.
- **Verification Gates:** `pio run` compiles all environments in both `firmware/node_a_body` and `firmware/node_b_comms`; `pytest` passes in `relay/`.

## Review Focus
1. **UART1 line overflow during `ota_chunk`:** Chunk payload exceeding `rx_line[768]` would silently drop lines and stall OTA — pinned by `384`-byte chunk cap and schema `maxLength: 520` in Task 1 & Task 2.
2. **Corrupt firmware flashed to Node A or Node B:** Truncated HTTPS download or bit-flip over UART1 must never commit a bad image — pinned by end-to-end SHA-256 verification on both Node B (before streaming) and Node A (before `Update.end(true)`) in Task 2 & Task 3.
3. **Motors left running during Node A OTA:** `ota_begin` must immediately call `motion_stop()` and suppress drive commands while OTA is active — pinned in Task 2.
4. **Protocol schema / relay breakage:** Relay receiving `{"t":"ota",...}` or `stat` with `fw`/`target` must not crash or fail schema validation — pinned by `pytest` tests in Task 1.
5. **Dual-node vs. Single-ESP32 target mismatch:** Single-ESP32 builds (`LOCAL_EYES_ENABLED=1`) must never block waiting for a non-existent Node A — pinned by `grace_ota` Node A presence detection in Task 3.

---

### Task 1: Protocol Schema Sync, Version Macros & Relay Tests

**Files:**
- Modify: `protocol/schema.json`
- Modify: `relay/server.py`
- Modify: `relay/tests/test_relay.py`
- Modify: `firmware/node_a_body/platformio.ini`
- Modify: `firmware/node_b_comms/platformio.ini`

**Interfaces:**
- Produces:
  - `protocol/schema.json` definitions: `cmd_ota_begin`, `cmd_ota_chunk`, `cmd_ota_end`, `cmd_ota_abort`, `ota_ack`, plus optional `fw` & `target` on `stat_heartbeat`.
  - Build flags `-DFW_VERSION=\"0.2.0\"` and `-DFW_TARGET=\"<env_name>\"` in every PlatformIO environment.

- [ ] **Step 1: Add failing relay test for new `stat` (`fw`/`target`) and `ota` packets in `relay/tests/test_relay.py`**

Assert that `protocol/schema.json` validates `cmd_ota_begin`, `cmd_ota_chunk`, `cmd_ota_end`, `cmd_ota_abort`, `ota_ack`, and `stat` with `fw` + `target`, and that `relay/server.py` stores `fw`/`target` on `last_stat` and ignores/records `{"t":"ota",...}` without error.

- [ ] **Step 2: Run pytest to verify the new test fails**

Run: `.venv\Scripts\pytest.exe relay/tests/test_relay.py -v`
Expected: FAIL on missing schema definitions.

- [ ] **Step 3: Update `protocol/schema.json`, `relay/server.py`, and both `platformio.ini` files**

Add the 5 OTA message definitions + optional `fw`/`target` on `stat_heartbeat` to `protocol/schema.json`; handle `t == "ota"` cleanly in `relay/server.py`; add `-DFW_VERSION=\"0.2.0\"` and `-DFW_TARGET=\"...\"` to all 5 PlatformIO environments.

- [ ] **Step 4: Run pytest to verify all relay tests pass**

Run: `.venv\Scripts\pytest.exe relay/tests/test_relay.py -v`
Expected: PASS (all tests green).

- [ ] **Step 5: Commit**

```bash
git add protocol/schema.json relay/server.py relay/tests/test_relay.py firmware/node_a_body/platformio.ini firmware/node_b_comms/platformio.ini
git commit -m "feat(protocol): add dual-node OTA UART packets and firmware version/target flags"
```

---

### Task 2: Node A UART1 OTA Receiver & Version Reporting

**Files:**
- Create: `firmware/node_a_body/src/uart_ota.h`
- Create: `firmware/node_a_body/src/uart_ota.cpp`
- Modify: `firmware/node_a_body/src/uart_link.cpp`

**Interfaces:**
- Consumes: `motion_stop()`, `eyes_show_text()`, `Update.h`, `mbedtls/base64.h`, `mbedtls/sha256.h`
- Produces:
  - `bool uart_ota_is_active()`
  - `void uart_ota_handle_begin(uint32_t size, const char* sha256_hex)`
  - `void uart_ota_handle_chunk(int32_t idx, const char* b64_data)`
  - `void uart_ota_handle_end()`
  - `void uart_ota_handle_abort()`
  - `void uart_ota_tick()` (10-second inactivity timeout auto-aborts stalled OTA)

- [ ] **Step 1: Implement `firmware/node_a_body/src/uart_ota.h` and `uart_ota.cpp`**

Implement `Update.begin(size)`, streaming SHA-256 (`mbedtls_sha256_context`), base64 decode (`mbedtls_base64_decode`), `Update.write()`, `Update.end(true)`, `motion_stop()`, eye progress text (`Updating A: XX%`), JSON ACK replies (`{"t":"ota","ok":...,"idx":...,"msg":...}`), and clean reboot 250 ms after `ota_end` ACK.

- [ ] **Step 2: Wire `uart_ota_*` and `fw`/`target` into `firmware/node_a_body/src/uart_link.cpp`**

Include `fw` (`FW_VERSION`) and `target` (`FW_TARGET`) in `send_stat_heartbeat()`; dispatch `ota_begin`, `ota_chunk`, `ota_end`, `ota_abort` in `handle_command_line()`; reject `drive` commands while `uart_ota_is_active()`; call `uart_ota_tick()` in `task_uart()`.

- [ ] **Step 3: Compile both Node A environments**

Run: `pio run -d firmware/node_a_body -e esp32_wroom_node_a -e esp32s3_node_a`
Expected: Both environments compile with `SUCCESS`.

- [ ] **Step 4: Commit**

```bash
git add firmware/node_a_body/src/uart_ota.h firmware/node_a_body/src/uart_ota.cpp firmware/node_a_body/src/uart_link.cpp
git commit -m "feat(node_a): add UART1 OTA receiver with SHA-256 verification and version heartbeat"
```

---

### Task 3: Node B GitHub OTA Manager (`grace_ota`) & Portal UI

**Files:**
- Create: `firmware/node_b_comms/src/grace_ota.h`
- Create: `firmware/node_b_comms/src/grace_ota.cpp`
- Modify: `firmware/node_b_comms/src/setup_portal.cpp`
- Modify: `firmware/node_b_comms/src/main.cpp`

**Interfaces:**
- Consumes: `uart_send_json_line()`, `uart_next_seq()`, `uart_send_say()`, `HTTPClient`, `WiFiClientSecure`, `Update.h`, `mbedtls/sha256.h`, `mbedtls/base64.h`
- Produces:
  - `void grace_ota_init()`
  - `void grace_ota_on_uart_line(const char* line)` (captures Node A `stat` `fw`/`target` and `ota` ACKs into a FreeRTOS queue/state)
  - `bool grace_ota_check_now(String& err_out)`
  - `bool grace_ota_start_install(String& err_out)` (spawns background FreeRTOS task: Node A over UART1 first if attached & outdated, then Node B self-update over HTTPS)
  - `String grace_ota_status_json()`

- [ ] **Step 1: Implement `firmware/node_b_comms/src/grace_ota.h` and `grace_ota.cpp`**

Implement HTTPS fetch of `https://github.com/ETPN/Grace/releases/latest/download/manifest.json` (following GitHub 302 redirects via `HTTPC_STRICT_FOLLOW_REDIRECTS`), semantic version comparison, PSRAM download + SHA-256 verification + 384-byte base64 UART1 chunk streaming with ACK wait & 3x retry for Node A, and streaming HTTPS + SHA-256 verification into `Update` for Node B.

- [ ] **Step 2: Hook `grace_ota_init()` and `grace_ota_on_uart_line()` in `firmware/node_b_comms/src/main.cpp`**

Feed incoming `Serial1` lines to `grace_ota_on_uart_line(uart_rx_buf)` before forwarding to portal/WS so `ota` ACKs and Node A `fw`/`target` are captured immediately.

- [ ] **Step 3: Add `/api/ota/status`, `/api/ota/check`, `/api/ota/install` and UI controls in `firmware/node_b_comms/src/setup_portal.cpp`**

Add a compact **GitHub OTA Updates** block inside the existing `Display, Backup & OTA Update` panel showing Node B & Node A current/latest versions, **Check GitHub** button, **Install Update** button, and live progress bar polling `/api/ota/status`.

- [ ] **Step 4: Compile all three Node B environments**

Run: `pio run -d firmware/node_b_comms -e esp32s3_node_b -e esp32s3_all_in_one -e esp32s3_lb_base`
Expected: All three environments compile with `SUCCESS`.

- [ ] **Step 5: Commit**

```bash
git add firmware/node_b_comms/src/grace_ota.h firmware/node_b_comms/src/grace_ota.cpp firmware/node_b_comms/src/setup_portal.cpp firmware/node_b_comms/src/main.cpp
git commit -m "feat(node_b): add GitHub Releases dual-node OTA manager and portal UI"
```

---

### Task 4: GitHub Actions Release Pipeline (`.github/workflows/release.yml`)

**Files:**
- Create: `.github/workflows/release.yml`
- Create: `scripts/build_ota_manifest.py`

**Interfaces:**
- Produces: GitHub Release on `ETPN/Grace` with 5 target `.bin` files + `manifest.json` matching `grace_ota.cpp`'s expected schema:
  ```json
  {
    "version": "0.2.0",
    "tag": "v0.2.0",
    "targets": {
      "esp32s3_node_b": { "url": "...", "sha256": "...", "size": 123456 }
    }
  }
  ```

- [ ] **Step 1: Create `scripts/build_ota_manifest.py`**

Accepts `--version`, `--tag`, `--repo ETPN/Grace`, `--dist-dir`, scans `<target>.bin` files, computes SHA-256 and byte sizes, and writes `manifest.json`.

- [ ] **Step 2: Create `.github/workflows/release.yml`**

Triggers on `push.tags: ['v*']` and `workflow_dispatch`; installs PlatformIO, overrides `FW_VERSION` to the tag version (stripping leading `v`), builds all 5 environments (`esp32_wroom_node_a`, `esp32s3_node_a`, `esp32s3_node_b`, `esp32s3_all_in_one`, `esp32s3_lb_base`), copies each `.pio/build/<env>/firmware.bin` to `dist/<env>.bin`, runs `scripts/build_ota_manifest.py`, and publishes via `softprops/action-gh-release@v2`.

- [ ] **Step 3: Test `scripts/build_ota_manifest.py` locally with a temporary dummy `.bin` and validate JSON output**

Run: `python scripts/build_ota_manifest.py --help` (and run a quick unit test in `relay/tests/test_relay.py` verifying manifest generation format).
Expected: Valid `manifest.json` with `version`, `tag`, and per-target `url`/`sha256`/`size`.

- [ ] **Step 4: Run full verification gates (`pio run` for both firmwares + `pytest`)**

Run: `pio run -d firmware/node_a_body` & `pio run -d firmware/node_b_comms` & `.venv\Scripts\pytest.exe relay/tests/test_relay.py -v`
Expected: All builds `SUCCESS` and all tests `PASS`.

- [ ] **Step 5: Commit**

```bash
git add .github/workflows/release.yml scripts/build_ota_manifest.py
git commit -m "ci: add GitHub Releases dual-node OTA firmware build workflow"
```
