# UltraWall Studio - dependency fetcher
# Downloads pinned third-party libraries, FFmpeg (LGPL shared) and fonts.
# Usage:  powershell -ExecutionPolicy Bypass -File scripts\fetch_deps.ps1 [-Force]
param([switch]$Force)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12

$Root   = Split-Path -Parent $PSScriptRoot
$TP     = Join-Path $Root 'third_party'
$Deps   = Join-Path $Root 'deps'
$Fonts  = Join-Path $Root 'assets\fonts'
$Cache  = Join-Path $Deps '_downloads'
New-Item -ItemType Directory -Force $TP, $Deps, $Fonts, $Cache | Out-Null

# ---- pinned versions -------------------------------------------------------
$V = @{
    ffmpeg    = 'n8.1'
    clay      = 'v0.14'
    yyjson    = '0.13.0'
    miniaudio = '0.11.25'
    qrcodegen = 'v1.8.0'
    freetype  = 'VER-2-14-3'
    stb       = 'f58f558c120e9b32c217290b80bad1a0729fbb2c'   # nothings/stb master snapshot
    inter     = 'v4.1'
    lucide    = '1.59.0'
    sherpa    = '2.0.1'      # ships ONNX Runtime 1.28.2
    onnxruntime = '1.28.2'
    bzip2     = '1.0.8'
}

function Get-File([string]$Url, [string]$Out) {
    if ((Test-Path $Out) -and -not $Force) { Write-Host "  [cached] $(Split-Path -Leaf $Out)"; return }
    Write-Host "  GET $Url"
    $dir = Split-Path -Parent $Out
    New-Item -ItemType Directory -Force $dir | Out-Null
    & curl.exe -sSL --fail --retry 3 -m 900 -o "$Out.part" "$Url"
    if ($LASTEXITCODE -ne 0) { throw "download failed: $Url" }
    Move-Item -Force "$Out.part" $Out
}

function Expand-Fresh([string]$Zip, [string]$Dest) {
    if (Test-Path $Dest) { Remove-Item -Recurse -Force $Dest }
    $tmp = "$Dest._x"
    if (Test-Path $tmp) { Remove-Item -Recurse -Force $tmp }
    if ($Zip.EndsWith('.tar.gz')) {
        New-Item -ItemType Directory -Force $tmp | Out-Null
        & tar.exe -xzf $Zip -C $tmp
        if ($LASTEXITCODE -ne 0) { throw "tar failed: $Zip" }
    } elseif ($Zip.EndsWith('.tar.bz2')) {
        New-Item -ItemType Directory -Force $tmp | Out-Null
        & tar.exe -xjf $Zip -C $tmp
        if ($LASTEXITCODE -ne 0) { throw "tar failed: $Zip" }
    } else {
        Expand-Archive -Path $Zip -DestinationPath $tmp -Force
    }
    $inner = Get-ChildItem $tmp
    if ($inner.Count -eq 1 -and $inner[0].PSIsContainer) { Move-Item $inner[0].FullName $Dest; Remove-Item -Recurse -Force $tmp }
    else { Move-Item $tmp $Dest }
}

Write-Host "== FFmpeg $($V.ffmpeg) (LGPL shared, BtbN) =="
$ffVer = $V.ffmpeg.TrimStart('n')
$ffZip = Join-Path $Cache "ffmpeg-$($V.ffmpeg)-lgpl-shared.zip"
Get-File "https://github.com/BtbN/FFmpeg-Builds/releases/download/latest/ffmpeg-$($V.ffmpeg)-latest-win64-lgpl-shared-$ffVer.zip" $ffZip
if ($Force -or -not (Test-Path (Join-Path $Deps 'ffmpeg\include\libavcodec\avcodec.h'))) { Expand-Fresh $ffZip (Join-Path $Deps 'ffmpeg') }

Write-Host "== FreeType $($V.freetype) =="
$ftTgz = Join-Path $Cache "freetype-$($V.freetype).tar.gz"
Get-File "https://github.com/freetype/freetype/archive/refs/tags/$($V.freetype).tar.gz" $ftTgz
if ($Force -or -not (Test-Path (Join-Path $TP 'freetype\CMakeLists.txt'))) { Expand-Fresh $ftTgz (Join-Path $TP 'freetype') }

Write-Host "== single-file libraries =="
Get-File "https://github.com/nicbarker/clay/releases/download/$($V.clay)/clay.h" (Join-Path $TP 'clay\clay.h')
Get-File "https://raw.githubusercontent.com/ibireme/yyjson/$($V.yyjson)/src/yyjson.h" (Join-Path $TP 'yyjson\yyjson.h')
Get-File "https://raw.githubusercontent.com/ibireme/yyjson/$($V.yyjson)/src/yyjson.c" (Join-Path $TP 'yyjson\yyjson.c')
Get-File "https://raw.githubusercontent.com/mackron/miniaudio/$($V.miniaudio)/miniaudio.h" (Join-Path $TP 'miniaudio\miniaudio.h')
Get-File "https://raw.githubusercontent.com/nayuki/QR-Code-generator/$($V.qrcodegen)/c/qrcodegen.h" (Join-Path $TP 'qrcodegen\qrcodegen.h')
Get-File "https://raw.githubusercontent.com/nayuki/QR-Code-generator/$($V.qrcodegen)/c/qrcodegen.c" (Join-Path $TP 'qrcodegen\qrcodegen.c')
Get-File "https://raw.githubusercontent.com/nothings/stb/$($V.stb)/stb_image.h" (Join-Path $TP 'stb\stb_image.h')
Get-File "https://raw.githubusercontent.com/nothings/stb/$($V.stb)/stb_image_write.h" (Join-Path $TP 'stb\stb_image_write.h')

Write-Host "== fonts =="
$interZip = Join-Path $Cache "Inter-$($V.inter).zip"
Get-File "https://github.com/rsms/inter/releases/download/$($V.inter)/Inter-$($V.inter.TrimStart('v')).zip" $interZip
if ($Force -or -not (Test-Path (Join-Path $Fonts 'Inter-Regular.ttf'))) {
    $ix = Join-Path $Cache 'inter_x'
    Expand-Fresh $interZip $ix
    foreach ($w in 'Regular','Medium','SemiBold','Bold') {
        $src = Get-ChildItem -Recurse $ix -Filter "Inter-$w.ttf" | Select-Object -First 1
        Copy-Item $src.FullName (Join-Path $Fonts "Inter-$w.ttf") -Force
    }
    $lic = Get-ChildItem -Recurse $ix -Filter 'LICENSE*' | Select-Object -First 1
    if ($lic) { Copy-Item $lic.FullName (Join-Path $Fonts 'Inter-LICENSE.txt') -Force }
}
foreach ($w in 'Light','Regular','Medium','Bold','Black') {
    Get-File "https://github.com/notofonts/noto-cjk/raw/main/Sans/SubsetOTF/SC/NotoSansSC-$w.otf" (Join-Path $Fonts "NotoSansSC-$w.otf")
}
Get-File "https://raw.githubusercontent.com/notofonts/noto-cjk/main/Sans/LICENSE" (Join-Path $Fonts 'NotoSansSC-LICENSE.txt')
Get-File "https://cdn.jsdelivr.net/npm/lucide-static@$($V.lucide)/font/lucide.ttf" (Join-Path $Fonts 'lucide.ttf')
Get-File "https://cdn.jsdelivr.net/npm/lucide-static@$($V.lucide)/font/info.json" (Join-Path $Fonts 'lucide-info.json')
Get-File "https://cdn.jsdelivr.net/npm/lucide-static@$($V.lucide)/LICENSE" (Join-Path $Fonts 'lucide-LICENSE.txt')

# art-text library fonts (Google Fonts repository, SIL OFL 1.1; license texts are in assets/fonts/LibraryFonts-OFL.txt)
$gf = 'https://github.com/google/fonts/raw/main/ofl'
$artFonts = @{
    'MaShanZheng-Regular.ttf'          = "$gf/mashanzheng/MaShanZheng-Regular.ttf"
    'ZCOOLQingKeHuangYou-Regular.ttf'  = "$gf/zcoolqingkehuangyou/ZCOOLQingKeHuangYou-Regular.ttf"
    'ZCOOLXiaoWei-Regular.ttf'         = "$gf/zcoolxiaowei/ZCOOLXiaoWei-Regular.ttf"
    'ZhiMangXing-Regular.ttf'          = "$gf/zhimangxing/ZhiMangXing-Regular.ttf"
    'BebasNeue-Regular.ttf'            = "$gf/bebasneue/BebasNeue-Regular.ttf"
    'Orbitron-Variable.ttf'            = "$gf/orbitron/Orbitron%5Bwght%5D.ttf"
    'Cinzel-Variable.ttf'              = "$gf/cinzel/Cinzel%5Bwght%5D.ttf"
    'PlayfairDisplay-Variable.ttf'     = "$gf/playfairdisplay/PlayfairDisplay%5Bwght%5D.ttf"
}
foreach ($f in $artFonts.Keys) { Get-File $artFonts[$f] (Join-Path $Fonts $f) }

Write-Host "== local AI runtime: sherpa-onnx $($V.sherpa) + ONNX Runtime (DLLs loaded at run time), bzip2, ONNX Runtime C headers =="
# The DLLs are checked against the SHA-256 values pinned in src/vision/components.c before they are loaded.
$shName = "sherpa-onnx-v$($V.sherpa)-win-x64-shared-MT-Release-no-tts"
$shZip = Join-Path $Cache "$shName.tar.bz2"
Get-File "https://github.com/k2-fsa/sherpa-onnx/releases/download/v$($V.sherpa)/$shName.tar.bz2" $shZip
if ($Force -or -not (Test-Path (Join-Path $Deps "sherpa-onnx\$shName\include\sherpa-onnx\c-api\c-api.h"))) {
    $shDir = Join-Path $Deps 'sherpa-onnx'
    New-Item -ItemType Directory -Force $shDir | Out-Null
    Expand-Fresh $shZip (Join-Path $shDir $shName)
}
$bzZip = Join-Path $Cache "bzip2-$($V.bzip2).tar.gz"
Get-File "https://sourceware.org/pub/bzip2/bzip2-$($V.bzip2).tar.gz" $bzZip
if ($Force -or -not (Test-Path (Join-Path $Deps "bzip2\bzip2-$($V.bzip2)\bzlib.c"))) {
    New-Item -ItemType Directory -Force (Join-Path $Deps 'bzip2') | Out-Null
    Expand-Fresh $bzZip (Join-Path $Deps "bzip2\bzip2-$($V.bzip2)")
}
foreach ($h in 'onnxruntime_c_api.h', 'onnxruntime_error_code.h', 'onnxruntime_ep_c_api.h') {
    Get-File "https://raw.githubusercontent.com/microsoft/onnxruntime/v$($V.onnxruntime)/include/onnxruntime/core/session/$h" (Join-Path $Deps "onnxruntime\include\$h")
}
Get-File "https://www.apache.org/licenses/LICENSE-2.0.txt" (Join-Path $Root 'licenses\Apache-2.0.txt')
# background removal model (U2-Net "u2netp", Apache-2.0, 4.7 MB; SHA-256 pinned in src/vision/components.c)
Get-File "https://github.com/danielgatis/rembg/releases/download/v0.0.0/u2netp.onnx" (Join-Path $Deps 'matting_u2netp\u2netp.onnx')
# The speech / text recognition models are not fetched here: the program downloads them from the settings page (local AI components)
# (or: UltraWallCli.exe --components install asr | ocr).

Write-Host "== CA bundle (Mozilla, via curl.se) =="
Get-File "https://curl.se/ca/cacert.pem" (Join-Path $Root 'assets\certs\cacert.pem')

Write-Host "Done."
