# Changelog

All notable changes to **OBS Streamer Suite** will be documented in this file.

## [1.0.0] - 2026-12-02

### Added
- **Unified MIT-Licensed Streamer Suite Repository**: Consolidated the Xiaomi Mi Band 9 Pro Android BLE heart-rate companion (`android/`), local OBS relay & real-time overlay server (`overlay/server.mjs`), adaptive 9-slice camera frame workbench (`/cam`), and an original MIT native Windows Raw Input visualizer (`/input`).
- **Original Win32 Raw Input Agent (`native/rawinput-agent/`)**: Zero-dependency C++17 capture agent using documented `RegisterRawInputDevices` (`RIDEV_INPUTSINK`) instead of global `WH_KEYBOARD_LL`/`WH_MOUSE_LL` hooks, featuring ScanCode Set 1 normalization, key-repeat deduplication, simultaneous mouse button/wheel decoding, throttled ~30Hz movement vector sampling, `--stdout` NDJSON streaming, loopback `/ws-input` WebSocket transport, desktop isolation diagnostics (`WinSta0\Default` vs sandboxed desktops), and `--self-test`.
- **Interactive Input Overlay (`/input` & `/input?obs=1`)**: Real-time customizable FPS slanted (`wasd-minimal`, `ow-combat`, `moba-skill`, `compact-keys`) keyboard + 5-button/wheel vector mouse overlay with 5 themes, KPS/APM telemetry, BPM high-heart-rate glow sync, and instant WebSocket config sync to OBS Browser Sources.
- **Engineering & CI Tooling**: Added `install.ps1`, `install.sh`, `start-suite.bat`, `scripts/verify_repo.py`, Python/Node/C++/Android test suites, and multi-job `.github/workflows/ci.yml`.
