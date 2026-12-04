@echo off
chcp 65001 >nul
setlocal
cd /d "%~dp0"

where node >nul 2>&1
if errorlevel 1 (
  echo [ERROR] 未检测到 Node.js，请先安装 Node.js 18+ (https://nodejs.org/)
  pause
  exit /b 1
)

if not exist "overlay\bin\rawinput-agent.exe" (
  echo [INFO] 未检测到原生二进制，正在尝试使用 MSVC 编译...
  powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0scripts\build_native.ps1" -RunSelfTest
  if errorlevel 1 (
    echo [WARN] 原生组件编译失败，服务端仍可启动（手环心率与网页工作台不受影响）。
  )
) else if not exist "overlay\bin\suite-overlay.exe" (
  echo [INFO] 正在编译伴侣原生 D3D11 透明层 suite-overlay.exe...
  powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0scripts\build_native.ps1" -Target overlay -RunSelfTest
)

echo.
echo ========================================================================
echo   OBS Streamer Suite (MIT) - 主播一体化实时叠加服务
echo   1. 小米手环心率 OBS 源:   http://127.0.0.1:3030/?obs=1
echo   2. 主摄像头框     OBS 源: http://127.0.0.1:3030/cam?obs=1
echo   3. 副摄露手边框   OBS 源: http://127.0.0.1:3030/cam?slot=hand&obs=1
echo   4. 原生键鼠 HUD   OBS 源: http://127.0.0.1:3030/input?obs=1
echo   5. 外设/灵敏度卡  OBS 源: http://127.0.0.1:3030/gear?obs=1
echo   6. 抖音伴侣全屏透明层台:  http://127.0.0.1:3030/stage
echo ========================================================================
echo.

node "%~dp0overlay\server.mjs"
if errorlevel 1 (
  echo.
  echo [ERROR] 服务端异常退出，错误码 %errorlevel%
  pause
)
