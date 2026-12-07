$ErrorActionPreference = "Stop"

$Repo = "LEFTX1/obs-streamer-suite"
$Branch = "main"
$ZipUrl = "https://github.com/$Repo/archive/refs/heads/$Branch.zip"
$ReleaseExeUrl = "https://github.com/$Repo/releases/latest/download/rawinput-agent.exe"
$TargetDir = if ($env:OBS_SUITE_DIR) { $env:OBS_SUITE_DIR } else { Join-Path $env:USERPROFILE "obs-streamer-suite" }
$TempDir = Join-Path ([System.IO.Path]::GetTempPath()) ("obs-streamer-suite-install-" + [Guid]::NewGuid().ToString("N"))

try {
    Write-Host "==> Installing OBS Streamer Suite to $TargetDir ..." -ForegroundColor Cyan
    New-Item -ItemType Directory -Force -Path $TempDir | Out-Null
    $ZipPath = Join-Path $TempDir "suite.zip"

    [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
    Invoke-WebRequest -Uri $ZipUrl -OutFile $ZipPath -UseBasicParsing

    $ExtractDir = Join-Path $TempDir "extracted"
    Expand-Archive -Path $ZipPath -DestinationPath $ExtractDir -Force
    $SrcRoot = (Get-ChildItem -Path $ExtractDir -Directory | Select-Object -First 1).FullName
    if (-not $SrcRoot -or -not (Test-Path (Join-Path $SrcRoot "overlay\server.mjs"))) {
        throw "Invalid package structure in downloaded archive."
    }

    # Preserve local user runtime data & keystore secrets when upgrading
    $BackupData = Join-Path $TempDir "data-backup"
    $ExistingData = Join-Path $TargetDir "overlay\data"
    if (Test-Path $ExistingData) {
        Copy-Item -Path $ExistingData -Destination $BackupData -Recurse -Force
    }

    New-Item -ItemType Directory -Force -Path $TargetDir | Out-Null
    $CopyFiles = @("README.md", "LICENSE", "CHANGELOG.md", "CONTRIBUTING.md", "start-suite.bat", "install.ps1", "install.sh", "pyproject.toml", ".gitignore")
    foreach ($f in $CopyFiles) {
        $src = Join-Path $SrcRoot $f
        if (Test-Path $src) {
            Copy-Item -Path $src -Destination (Join-Path $TargetDir $f) -Force
        }
    }

    foreach ($d in @("overlay", "native", "scripts", "tests", "update", "docs")) {
        $src = Join-Path $SrcRoot $d
        $dst = Join-Path $TargetDir $d
        if (Test-Path $src) {
            if (Test-Path $dst) { Remove-Item -Path $dst -Recurse -Force }
            Copy-Item -Path $src -Destination $dst -Recurse -Force
        }
    }

    if (Test-Path $BackupData) {
        New-Item -ItemType Directory -Force -Path (Join-Path $TargetDir "overlay") | Out-Null
        Copy-Item -Path $BackupData -Destination $ExistingData -Recurse -Force
        Write-Host "    Preserved existing overlay\data history & configs." -ForegroundColor Green
    }

    $BinDir = Join-Path $TargetDir "overlay\bin"
    New-Item -ItemType Directory -Force -Path $BinDir | Out-Null
    $AgentExe = Join-Path $BinDir "rawinput-agent.exe"
    $BuildScript = Join-Path $TargetDir "scripts\build_native.ps1"

    $AgentReady = $false
    try {
        if (Test-Path $BuildScript) {
            & $BuildScript -OutPath $AgentExe -RunSelfTest
            $AgentReady = Test-Path $AgentExe
        }
    } catch {
        Write-Host "    Local MSVC build skipped ($($_.Exception.Message)); trying GitHub Release binary..." -ForegroundColor Yellow
    }

    if (-not $AgentReady) {
        try {
            Invoke-WebRequest -Uri $ReleaseExeUrl -OutFile $AgentExe -UseBasicParsing
            if (Test-Path $AgentExe) {
                & $AgentExe --self-test | Out-Null
                $AgentReady = ($LASTEXITCODE -eq 0)
            }
        } catch {
            Write-Warning "Could not download prebuilt rawinput-agent.exe; you can build it later via scripts\build_native.ps1."
        }
    }

    Write-Host ""
    Write-Host "Done! Next steps / 下一步:" -ForegroundColor Cyan
    Write-Host "  1. Run (console): $TargetDir\start-suite.bat"
    Write-Host "     Or enable silent logon auto-start: powershell -ExecutionPolicy Bypass -File `"$TargetDir\scripts\install-autostart.ps1`""
    Write-Host "     Or create Desktop quick-launch icon: powershell -ExecutionPolicy Bypass -File `"$TargetDir\scripts\install-desktop-shortcuts.ps1`""
    Write-Host "  2. OBS Browser Sources (transparent overlays):"
    Write-Host "     - MiBand Pulse HR : http://127.0.0.1:3030/?obs=1"
    Write-Host "     - Adaptive Cam    : http://127.0.0.1:3030/cam?obs=1"
    Write-Host "     - Key/Mouse Input : http://127.0.0.1:3030/input?obs=1"
    if ($AgentReady) {
        Write-Host "  3. Native Raw Input agent ready: $AgentExe" -ForegroundColor Green
    }
}
finally {
    if (Test-Path $TempDir) {
        Remove-Item -Path $TempDir -Recurse -Force -ErrorAction SilentlyContinue
    }
}
