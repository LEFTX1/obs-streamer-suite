<div align="center">

# OBS Streamer Suite

> **MIT 开源主播一体化桌面套件：小米手环 9 Pro 实时心率 + 矢量自适应摄像头框 + 原生 Windows Raw Input 键鼠映射**
>
> One PC Relay (`:3030`) · Three Transparent OBS Browser Sources (`/`, `/cam`, `/input`) · Android BLE Companion · Zero-GPL Native Win32 Raw Input

</div>

---

## 实机界面预览 · Visual Preview

<table>
  <tr>
    <td align="center" width="50%">
      <img src="docs/preview-heartrate.png" alt="小米手环 9 Pro 实时心率叠加与 6 套皮肤工作台" width="100%" /><br />
      <sub><strong>💓 实时心率叠加 &amp; 三态立绘工作台 (<code>/</code>)</strong><br />6 套 OBS 皮肤 · 三挡心率变色阈值 · 本地 CSV 持续时间线</sub>
    </td>
    <td align="center" width="50%">
      <img src="docs/preview-cam-frame.png" alt="9-Slice 矢量自适应摄像头边框工作台" width="100%" /><br />
      <sub><strong>📷 9-Slice 真矢量自适应摄像头框 (<code>/cam</code>)</strong><br />自由拖拽宽高不变形 · 锁定当前比例 · 等比缩放 · 联动心率变色</sub>
    </td>
  </tr>
  <tr>
    <td align="center" width="50%">
      <img src="docs/preview-rawinput.png" alt="原生 Windows Raw Input 键鼠实时映射工作台" width="100%" /><br />
      <sub><strong>⌨ 原生 Win32 Raw Input 键鼠映射 (<code>/input</code>)</strong><br />纯矢量斜切 FPS/技能预设 · 5 键鼠标与滚轮 · 100% 透明度预览与 KPS/APM</sub>
    </td>
    <td align="center" width="50%">
      <img src="docs/preview-android-companion.png" alt="MiBand Pulse Android 手机伴侣端实机截图" width="100%" /><br />
      <sub><strong>📱 Android 手机伴侣端 · MiBand Pulse (<code>v1.3.2</code>)</strong><br />BLE 0x180D 免 AuthKey 直连手环 9 Pro · 双向推流秒同步皮肤</sub>
    </td>
  </tr>
</table>

---

## 核心组件 / Suite Components

| 模块 | 访问地址（OBS 填 `?obs=1`） | 功能特性 |
| :--- | :--- | :--- |
| **💓 手环心率叠加** | `http://127.0.0.1:3030/?obs=1` | 小米手环 9 Pro 手机端 BLE 0x180D/0x2A37 免 AuthKey 直连 → `/ws-relay` 双向推流（适配 Clash/VPN 与 AP 隔离），含三态立绘、6 套主题、本地 CSV 持续心率时间线 |
| **📷 自适应摄像头框** | `http://127.0.0.1:3030/cam?obs=1` | 9-Slice 真矢量像素自适应边界、锁定当前比例、等比缩放、粗细/倒角/霓虹发光微调，网页拖拽改动实时联动 OBS，支持联动心率变色与 `?slot=hand` 副摄露手独立边框 |
| **⌨ 原生键鼠实时映射** | `http://127.0.0.1:3030/input?obs=1` | 基于 **MIT 自研纯 Win32 `RegisterRawInputDevices` (`RIDEV_INPUTSINK`)** 的零外部依赖采集代理 + 浏览器透明源（支持斜切 FPS/技能预设、5 键鼠标+滚轮+晃动感应、实时 KPS/APM、高心率联动加速发光） |
| **⚙ 外设 / 灵敏度轮播** | `http://127.0.0.1:3030/gear?obs=1` | 自动计算 `eDPI` 与 `cm/360°`，支持多游戏灵敏度档案、外设清单、今日战绩轮播，同时支持 `?solid=1` 免绿幕实底小窗裁边 |
| **🧩 伴侣全屏透明层** | `http://127.0.0.1:3030/stage` | 全新 **C++17 Direct3D 11 + Direct2D (`HWND SwapChain + DwmExtendFrameIntoClientArea`)** 原生真 Alpha 透明渲染端 `suite-overlay.exe`，**免 OBS、免绿幕直接进入抖音直播伴侣「游戏进程 → 允许透明」**，并支持统一画布独立拖动任意组件（快捷键 `Ctrl+Alt+F9`） |

> **为什么自研 MIT 原生 Raw Input？** 部分竞技游戏启用内核驱动（例如 `OWNeacSafe.sys`）时，传统的全局低级钩子 `WH_KEYBOARD_LL` / `WH_MOUSE_LL`（如 GPL 开源的 `input-overlay`）会被拦截失效；本套件改用 Windows 标准桌面输入管线 `WM_INPUT` (`RIDEV_INPUTSINK`) 并配合同架构本地 `/ws-input` + `/input?obs=1` 透明浏览器源，在合规前提下实现与心率/摄像头框完全一致的网页可视化实时调参体验，且全仓统一采用 **MIT License**。

---

## 一键安装与启动 / Install & Quick Start

### 方式一（推荐）：一句话让 AI 自动安装并启动 · One-Prompt AI Install

> 打开 **Google Antigravity** / **Claude Code** / **Codex** / **Cursor** 对话框，**直接把下面这句话发给 AI**，无需手动敲命令，AI 会自动帮你拉取套件、启动本地中继与键鼠采集服务，并把 3 个 OBS 浏览器源地址发给你：

```text
请帮我安装并启动 https://github.com/LEFTX1/obs-streamer-suite 主播一体化套件，自动拉取并运行本地中继与键鼠代理服务，完成后把 3 个 OBS 浏览器源地址告诉我。
```

**English Prompt:**

```text
Please install and start https://github.com/LEFTX1/obs-streamer-suite (relay server + native Raw Input agent) and give me the three OBS Browser Source URLs.
```

### 方式二：命令行一键安装 / CLI Install

#### Windows 一键安装 (PowerShell)

```powershell
irm https://raw.githubusercontent.com/LEFTX1/obs-streamer-suite/main/install.ps1 | iex
```

安装完成后，在**常规桌面会话 (`WinSta0\Default`)** 双击运行：

```bat
%USERPROFILE%\obs-streamer-suite\start-suite.bat
```

#### macOS / Linux 中继服务 (Bash)

```bash
curl -fsSL https://raw.githubusercontent.com/LEFTX1/obs-streamer-suite/main/install.sh | bash
```

### OBS 浏览器源配置建议

在 OBS Studio 添加 3 个「浏览器」源（勾选默认透明背景，需要调参可在浏览器打开去掉 `?obs=1` 的工作台地址实时联动）：

- 心率叠加：`http://127.0.0.1:3030/?obs=1`
- 摄像头边框：`http://127.0.0.1:3030/cam?obs=1`
- 键鼠映射：`http://127.0.0.1:3030/input?obs=1`

---

## 仓库结构 / Repository Structure

```text
obs-streamer-suite/
├── native/rawinput-agent/     # MIT 原生 C++17 Windows Raw Input 采集代理与编解码单元测试
├── overlay/
│   ├── lib/input-hub.mjs      # 键鼠实时状态机、APM 计算、桌面诊断与配置持久化
│   ├── server.mjs             # 零依赖一体化 HTTP / WebSocket / SSE / UDP(3031) 中继服务
│   ├── preview-server.mjs     # 兼容旧入口别名
│   ├── index.html             # 小米手环心率叠加 + SVG 时间线工作台
│   ├── cam.html               # 9-Slice 自适应摄像头边框工作台
│   └── input.html             # 键鼠实时映射工作台 (?obs=1 纯透明实时联动)
├── android/                   # 小米手环 9 Pro BLE 心率 Android Companion App (Kotlin / Compose)
├── docs/                      # 实机预览截图资源
├── scripts/
│   ├── build_native.ps1       # MSVC /MT 静态编译 + --self-test 自动验证
│   ├── publish_update_manifest.py # Android 多镜像 OTA manifest 生成器
│   └── verify_repo.py         # 仓库结构、隐私、MIT 合规性、Manifest、Python/Kotlin 静态检查门禁
├── tests/                     # Node WebSocket/HTTP 端到端测试 + Python 仓库测试
├── update/version.json        # Android 端云更新清单
├── start-suite.bat            # Windows 常规桌面一键启动入口
├── install.ps1 / install.sh   # 跨平台一键安装脚本（保留 overlay/data 本地数据）
└── .github/workflows/ci.yml   # Ubuntu(C++/Node/Python) + Windows(MSVC) + Android Gradle CI
```

---

## 构建与自检 / Build & Test

```powershell
# 1. 编译 MIT 原生 Win32 Raw Input 代理并运行内置自测
.\scripts\build_native.ps1 -RunSelfTest

# 2. 运行服务端 + 输入联动集成测试
node --check overlay/lib/input-hub.mjs
node --check overlay/server.mjs
node --test tests/test_server_and_input.mjs

# 3. 运行仓库门禁与 Python 单测
python -m compileall -q scripts tests
python scripts/verify_repo.py
python -m unittest discover -s tests -v

# 4. 运行 Android 单元测试与调试构建
cd android
.\gradlew.bat testDebugUnitTest --no-daemon
```
