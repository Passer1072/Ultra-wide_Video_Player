# UltraWall Studio - build helper (MSVC + CMake + Ninja)
# Usage: powershell -ExecutionPolicy Bypass -File scripts\build.ps1 [-Config Release|Debug] [-Clean]
param([string]$Config = 'Release', [switch]$Clean)
$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent $PSScriptRoot
$Build = Join-Path $Root ("build\" + $Config.ToLower())

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
# vcvars64.bat calls vswhere by name; without it on PATH it prints an error that aborts this script
$env:PATH = (Split-Path $vswhere) + ';' + $env:PATH
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw 'Visual Studio with C++ tools not found' }
$vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'

if ($Clean -and (Test-Path $Build)) { Remove-Item -Recurse -Force $Build }
New-Item -ItemType Directory -Force $Build | Out-Null

$cmds = @(
  "call `"$vcvars`" >nul",
  "cmake -S `"$Root`" -B `"$Build`" -G Ninja -DCMAKE_BUILD_TYPE=$Config -DCMAKE_C_COMPILER=cl",
  "cmake --build `"$Build`""
) -join ' && '
cmd /c $cmds
if ($LASTEXITCODE -ne 0) { throw "build failed ($LASTEXITCODE)" }
Write-Host "Build OK -> $Build\bin"
