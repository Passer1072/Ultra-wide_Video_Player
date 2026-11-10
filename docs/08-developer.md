# 开发者文档

## 1. 构建

环境：Windows 10/11，Visual Studio 2022（C/C++ 工作负载），CMake ≥ 3.25，Ninja，Python 3（仅用于生成素材库）。

```
powershell -ExecutionPolicy Bypass -File scripts/fetch_deps.ps1     首次：下载 FFmpeg 8.1 LGPL、FreeType、字体等依赖到 deps/
powershell -ExecutionPolicy Bypass -File scripts/build.ps1          构建 Release 到 build/release/bin
build\release\bin\uwtests.exe                                       单元测试
```

产物：

| 文件 | 说明 |
|---|---|
| `UltraWall.exe` | 图形界面程序（编辑器 / 播放器 / 展厅模式） |
| `UltraWallCli.exe` | 同一程序的控制台版本，用于命令行、脚本和测试 |
| `uwtests.exe` | 单元测试 |
| `assets/` | 字体、图标、证书、遥控网页、素材库、内置模板 |
| `docs/` | 使用手册（Markdown + 生成的 index.html） |

素材库和模板由脚本生成（输出已提交到 `assets/`，一般不需要重新生成）：

```
python scripts/gen_library.py      背景图片、装饰元素、特效/动效/艺术字预设（需要 numpy、Pillow）
python scripts/gen_templates.py    14 套内置模板
python scripts/build_docs.py       docs/*.md → docs/index.html
```

## 2. 架构

纯 C17，Win32 + Direct3D 11，无运行时依赖（静态 CRT）；FFmpeg 以 LGPL 动态库形式使用。

```
src/
  base/       内存、字符串、向量、文件、日志、线程
  platform/   窗口、输入法、文件对话框、显示器
  gfx/        D3D11 设备、渲染目标、着色器、图片加载
  font/       FreeType 动态字形图集
  ui/         Clay 布局 + SDF 批渲染器 + 即时模式控件
  media/      FFmpeg 解封装 / 解码（D3D11VA 零拷贝）、miniaudio 音频输出
  engine/     播放器：音频主时钟、片段预加载、转场、无缝循环、墙面视频、背景音乐
  compose/    合成：模糊延伸、区域背景、图层、动效、文字排版
  project/    数据模型、反射 JSON、.uwv 打包、场地配置、模板
  api/        Command API 注册表（AI / 遥控 / 脚本共用）
  ai/         WinHTTP SSE 客户端、Agent 循环、对话面板
  export/     离线逐帧渲染 + 编码封装
  kiosk/      守护进程、定时计划、局域网遥控 HTTP 服务
  app/        编辑器、播放器、设置、预设库界面
```

关键设计：

- **一套 Command API 四处共用**：编辑器、AI 工具调用、局域网遥控、脚本 (`--exec`) 调用的是同一批命令；每次修改进入撤销系统（基于项目 JSON 快照）。
- **显示区域**：`UwWallId` 中 0–2 是三面墙，3–4 是中墙两侧区域（`UW_ZONE_BAR_LEFT/RIGHT`）。每个区域有背景（含 `video_blur`「视频模糊延伸」）和图层栈。
- **时间轴纯函数**：所有动画只取决于时间轴时间，因此播放、拖动和导出的画面一致。

## 3. 命令行

```
UltraWall.exe                                  打开编辑器（新项目）
UltraWall.exe 项目.uwv                         一键全屏播放（双击 .uwv 时就是这样调用）
UltraWall.exe --edit 项目.uwv                  在编辑器中打开
UltraWall.exe --play 文件...                   全屏播放项目或普通视频文件
UltraWall.exe --kiosk                          展厅模式（守护 + 计划 + 遥控）
UltraWallCli.exe --render-frame 项目 --time 5 --out f.png [--div 4]
UltraWallCli.exe --export 项目 --out a.mp4 [--codec 0..4] [--div 2] [--fps 30] [--end 10]
                 codec: 0 HEVC, 1 AV1, 2 H.264, 3 ProRes(.mov), 4 VP9(.webm)
UltraWallCli.exe --exec 脚本.json 项目 [--out 结果.json]
UltraWallCli.exe --ai "指令" 项目 [--yes] [--out 结果.json]
UltraWallCli.exe --api-doc --out api.md         生成命令参考
UltraWallCli.exe --editor-shot 项目 --size 1920x1080 --sel N --out ui.png
UltraWallCli.exe --sysinfo / --bench 项目
```

环境变量：`UW_SETTINGS_DIR` 指定设置目录（测试隔离）；`UW_AI_KEY` 临时提供 AI Key（不保存）。

脚本格式（`--exec`）：

```json
[
  { "cmd": "set_wall_split", "args": { "preset": "1:2:1" } },
  { "cmd": "apply_template", "args": { "name": "01_enterprise_blue" } },
  { "cmd": "update_layer", "args": { "id": "nope" }, "expect_fail": true }
]
```

测试脚本位于 `tests/scripts/`（`api_basic`、`api_zones`、`api_library`、`api_text`）。

## 4. 文件格式

### `.uwv` 项目包

```
Header (64 B, "UWV1")
素材 Blob × N（4 KB 对齐，不压缩，可直接被 FFmpeg 读取）
Manifest（项目 JSON）
TOC（id、偏移、大小、CRC32、MIME）
Footer（64 B，"UWVEND01" + TOC 偏移）
```

- 再次保存同一文件时只追加新素材和新的 Manifest/TOC（增量保存）；废弃空间超过 30% 时自动整理。
- 文件末尾损坏时会向前查找上一个有效的 Footer 恢复。
- 播放时通过自定义 AVIOContext 直接读取包内偏移，无需解包。

### 项目 JSON（Manifest）

主要字段：`canvas`（width、height、split、safe_margin、bar_width）、`assets`、`clips`、`fill`、`walls`（left / center / right / bar_left / bar_right，每个含 `bg` 与 `layers`）、`wall_link`、`loop`、`bgm`。字段说明可用命令 `get_property_schema` 查询（layer / text / clip / fill / wall_background）。

### `.uwtpl` 模板

```json
{
  "format": "UltraWall template", "version": 1,
  "name": "…", "category": "…", "description": "…", "palette": ["#…"],
  "wall_link": "none",
  "fill": { … },                                 // 可选
  "regions": {
    "left":     { "ref": [1920, 1080], "bg": { … }, "layers": [ … ] },
    "bar_left": { "ref": [960, 1080],  "bg": { "type": "video_blur" }, "layers": [] }
  },
  "embedded": { "img1.png": "<base64>" }         // 用户模板打包的图片
}
```

- `ref` 是设计时区域的尺寸；套用时按当前区域尺寸重新定位（位置按比例，大小取较小的缩放系数）。
- 素材引用：`lib:backgrounds/xxx.jpg`（内置库）、`tpl:文件名`（`embedded` 中的数据）、`file:绝对路径`（大视频）、`$logo`（项目 Logo 或占位图）。

### `.uwvenue` 场地配置

```json
{ "format": "UltraWall venue", "version": 1, "name": "标准三面墙 7680×1080",
  "canvas_width": 7680, "canvas_height": 1080, "left_width": 1920, "center_width": 3840, "right_width": 1920,
  "safe_margin": 60, "bar_width": 0, "note": "…" }
```

### 素材库

`assets/library/library.json`（背景、装饰）、`effects.json`、`motions.json`、`textstyles.json`。新增素材：把文件放进对应文件夹，并在 JSON 中添加条目（或修改 `scripts/gen_library.py` 后重新生成）。

## 5. Command API

完整命令列表见 [Command API 参考](api-reference.md)（由 `UltraWallCli.exe --api-doc` 自动生成）。命令标记：

- **只读**：不修改任何内容；
- **危险**：AI 在「自动审批」模式下需要用户批准；
- **遥控**：允许局域网遥控调用。

新增命令：在 `src/api/api_cmds*.c` 的命令表中添加 `{名称, 分组, 标记, 中文说明, 参数 JSON Schema, 处理函数}`，它会自动出现在 AI 工具列表、脚本和 API 文档中。

## 6. 第三方组件与许可

FFmpeg（LGPL 2.1，动态链接）、FreeType（FTL）、Clay（zlib）、yyjson（MIT）、miniaudio（MIT-0）、stb（MIT）、QR Code generator（MIT）；字体：Inter、思源黑体 Noto Sans SC 以及 8 款艺术字体（SIL OFL 1.1，见 `assets/fonts/LibraryFonts-OFL.txt`）；图标：Lucide（ISC）。素材库中的背景图片与装饰元素均由 `scripts/gen_library.py` 程序化生成，为本软件原创内容。
