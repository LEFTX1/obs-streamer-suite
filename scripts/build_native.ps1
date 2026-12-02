param(
  [string]$OutPath = "",
  [switch]$RunSelfTest
)

$ErrorActionPreference = "Stop"
$RepoRoot = Split-Path -Parent $PSScriptRoot
$Src = Join-Path $RepoRoot "native\rawinput-agent\src\main.cpp"
if (-not $OutPath) {
  $OutPath = Join-Path $RepoRoot "overlay\bin\rawinput-agent.exe"
}
$OutDir = Split-Path -Parent $OutPath
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

$VcVars = @(
  "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat",
  "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat",
  "C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat",
  "C:\Program Files\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars64.bat"
) | Where-Object { Test-Path $_ } | Select-Object -First 1

$TmpObjDir = Join-Path $RepoRoot "native\rawinput-agent\build"
New-Item -ItemType Directory -Force -Path $TmpObjDir | Out-Null
$ObjFile = Join-Path $TmpObjDir "main.obj"

$CompileCmd = "cl /nologo /EHsc /O2 /MT /W4 /std:c++17 /Fo`"$ObjFile`" /Fe`"$OutPath`" `"$Src`" user32.lib ws2_32.lib advapi32.lib"
if ($VcVars) {
  Write-Host "==> Compiling rawinput-agent.exe with MSVC ($VcVars)..."
  cmd /c "call `"$VcVars`" >nul && $CompileCmd"
} elseif (Get-Command cl.exe -ErrorAction SilentlyContinue) {
  Write-Host "==> Compiling rawinput-agent.exe with active cl.exe..."
  cmd /c $CompileCmd
} else {
  throw "MSVC x64 Build Tools (cl.exe / vcvars64.bat) not found. Please install Visual Studio 2022 C++ Build Tools."
}

if ($LASTEXITCODE -ne 0 -or -not (Test-Path $OutPath)) {
  throw "Failed to compile $OutPath (exit code $LASTEXITCODE)"
}

Write-Host "==> Built: $OutPath ($((Get-Item $OutPath).Length) bytes)"
if ($RunSelfTest) {
  & $OutPath --self-test
  if ($LASTEXITCODE -ne 0) {
    throw "rawinput-agent.exe --self-test failed with exit code $LASTEXITCODE"
  }
}
