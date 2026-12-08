[CmdletBinding()]
param(
    [string]$DesktopDir = [Environment]::GetFolderPath("Desktop"),
    [switch]$ScreenOnly,
    [switch]$IncludeConsole,
    [switch]$Remove
)

$ErrorActionPreference = "Stop"

$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$RepoRoot = (Resolve-Path (Join-Path $ScriptDir "..")).Path
$LauncherVbs = Join-Path $ScriptDir "launch-companion-screen.vbs"
$IconPath = Join-Path $RepoRoot "overlay\assets\favicon.ico"
$WscriptExe = Join-Path $env:SystemRoot "System32\wscript.exe"

if (-not (Test-Path $LauncherVbs)) {
    throw "Missing launcher script: $LauncherVbs"
}
if (-not $DesktopDir) {
    throw "DesktopDir resolved to empty path."
}
if (-not (Test-Path $DesktopDir)) {
    New-Item -ItemType Directory -Force -Path $DesktopDir | Out-Null
}

$ScreenLnkName = "启动直播伴侣透明屏.lnk"
$ConsoleLnkName = "直播伴侣控制台.lnk"
$ScreenLnk = Join-Path $DesktopDir $ScreenLnkName
$ConsoleLnk = Join-Path $DesktopDir $ConsoleLnkName

if ($Remove) {
    foreach ($p in @($ScreenLnk, $ConsoleLnk)) {
        if (Test-Path $p) {
            Remove-Item -Path $p -Force
            Write-Host "[OK] Removed desktop shortcut: $p" -ForegroundColor Yellow
        }
    }
    exit 0
}

function New-DesktopLnk {
    param(
        [string]$ShortcutPath,
        [string]$ShortcutArgs,
        [string]$Description
    )
    $wsh = New-Object -ComObject WScript.Shell
    $sc = $wsh.CreateShortcut($ShortcutPath)
    $sc.TargetPath = $WscriptExe
    $sc.Arguments = $ShortcutArgs
    $sc.WorkingDirectory = $RepoRoot
    $sc.WindowStyle = 7
    if (Test-Path $IconPath) {
        $sc.IconLocation = "$IconPath,0"
    }
    $sc.Description = $Description
    $sc.Save()
    [System.Runtime.InteropServices.Marshal]::ReleaseComObject($sc) | Out-Null
    [System.Runtime.InteropServices.Marshal]::ReleaseComObject($wsh) | Out-Null
}

New-DesktopLnk `
    -ShortcutPath $ScreenLnk `
    -ShortcutArgs "//B //Nologo `"$LauncherVbs`"" `
    -Description "一键启动抖音直播伴侣全屏透明屏（再次双击可打开控制台或关闭透明屏）"
Write-Host "[OK] Created desktop shortcut: $ScreenLnk" -ForegroundColor Green

if (-not $ScreenOnly -or $IncludeConsole) {
    New-DesktopLnk `
        -ShortcutPath $ConsoleLnk `
        -ShortcutArgs "//B //Nologo `"$LauncherVbs`" -Action stage" `
        -Description "打开抖音直播伴侣全屏控制工作台 (/stage)"
    Write-Host "[OK] Created desktop shortcut: $ConsoleLnk" -ForegroundColor Green
}
