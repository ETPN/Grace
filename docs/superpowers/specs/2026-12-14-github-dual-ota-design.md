# Grace Full Dual-Node GitHub OTA — Design Spec

**Date:** 2026-12-14  
**Status:** Approved  
**Repository:** `https://github.com/ETPN/Grace` (public)

## Intent & Why
Allow Grace robots (both Dual-ESP32 and Single-ESP32 builds) to check for and install firmware updates directly from GitHub Releases over Wi-Fi via `http://grace.local`, without needing USB cables or manual `.bin` downloads.

## Approaches Considered
1. **GitHub Releases `manifest.json` + Application-Level UART1 OTA for Node A (Picked):** Uses `https://github.com/ETPN/Grace/releases/latest/download/manifest.json` (no API rate limits, zero tokens for public repo). Node B updates Node A first by downloading Node A's matching `.bin` into 8 MB PSRAM, verifying SHA-256, and streaming base64 NDJSON chunks with per-chunk ACK/retry over the existing 1 Mbps UART1 link (~15 s), then self-updates over HTTPS. Requires **zero extra wires** and keeps Wi-Fi completely OFF on Node A.
2. **Hardware Bootloader UART Flashing (`EN`/`GPIO0` + UART0):** Rejected because it requires extra control wires and UART0 wiring that don't exist on current prototypes.
3. **Node B-only OTA:** Rejected because full dual-node OTA is needed for complete hands-free updates.

## Constraints & Architecture
- **Firmware identity:** Every PlatformIO environment embeds `-DFW_VERSION=\"...\"` and `-DFW_TARGET=\"<env>\"`.
- **Node A reporting:** `stat` heartbeat adds optional `fw` and `target` fields (`protocol/schema.json`, `node_a_body`, `node_b_comms`, `relay/server.py` synced).
- **UART1 OTA Protocol (`1000000` baud NDJSON):**
  - `Node B -> Node A`:
    - `{"t":"cmd","seq":N,"op":"ota_begin","size":B,"sha256":"<64hex>"}` (halts motors immediately, calls `Update.begin(size)`)
    - `{"t":"cmd","seq":N,"op":"ota_chunk","idx":I,"data":"<base64>"}` (up to 384 raw bytes = 512 base64 chars, fits inside 768-byte RX line buffer; writes to `Update`)
    - `{"t":"cmd","seq":N,"op":"ota_end"}` (verifies SHA-256 + `Update.end(true)`, sends ACK, reboots)
    - `{"t":"cmd","seq":N,"op":"ota_abort"}` (calls `Update.abort()`, resumes normal operation)
  - `Node A -> Node B`:
    - `{"t":"ota","ok":true,"idx":I,"msg":"..."}` (ACK/NACK for begin/chunk/end; `idx=-1` for begin, `idx=-2` for end)
- **Node B OTA Manager (`grace_ota.h/.cpp`):**
  - Endpoints: `GET /api/ota/status`, `POST /api/ota/check`, `POST /api/ota/install` (background FreeRTOS task so HTTP portal stays responsive and displays live progress).
  - Order: Update Node A first (if detected & outdated), wait for ACK/reboot, then update Node B (if outdated) and reboot. Single-ESP32 builds (`LOCAL_EYES_ENABLED=1`) skip Node A automatically.
  - Safety: SHA-256 verified before flashing Node A and during streaming of Node B; motors stopped before OTA; manual user trigger in `http://grace.local` (never silent mid-drive reboot).
- **GitHub Actions (`.github/workflows/release.yml`):** On `v*` tag push (or manual `workflow_dispatch`), builds all 5 PlatformIO environments, generates `manifest.json` with SHA-256 hashes and download URLs, and publishes a GitHub Release on `ETPN/Grace`.
