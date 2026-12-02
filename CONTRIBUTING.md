# 贡献指南 / Contributing Guide

感谢参与 **OBS Streamer Suite** 开发与维护！本仓库采用 **MIT License** 开源，请共同遵守以下工程约束：

## 1. 模块边界 / Module Boundaries

- **`native/rawinput-agent/`**：纯自研 Win32 C++17 原生键鼠采集代理，仅使用标准 `RegisterRawInputDevices` (`RIDEV_INPUTSINK`) 等公开 API。**严禁引入任何 GPL 代码/资产，也严禁绕过或修改游戏反作弊驱动。**
- **`overlay/`**：纯原厂 Node.js（无外部 npm 依赖）HTTP / WebSocket / SSE / UDP 服务与三套 OBS 浏览器透明源（`/` 心率、`/cam` 摄像头边框、`/input` 键鼠映射），核心输入状态下沉到 `overlay/lib/input-hub.mjs`。
- **`android/`**：小米手环 9 Pro 心率 Companion Android 客户端（BLE 直连心率广播 + 局域网 / `/ws-relay` 双向推流）。禁止提交 `keystore/`、`keystore.properties`、`local.properties` 或 `.apk`。
- **`scripts/` & `tests/`**：统一工程校验门禁、Manifest 发布助手与跨端回归测试。

## 2. 编码规范 / Code Style

- 缩进与换行统一遵循 `.editorconfig`（Python 4 空格，JS/HTML/JSON/YAML 2 空格，UTF-8）。
- Python 工具脚本需无未使用导入与语法错误，通过 `scripts/verify_repo.py` 与 `unittest`。
- Node 服务脚本保持零外部依赖与低延迟内存队列约束，改动后须通过 `node --check` 与 `node --test`。
- 原生 C++ 源码须通过 MSVC `/W4` 与 GCC `-Wall -Wextra -Werror` 编译。

## 3. 提交前自检 / Pre-Push Self-Check

```powershell
python -m compileall -q scripts tests
python scripts/verify_repo.py
python -m unittest discover -s tests -v
node --check overlay/lib/input-hub.mjs
node --check overlay/server.mjs
node --test tests/test_server_and_input.mjs
.\scripts\build_native.ps1 -RunSelfTest
cd android && .\gradlew.bat testDebugUnitTest --no-daemon
```
