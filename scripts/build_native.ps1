param(
  [string]$OutPath = "",
  [ValidateSet("all", "server", "rawinput", "overlay")][string]$Target = "all",
  [switch]$RunSelfTest
)

$ErrorActionPreference = "Stop"
$RepoRoot = Split-Path -Parent $PSScriptRoot

if (Get-Command python -ErrorAction SilentlyContinue) {
  $SyncScript = Join-Path $RepoRoot "scripts\sync_design.py"
  if (Test-Path $SyncScript) {
    & python $SyncScript --check
    if ($LASTEXITCODE -ne 0) {
      throw "Design tokens out of sync. Run: python scripts/sync_design.py"
    }
  }
}

if ($Target -eq "all" -or $Target -eq "server") {
  $CargoBin = Get-Command cargo -ErrorAction SilentlyContinue
  if (-not $CargoBin -and (Test-Path "$env:USERPROFILE\.cargo\bin\cargo.exe")) {
    $env:PATH = "$env:USERPROFILE\.cargo\bin;$env:PATH"
    $CargoBin = Get-Command cargo -ErrorAction SilentlyContinue
  }
  if ($CargoBin) {
    $ServerDir = Join-Path $RepoRoot "native\suite-server"
    $ServerOut = if ($OutPath -and $Target -eq "server") { $OutPath } else { Join-Path $RepoRoot "overlay\bin\obs-suite-server.exe" }
    Write-Host "==> Compiling obs-suite-server.exe with Rust (release + target-cpu=native)..."
    $prevFlags = $env:RUSTFLAGS
    $env:RUSTFLAGS = "-C target-cpu=native"
    try {
      Push-Location $ServerDir
      & cargo build --release
      if ($LASTEXITCODE -ne 0) {
        throw "Failed to compile obs-suite-server.exe (exit code $LASTEXITCODE)"
      }
    } finally {
      Pop-Location
      $env:RUSTFLAGS = $prevFlags
    }
    $BuiltExe = Join-Path $ServerDir "target\release\obs-suite-server.exe"
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $ServerOut) | Out-Null
    Copy-Item -Force $BuiltExe $ServerOut
    Write-Host "==> Built: $ServerOut ($((Get-Item $ServerOut).Length) bytes)"
    if ($RunSelfTest) {
      & $ServerOut --self-test
      if ($LASTEXITCODE -ne 0) {
        throw "obs-suite-server.exe --self-test failed with exit code $LASTEXITCODE"
      }
    }
  } elseif ($Target -eq "server") {
    throw "Rust toolchain (cargo) not found. Please install rustup (https://rustup.rs)."
  } else {
    Write-Warning "Rust toolchain (cargo) not found; skipping obs-suite-server.exe build."
  }
}

if ($Target -eq "server") {
  exit 0
}

$VcVars = @(
  "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat",
  "C:\Program Files (x86)\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat",
  "C:\Program Files (x86)\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat",
  "C:\Program Files (x86)\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars64.bat"
) | Where-Object { Test-Path $_ } | Select-Object -First 1

if (-not $VcVars -and -not (Get-Command cl.exe -ErrorAction SilentlyContinue)) {
  throw "MSVC x64 Build Tools (cl.exe / vcvars64.bat) not found. Please install Visual Studio 2022 C++ Build Tools."
}

function Invoke-MsvcCompile {
  param(
    [string]$Label,
    [string]$CompileCmd,
    [string]$BinPath
  )
  $OutDir = Split-Path -Parent $BinPath
  New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
  if ($VcVars) {
    Write-Host "==> Compiling $Label with MSVC ($VcVars)..."
    cmd /c "call `"$VcVars`" >nul && $CompileCmd"
  } else {
    Write-Host "==> Compiling $Label with active cl.exe..."
    cmd /c $CompileCmd
  }
  if ($LASTEXITCODE -ne 0 -or -not (Test-Path $BinPath)) {
    throw "Failed to compile $BinPath (exit code $LASTEXITCODE)"
  }
  Write-Host "==> Built: $BinPath ($((Get-Item $BinPath).Length) bytes)"
  if ($RunSelfTest) {
    & $BinPath --self-test
    if ($LASTEXITCODE -ne 0) {
      throw "$Label --self-test failed with exit code $LASTEXITCODE"
    }
  }
}

if ($Target -eq "all" -or $Target -eq "rawinput") {
  $RawSrc = Join-Path $RepoRoot "native\rawinput-agent\src\main.cpp"
  $RawOut = if ($OutPath -and $Target -eq "rawinput") { $OutPath } else { Join-Path $RepoRoot "overlay\bin\rawinput-agent.exe" }
  $RawObjDir = Join-Path $RepoRoot "native\rawinput-agent\build"
  New-Item -ItemType Directory -Force -Path $RawObjDir | Out-Null
  $RawObj = Join-Path $RawObjDir "main.obj"
  $RawCmd = "cl /nologo /EHsc /O2 /MT /W4 /std:c++17 /Fo`"$RawObj`" /Fe`"$RawOut`" `"$RawSrc`" user32.lib ws2_32.lib advapi32.lib"
  Invoke-MsvcCompile -Label "rawinput-agent.exe" -CompileCmd $RawCmd -BinPath $RawOut
}

if ($Target -eq "all" -or $Target -eq "overlay") {
  $OvSrc = Join-Path $RepoRoot "native\overlay-renderer\src\main.cpp"
  $OvOut = if ($OutPath -and $Target -eq "overlay") { $OutPath } else { Join-Path $RepoRoot "overlay\bin\suite-overlay.exe" }
  $OvInc = Join-Path $RepoRoot "native\overlay-renderer\src"
  $SharedInc = Join-Path $RepoRoot "native\shared\include"
  $OvObjDir = Join-Path $RepoRoot "native\overlay-renderer\build"
  New-Item -ItemType Directory -Force -Path $OvObjDir | Out-Null
  $OvObj = Join-Path $OvObjDir "main.obj"
  $OvCmd = "cl /nologo /EHsc /O2 /MT /W4 /WX /utf-8 /std:c++17 /DNOMINMAX /DUNICODE /D_UNICODE /I `"$OvInc`" /I `"$SharedInc`" /Fo`"$OvObj`" /Fe`"$OvOut`" `"$OvSrc`" d3d11.lib dxgi.lib d2d1.lib dwrite.lib dwmapi.lib windowscodecs.lib ole32.lib user32.lib gdi32.lib ws2_32.lib"
  Invoke-MsvcCompile -Label "suite-overlay.exe" -CompileCmd $OvCmd -BinPath $OvOut
  if ($RunSelfTest) {
    & $OvOut --module composite --width 1920 --height 1080 --verify-spout
    if ($LASTEXITCODE -ne 0) {
      throw "suite-overlay.exe --verify-spout failed with exit code $LASTEXITCODE"
    }
  }
}
