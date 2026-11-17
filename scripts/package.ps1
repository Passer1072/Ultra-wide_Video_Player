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
# local AI runtime (speech / text recognition): loaded on demand after a SHA-256 check; the models are downloaded from the settings page
foreach ($dll in 'onnxruntime.dll', 'onnxruntime_providers_shared.dll', 'sherpa-onnx-c-api.dll') { Copy-Item (Join-Path $Bin $dll) $Stage }
# background removal model (U2-Net u2netp, Apache-2.0)
Copy-Item (Join-Path $Bin 'u2netp.onnx') $Stage
Copy-Item -Recurse (Join-Path $Bin 'assets') (Join-Path $Stage 'assets')
Copy-Item -Recurse (Join-Path $Bin 'tools') (Join-Path $Stage 'tools')
New-Item -ItemType Directory -Force (Join-Path $Stage 'docs') | Out-Null
Copy-Item docs\*.md, docs\index.html (Join-Path $Stage 'docs')
Copy-Item -Recurse docs\images (Join-Path $Stage 'docs\images')
New-Item -ItemType Directory -Force (Join-Path $Stage 'licenses') | Out-Null
Copy-Item licenses\THIRD-PARTY-NOTICES.txt (Join-Path $Stage 'licenses')
if (Test-Path licenses\Apache-2.0.txt) { Copy-Item licenses\Apache-2.0.txt (Join-Path $Stage 'licenses') }
Copy-Item deps\ffmpeg\LICENSE.txt (Join-Path $Stage 'licenses\FFmpeg-LGPL.txt')
Copy-Item assets\fonts\*LICENSE*.txt, assets\fonts\LibraryFonts-OFL.txt (Join-Path $Stage 'licenses')

$readme = @"
UltraWall Studio 超宽幕编播器  $Version
======================================

绿色软件，无需安装。

  UltraWall.exe          启动页：选择「播放模式」或「编辑模式」
  双击 .uwv 项目文件       播放模式直接播放（需在「设置 › 展厅模式」中关联文件）
  docs\index.html        使用手册（软件内按 F1 也可打开）
  UltraWallCli.exe       命令行版本（诊断：UltraWallCli.exe --sysinfo）

快速开始：把视频拖进编辑器 → 左侧「预设 › 模板」套用一个模板 → 修改文字 → Ctrl+S 保存 → F5 全屏播放。
播放时：F11 切换全屏 / 窗口，连按两次 Esc 退出播放。
互动内容（0.3 新增）：编辑器左侧「互动」分页，把触摸涟漪、按钮、小游戏等组件放到墙上，点「互动预览」试用。
0.4 新增：AI 按主视频定制模板（模板库顶部）；AI 与用户可直接修改动效源码；两侧区域宽度跟随片段比例；
          全屏场地调整（F7）；局域网联调预览（展示机运行 UltraWall.exe --live-preview，编辑端 文件 › 联调预览）。

0.4.1 新增：区域联动（两侧区域「显示方式 › 与左墙 / 右墙联动」，背景动效连成一整块）；
            真实转角辅助线（画布上的橙色虚线）与畸变矫正（F7 场地调整页 ›「转角与矫正」）。

0.4.2 新增：图片编辑（一键去除背景 / AI 抠图、一键换色、裁切）；每段视频一套墙面设计（场景）与全屏切屏过渡；
            插件（左侧「插件」页：边界融合、统一调色，可由 AI 编写或导入）；动效 / 过渡 / 动画 / 插件开放完整源码；
            分界线与真实转角分开调整，分界线 / 转角 / 画面框可锁定；AI 输入框可粘贴截图和文件附件。

0.4.3 新增：开机自动播放（视频 / 项目 / 文件夹，列表循环或单个循环，可静音；编辑器和播放模式的设置里都能改）；
            双击 .uwv 先选「播放 / 编辑」（可记住）；图层像 Photoshop 一样选择，可拖到其他墙面；
            修复：保存因素材缺失或文件被占用而失败、动效图层混合方式无效（开场画面发灰）、播放列表播完一段卡在最后一帧。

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
