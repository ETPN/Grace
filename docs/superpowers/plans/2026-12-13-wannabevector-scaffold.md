# WannaBeVector — 4-Milestone Implementation Plan

1. **Milestone 1 — Protocol & Scaffolding:** Initialize Git (`main`, `origin` -> `ETPN/WannaBeVector`), `.gitignore`, `LICENSE` (MIT), `AGENTS.md`, `README.md`, `protocol/schema.json`, PlatformIO configs, and `pins.h` / `config.h` with compile-time forbidden-GPIO checks.
2. **Toolchain Setup:** Create `.venv` (Python relay + `pytest`) and `.pio-venv` (PlatformIO CLI).
3. **Milestone 2 — Node A Firmware (`firmware/node_a_body`):** FreeRTOS tasks (`task_safety` @ 100 Hz highest priority, `task_uart` @ 1 Mbps, `task_eyes` LVGL 8-mood procedural eyes, `task_pet_bt` offline behavior tree), verified with `pio run`.
4. **Milestone 3 — Node B Firmware (`firmware/node_b_comms`):** I2S0 `INMP441` 16 kHz capture, I2S1 `MAX98357A` 24 kHz playback, `OV2640` 320x240 JPEG capture, WebSocket client, and UART1 bridge, verified with `pio run`.
5. **Milestone 4 — Python Gemini Live Relay (`relay/`):** `tools.py`, `server.py` (with `fallback_local_llm()` hook), and `tests/test_relay.py` verified with `pytest`.
