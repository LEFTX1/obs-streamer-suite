[CmdletBinding()]
param(
    [ValidateSet("smart", "start", "stop", "stage")]
    [string]$Action = "smart",
    [int]$Port = 3030,
    [string]$TaskName = "OBS-Streamer-Suite",
    [switch]$OpenStage,
    [switch]$NoDialog
)

$ErrorActionPreference = "Stop"

$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$RepoRoot = (Resolve-Path (Join-Path $ScriptDir "..")).Path
$BaseUrl = "http://127.0.0.1:$Port"

function Show-UiMessage {
    param(
        [string]$Title,
        [string]$Text,
        [string]$Buttons = "OK",
        [string]$Icon = "Information"
    )
    if ($NoDialog) { return "None" }
    Add-Type -AssemblyName System.Windows.Forms
    $mbButtons = [System.Windows.Forms.MessageBoxButtons]::$Buttons
    $mbIcon = [System.Windows.Forms.MessageBoxIcon]::$Icon
    return [System.Windows.Forms.MessageBox]::Show($Text, $Title, $mbButtons, $mbIcon).ToString()
}

function Show-Balloon {
    param(
        [string]$Title,
        [string]$Text,
        [switch]$IsError
    )
    if ($NoDialog) { return }
    try {
        Add-Type -AssemblyName System.Windows.Forms
        Add-Type -AssemblyName System.Drawing
        $icoPath = Join-Path $RepoRoot "overlay\assets\favicon.ico"
        $iconObj = if (Test-Path $icoPath) {
            New-Object System.Drawing.Icon($icoPath)
        } elseif ($IsError) {
            [System.Drawing.SystemIcons]::Error
        } else {
            [System.Drawing.SystemIcons]::Application
        }
        $notify = New-Object System.Windows.Forms.NotifyIcon
        $notify.Icon = $iconObj
        $notify.Visible = $true
        $tipIcon = if ($IsError) { [System.Windows.Forms.ToolTipIcon]::Error } else { [System.Windows.Forms.ToolTipIcon]::Info }
        $notify.ShowBalloonTip(2600, $Title, $Text, $tipIcon)
        Start-Sleep -Milliseconds 2800
    } catch {
    } finally {
        if ($notify) {
            $notify.Visible = $false
            $notify.Dispose()
        }
        if ($iconObj -and (Test-Path (Join-Path $RepoRoot "overlay\assets\favicon.ico"))) {
            try { $iconObj.Dispose() } catch {}
        }
    }
}

function Get-SuiteHealth {
    try {
        $resp = Invoke-RestMethod -Uri "$BaseUrl/api/health" -TimeoutSec 2
        if ($resp -and $resp.ok) { return $resp }
    } catch {}
    return $null
}

function Ensure-SuiteServer {
    $health = Get-SuiteHealth
    if ($null -ne $health) { return $health }

    $started = $false
    try {
        $task = Get-ScheduledTask -TaskName $TaskName -ErrorAction SilentlyContinue
        if ($null -ne $task) {
            Start-ScheduledTask -TaskName $TaskName
            $started = $true
        }
    } catch {}

    if (-not $started) {
        $vbs = Join-Path $ScriptDir "start-suite-hidden.vbs"
        $wscriptExe = Join-Path $env:SystemRoot "System32\wscript.exe"
        if (Test-Path $vbs) {
            Start-Process -FilePath $wscriptExe -ArgumentList "//B //Nologo `"$vbs`"" -WorkingDirectory $RepoRoot | Out-Null
        } else {
            $serverScript = Join-Path $RepoRoot "overlay\server.mjs"
            Start-Process -FilePath "node.exe" -ArgumentList "`"$serverScript`"" -WorkingDirectory $RepoRoot -WindowStyle Hidden | Out-Null
        }
    }

    for ($i = 0; $i -lt 30; $i++) {
        Start-Sleep -Milliseconds 300
        $health = Get-SuiteHealth
        if ($null -ne $health) { return $health }
    }

    Show-UiMessage -Title "OBS Streamer Suite" -Text "后台服务启动超时（端口 $Port 无响应），请检查是否已安装 Node.js 或运行 start-suite.bat 查看详情。" -Icon "Error" | Out-Null
    exit 1
}

function Stop-CompanionOverlay {
    $resp = Invoke-RestMethod -Method Post -Uri "$BaseUrl/api/native-overlay/stop" -TimeoutSec 4
    Show-Balloon -Title "直播伴侣透明屏" -Text "已关闭全屏透明叠加层"
    return $resp
}

$health = Ensure-SuiteServer

if ($Action -eq "stage") {
    Start-Process "$BaseUrl/stage" | Out-Null
    exit 0
}

if ($Action -eq "stop") {
    Stop-CompanionOverlay | Out-Null
    exit 0
}

if ($Action -eq "smart" -and $health.nativeOverlay -and $health.nativeOverlay.running -and -not $NoDialog) {
    $msg = "直播伴侣全屏透明层已在运行 (PID $($health.nativeOverlay.pid))。`r`n`r`n" +
           "· 点「是(Y)」：打开伴侣全屏控制台 (/stage)`r`n" +
           "· 点「否(N)」：关闭全屏透明层`r`n" +
           "· 点「取消」：保持继续运行"
    $choice = Show-UiMessage -Title "OBS Streamer Suite · 直播伴侣透明屏" -Text $msg -Buttons "YesNoCancel" -Icon "Question"
    if ($choice -eq "Yes") {
        Start-Process "$BaseUrl/stage" | Out-Null
    } elseif ($choice -eq "No") {
        Stop-CompanionOverlay | Out-Null
    }
    exit 0
}

if (-not ($health.nativeOverlay -and $health.nativeOverlay.binaryPresent)) {
    Show-UiMessage -Title "OBS Streamer Suite · 未检测到原生透明层" -Text "未找到 overlay\bin\suite-overlay.exe，请先在项目目录运行 scripts\build_native.ps1 -Target overlay。" -Icon "Error" | Out-Null
    exit 1
}

$bodyJson = '{"module":"composite","slot":"main"}'
$startRes = Invoke-RestMethod -Method Post -Uri "$BaseUrl/api/native-overlay/start" -ContentType "application/json" -Body $bodyJson -TimeoutSec 5
if (-not ($startRes -and $startRes.running)) {
    $errMsg = if ($startRes -and $startRes.lastError) { $startRes.lastError } else { "启动 suite-overlay.exe 失败" }
    Show-UiMessage -Title "OBS Streamer Suite · 启动失败" -Text "启动直播伴侣透明屏失败：$errMsg" -Icon "Error" | Out-Null
    exit 1
}

if ($OpenStage) {
    Start-Process "$BaseUrl/stage" | Out-Null
}

Show-Balloon -Title "直播伴侣透明屏已启动" -Text "伴侣选「游戏进程/窗口捕获 → OBS Streamer Suite Overlay（允许透明）」；Ctrl+Alt+F9 拖拽 · Ctrl+Alt+F10 显隐"
exit 0
