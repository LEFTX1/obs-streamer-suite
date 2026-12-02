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
  echo [INFO] 未检测到 rawinput-agent.exe，正在尝试使用 MSVC 编译...
  powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0scripts\build_native.ps1" -RunSelfTest
  if errorlevel 1 (
    echo [WARN] 原生 Raw Input 代理编译失败，服务端仍可启动（手环心率与摄像头框不受影响）。
  )
)

echo.
echo ========================================================================
echo   OBS Streamer Suite (MIT) - 主播一体化实时叠加服务
echo   1. 小米手环心率 OBS 源:   http://127.0.0.1:3030/?obs=1
echo   2. 自适应摄像头框 OBS 源: http://127.0.0.1:3030/cam?obs=1
echo   3. 原生 RawInput 键鼠源:  http://127.0.0.1:3030/input?obs=1
echo ========================================================================
echo.

node "%~dp0overlay\server.mjs"
if errorlevel 1 (
  echo.
  echo [ERROR] 服务端异常退出，错误码 %errorlevel%
  pause
)
