# Builds the portable (green) package: dist\UltraWall-Studio-<version>-win64.zip
#   powershell -ExecutionPolicy Bypass -File scripts/package.ps1 [-SkipBuild]
param([switch]$SkipBuild)
$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent $PSScriptRoot
Set-Location $Root

$verLine = Select-String -Path src\base\base.h -Pattern '#define UW_APP_VERSION\s+"([^"]+)"'
$Version = $verLine.Matches[0].Groups[1].Value
$Name = "UltraWall-Studio-$Version-win64"
$Bin = Join-Path $Root 'build\release\bin'
$Dist = Join-Path $Root 'dist'
$Stage = Join-Path $Dist $Name

if (-not $SkipBuild) {
    & powershell -ExecutionPolicy Bypass -File scripts\build.ps1
    if ($LASTEXITCODE -ne 0) { throw "build failed" }
    python scripts\build_docs.py
    python scripts\gen_notices.py
    Copy-Item -Recurse -Force docs\* (Join-Path $Bin 'docs')
}

if (Test-Path $Stage) { Remove-Item -Recurse -Force $Stage }
New-Item -ItemType Directory -Force $Stage | Out-Null

Copy-Item (Join-Path $Bin 'UltraWall.exe'), (Join-Path $Bin 'UltraWallCli.exe') $Stage
# only the FFmpeg libraries the app links (avdevice / avfilter are not used)
foreach ($dll in 'avcodec-62.dll', 'avformat-62.dll', 'avutil-60.dll', 'swresample-6.dll', 'swscale-9.dll') { Copy-Item (Join-Path $Bin $dll) $Stage }
Copy-Item -Recurse (Join-Path $Bin 'assets') (Join-Path $Stage 'assets')
Copy-Item -Recurse (Join-Path $Bin 'tools') (Join-Path $Stage 'tools')
New-Item -ItemType Directory -Force (Join-Path $Stage 'docs') | Out-Null
Copy-Item docs\*.md, docs\index.html (Join-Path $Stage 'docs')
Copy-Item -Recurse docs\images (Join-Path $Stage 'docs\images')
New-Item -ItemType Directory -Force (Join-Path $Stage 'licenses') | Out-Null
Copy-Item licenses\THIRD-PARTY-NOTICES.txt (Join-Path $Stage 'licenses')
Copy-Item deps\ffmpeg\LICENSE.txt (Join-Path $Stage 'licenses\FFmpeg-LGPL.txt')
Copy-Item assets\fonts\*LICENSE*.txt, assets\fonts\LibraryFonts-OFL.txt (Join-Path $Stage 'licenses')

$readme = @"
UltraWall Studio 超宽幕编播器  $Version
======================================

绿色软件，无需安装。

  UltraWall.exe          打开编辑器
  双击 .uwv 项目文件       全屏播放（需在「设置 › 展厅模式」中关联文件）
  docs\index.html        使用手册（软件内按 F1 也可打开）
  UltraWallCli.exe       命令行版本（诊断：UltraWallCli.exe --sysinfo）

快速开始：把视频拖进编辑器 → 左侧「预设 › 模板」套用一个模板 → 修改文字 → Ctrl+S 保存 → F5 全屏播放。

展厅电脑部署与验收清单：见使用手册「展厅部署与运维」章节。
系统要求：Windows 10 1809 或更新，支持 Direct3D 11 的显卡。
第三方组件许可：licenses 文件夹。
"@
Set-Content -Path (Join-Path $Stage 'README.txt') -Value $readme -Encoding utf8

$Zip = Join-Path $Dist "$Name.zip"
if (Test-Path $Zip) { Remove-Item -Force $Zip }
# Python zipfile: forward-slash paths + UTF-8 names (Compress-Archive in PowerShell 5.1 writes backslashes)
python -c "import shutil,sys; shutil.make_archive(sys.argv[1][:-4], 'zip', sys.argv[2])" $Zip $Stage
if ($LASTEXITCODE -ne 0) { throw "zip failed" }
$size = [math]::Round((Get-Item $Zip).Length / 1MB, 1)
Write-Host "package: $Zip ($size MB)"
