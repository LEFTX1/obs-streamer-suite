[CmdletBinding()]
param(
    [string]$TaskName = "OBS-Streamer-Suite",
    [switch]$Uninstall,
    [switch]$NoStart,
    [switch]$StartNow
)

$ErrorActionPreference = "Stop"

$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$RepoRoot = (Resolve-Path (Join-Path $ScriptDir "..")).Path
$VbsPath = Join-Path $ScriptDir "start-suite-hidden.vbs"
$ServerScript = Join-Path $RepoRoot "overlay\server.mjs"
$AgentExe = Join-Path $RepoRoot "overlay\bin\rawinput-agent.exe"
$StartupShortcut = Join-Path ([Environment]::GetFolderPath("Startup")) "$TaskName.lnk"
$RegRunPath = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Run"

function Remove-FallbackEntries {
    if (Test-Path $StartupShortcut) {
        Remove-Item -Path $StartupShortcut -Force -ErrorAction SilentlyContinue
    }
    if (Test-Path $RegRunPath) {
        $existingProp = Get-ItemProperty -Path $RegRunPath -Name $TaskName -ErrorAction SilentlyContinue
        if ($null -ne $existingProp) {
            Remove-ItemProperty -Path $RegRunPath -Name $TaskName -ErrorAction SilentlyContinue
        }
    }
}

if ($Uninstall) {
    $removedTask = $false
    $existingTask = Get-ScheduledTask -TaskName $TaskName -ErrorAction SilentlyContinue
    if ($null -ne $existingTask) {
        try {
            Stop-ScheduledTask -TaskName $TaskName -ErrorAction SilentlyContinue
        } catch {}
        Unregister-ScheduledTask -TaskName $TaskName -Confirm:$false
        $removedTask = $true
    }
    Remove-FallbackEntries
    if ($removedTask) {
        Write-Host "[OK] Unregistered Windows logon auto-start task '$TaskName'." -ForegroundColor Green
    } else {
        Write-Host "[OK] Cleaned auto-start entries for '$TaskName'." -ForegroundColor Green
    }
    exit 0
}

if (-not (Test-Path $VbsPath)) {
    throw "Missing hidden launcher script: $VbsPath"
}
if (-not (Test-Path $ServerScript)) {
    throw "Missing unified server script: $ServerScript"
}

$CurrentUser = [System.Security.Principal.WindowsIdentity]::GetCurrent().Name
$IsAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator
)
$WscriptExe = Join-Path $env:SystemRoot "System32\wscript.exe"
$WscriptArgs = "//B //Nologo `"$VbsPath`""

$RegisteredMode = ""
try {
    $Action = New-ScheduledTaskAction -Execute $WscriptExe -Argument $WscriptArgs -WorkingDirectory $RepoRoot
    $Trigger = New-ScheduledTaskTrigger -AtLogOn -User $CurrentUser
    $RunLevel = if ($IsAdmin) { "Highest" } else { "Limited" }
    $Principal = New-ScheduledTaskPrincipal -UserId $CurrentUser -LogonType Interactive -RunLevel $RunLevel
    $Settings = New-ScheduledTaskSettingsSet `
        -AllowStartIfOnBatteries `
        -DontStopIfGoingOnBatteries `
        -StartWhenAvailable `
        -ExecutionTimeLimit ([TimeSpan]::Zero) `
        -MultipleInstances IgnoreNew `
        -RestartInterval (New-TimeSpan -Minutes 1) `
        -RestartCount 10

    Remove-FallbackEntries
    Register-ScheduledTask `
        -TaskName $TaskName `
        -Action $Action `
        -Trigger $Trigger `
        -Principal $Principal `
        -Settings $Settings `
        -Description "OBS Streamer Suite silent desktop logon auto-start (HTTP/WS :3030, UDP :3031, Raw Input daemon)" `
        -Force | Out-Null
    $RegisteredMode = "TaskScheduler ($RunLevel, Interactive desktop)"
} catch {
    Set-ItemProperty -Path $RegRunPath -Name $TaskName -Value "`"$WscriptExe`" $WscriptArgs"
    $RegisteredMode = "HKCU Run fallback"
}

Write-Host "[OK] Enabled silent auto-start ($RegisteredMode) -> $TaskName" -ForegroundColor Green
Write-Host "     Launcher : $VbsPath"
if (Test-Path $AgentExe) {
    Write-Host "     Services : overlay/server.mjs (:3030/:3031) + rawinput-agent.exe (supervised)"
} else {
    Write-Host "     Services : overlay/server.mjs (:3030/:3031) [rawinput-agent.exe not built yet]" -ForegroundColor Yellow
}

$Port3030Listening = $false
try {
    $Port3030Listening = [bool](Get-NetTCPConnection -LocalPort 3030 -State Listen -ErrorAction SilentlyContinue)
} catch {}

if (-not $NoStart -and $RegisteredMode.StartsWith("TaskScheduler") -and ($StartNow -or -not $Port3030Listening)) {
    Start-ScheduledTask -TaskName $TaskName
    Write-Host "[OK] Started scheduled task '$TaskName' in interactive desktop session." -ForegroundColor Green
}
