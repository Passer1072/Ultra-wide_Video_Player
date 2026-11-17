"""Collects third-party license texts (verbatim from the vendored sources) into licenses/THIRD-PARTY-NOTICES.txt."""
import os, re

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TP = os.path.join(ROOT, 'third_party')


def read(*p):
    return open(os.path.join(*p), encoding='utf-8', errors='replace').read()


def block_after(text, marker, end='*/'):
    i = text.rfind(marker)
    if i < 0:
        return ''
    j = text.find(end, i)
    return text[i:j if j > 0 else None].strip()


def head_comment(text):
    m = re.match(r'\s*/\*(.*?)\*/', text, re.S)
    return m.group(1).strip() if m else ''


parts = []
def add(name, version_note, body):
    parts.append('=' * 100 + '\n%s%s\n' % (name, version_note) + '=' * 100 + '\n' + body.strip() + '\n')

add('Clay (UI layout)', ' - modified: scroll container capacity raised (marked "UltraWall:" in clay.h)', block_after(read(TP, 'clay', 'clay.h'), 'zlib/libpng license'))
add('FreeType', ' - FreeType License (FTL)', read(TP, 'freetype', 'docs', 'FTL.TXT') if os.path.exists(os.path.join(TP, 'freetype', 'docs', 'FTL.TXT')) else read(TP, 'freetype', 'LICENSE.TXT'))
mini = read(TP, 'miniaudio', 'miniaudio.h')
i = mini.rfind('This software is available as a choice of the following licenses')
add('miniaudio', ' - public domain / MIT No Attribution', mini[i:mini.find('*/', i)] if i > 0 else 'MIT-0 / public domain (see miniaudio.h)')
add('yyjson', ' - MIT', head_comment(read(TP, 'yyjson', 'yyjson.h')))
add('QR Code generator library (C)', ' - MIT', head_comment(read(TP, 'qrcodegen', 'qrcodegen.h')))
add('Lua 5.4.9 (interactive scripts)', ' - MIT; only the core and the base / coroutine / table / string / math / utf8 libraries are compiled in',
    read(TP, 'lua', 'LICENSE'))
add('stb_image / stb_image_write', ' - MIT / public domain', block_after(read(TP, 'stb', 'stb_image.h'), 'This software is available under 2 licenses'))
# ---- local AI runtime (shipped as unmodified DLLs, loaded at run time) and the models the user may download ----
apache = os.path.join(ROOT, 'licenses', 'Apache-2.0.txt')           # fetched by scripts/fetch_deps.ps1
apache_text = read(apache) if os.path.exists(apache) else 'Apache License, Version 2.0 - full text: https://www.apache.org/licenses/LICENSE-2.0.txt'
add('sherpa-onnx 2.0.1 (speech recognition runtime)', ' - Apache License 2.0; unmodified sherpa-onnx-c-api.dll from the official release',
    'Copyright (c) the k2-fsa / Next-gen Kaldi authors.\nSource code: https://github.com/k2-fsa/sherpa-onnx\n\n' + apache_text)
add('ONNX Runtime 1.28.2', ' - MIT; unmodified onnxruntime.dll / onnxruntime_providers_shared.dll (from the sherpa-onnx release package), C API headers',
    """MIT License

Copyright (c) Microsoft Corporation

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

Source code: https://github.com/microsoft/onnxruntime""")
add('U2-Net "u2netp" model (background removal)', ' - Apache License 2.0; unmodified u2netp.onnx as published by the rembg project',
    'Xuebin Qin, Zichen Zhang, Chenyang Huang, Masood Dehghan, Osmar R. Zaiane, Martin Jagersand: "U2-Net: Going Deeper with Nested U-Structure '
    'for Salient Object Detection", Pattern Recognition 2020.\nhttps://github.com/xuebinqin/U-2-Net  -  ONNX file: https://github.com/danielgatis/rembg\n\n' + apache_text)
bz = os.path.join(ROOT, 'deps', 'bzip2', 'bzip2-1.0.8', 'LICENSE')
add('bzip2 / libbzip2 1.0.8', ' - BSD-style licence; compiled in to unpack component packages', read(bz) if os.path.exists(bz) else 'https://sourceware.org/bzip2/')
add('Models downloaded on request (not part of this package)', '',
    'These files are downloaded only when the user installs a component in Settings > 本地 AI 组件; they run on this computer.\n\n'
    '- SenseVoiceSmall (speech recognition): FunAudioLLM / Alibaba Tongyi Lab, FunASR Model Open Source License Agreement 1.1\n'
    '  https://github.com/FunAudioLLM/SenseVoice  -  ONNX export by the sherpa-onnx project. The licence asks for attribution: the model name and\n'
    '  its source are shown in the settings page, the download dialog and here.\n'
    '- silero VAD (voice activity detection): Silero Team, MIT  -  https://github.com/snakers4/silero-vad\n'
    '- PP-OCRv5 mobile detection / recognition models (text in pictures): PaddlePaddle / PaddleOCR authors, Apache License 2.0\n'
    '  https://github.com/PaddlePaddle/PaddleOCR  -  ONNX conversions published by RapidAI/RapidOCR (Apache License 2.0).')
ff = os.path.join(ROOT, 'deps', 'ffmpeg', 'LICENSE.txt')
add('FFmpeg 8.1 (BtbN win64 LGPL shared build)', ' - GNU LGPL v2.1 or later, used as unmodified dynamic libraries (av*.dll, sw*.dll)',
    (read(ff) if os.path.exists(ff) else '') + '\n\nSource code: https://ffmpeg.org/download.html  /  build scripts: https://github.com/BtbN/FFmpeg-Builds')
add('Fonts', '', 'Inter, Noto Sans SC (思源黑体), Ma Shan Zheng, ZCOOL QingKe HuangYou, ZCOOL XiaoWei, Zhi Mang Xing, Orbitron, Bebas Neue, Cinzel, '
    'Playfair Display: SIL Open Font License 1.1 - full texts in assets/fonts/*LICENSE*.txt and assets/fonts/LibraryFonts-OFL.txt.\n'
    'Lucide icons: ISC License - assets/fonts/lucide-LICENSE.txt.')
add('Preset library artwork', '', 'Background images, decorations and templates in assets/library and assets/templates are original works generated by '
    'scripts/gen_library.py and scripts/gen_templates.py for UltraWall Studio.')

os.makedirs(os.path.join(ROOT, 'licenses'), exist_ok=True)
out = os.path.join(ROOT, 'licenses', 'THIRD-PARTY-NOTICES.txt')
open(out, 'w', encoding='utf-8').write('UltraWall Studio - third-party notices\n\n' + '\n'.join(parts))
print('wrote', out, sum(len(p) for p in parts), 'chars')
