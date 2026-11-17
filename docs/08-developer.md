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
| `UltraWall.exe` | 图形界面程序（启动页 / 播放模式 / 编辑器 / 全屏播放器 / 展厅模式） |
| `UltraWallCli.exe` | 同一程序的控制台版本，用于命令行、脚本和测试 |
| `uwtests.exe` | 单元测试 |
| `assets/` | 字体、图标、证书、遥控网页、素材库、内置模板、内置互动组件（`assets/interactive/components/*.lua`） |
| `docs/` | 使用手册（Markdown + 生成的 index.html） |

素材库和模板由脚本生成（输出已提交到 `assets/`，一般不需要重新生成）：

```
python scripts/gen_library.py      背景图片、装饰元素、特效/动效/艺术字预设（需要 numpy、Pillow）
python scripts/gen_templates.py    23 套内置模板
python scripts/build_docs.py       docs/*.md → docs/index.html
python scripts/gen_notices.py      第三方许可 → licenses/THIRD-PARTY-NOTICES.txt
powershell -ExecutionPolicy Bypass -File scripts/package.ps1    构建并打包 dist/UltraWall-Studio-<版本>-win64.zip
```

互动脚本的接口参考和 AI 编程指南由程序生成，接口改动后重新生成：

```
UltraWallCli.exe --script-api-doc --out docs/script-api.md
UltraWallCli.exe --script-api-doc --guide --out docs/ai-script-guide.md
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
  interact/   互动脚本运行时：Lua 沙箱、绘图 g、uw 接口、触摸分发、接口表与文档生成、无界面试运行
  app/        启动页、播放模式、编辑器、全屏播放器、设置、预设库界面、互动分页
third_party/lua/   Lua 5.4.9 源码（只编译核心和 base / coroutine / table / string / math / utf8 库）
```

关键设计：

- **一套 Command API 四处共用**：编辑器、AI 工具调用、局域网遥控、脚本 (`--exec`) 调用的是同一批命令；每次修改进入撤销系统（基于项目 JSON 快照）。
- **显示区域**：`UwWallId` 中 0–2 是三面墙，3–4 是中墙两侧区域（`UW_ZONE_BAR_LEFT/RIGHT`）。每个区域有背景（含 `video_blur`「视频模糊延伸」）和图层栈。
- **时间轴纯函数**：入场动画等只取决于时间轴时间，因此播放、拖动和导出的画面一致。
- **自由时钟**：墙面程序化动效和循环动画使用 `ComposeFrame.t_free`（播放器的绝对时间，不随视频循环回绕）；着色器用的时间每 3600 秒换算一次并做 1.5 秒交叉淡化。因此视频循环时墙面动效没有接缝。入场动画仍按时间轴时间和圈数 (`iteration`) 计算。
- **视频画面框与多轨**：中墙视频的位置大小由 `project_video_frame()` 决定（自动 = 第一段视频的比例放到最大，手动 = `vframe`），两侧区域是画面框左右的剩余空间；`project_clip_rect()` / `project_tclip_rect()` 在画面框或片段自己的矩形里按适配方式摆放画面。V1 是播放列表，V2.. 视频轨与 A2.. 音轨是 `UwTrack` + `UwTrackClip`，由 `playback.c` 的 `TrackPlayer` 池解码，叠加视频在合成器里画在两侧区域背景之后、图层之前，声音在 `audio_render` 混音（导出走 `playback_manual_mix`）。
- **时间轴界面**（`app/editor_timeline.c`）：整条时间轴是一个自绘元素；片段的移动和裁剪只在拖动结束时写入项目，拖动过程用预览数据绘制，避免播放器反复重开解码器。
- **播放核心**（`app/player_core.c`）：加载项目、`Playback` + `Composer`、互动运行时、逐帧渲染到目标矩形。全屏播放器（`player_app.c`，F5 / `--play` / 展厅模式）和播放模式界面（`player_ui.c`）共用它；`main.c` 在启动页、播放模式、编辑器之间切换（`app_mode.h`）。
- **互动运行时**（`interact/`）：
  - 每个项目一个 Lua 状态，每个组件实例一个独立环境（元表回落到共享的全局表）；`prelude.lua` 用 Lua 写定时器、补间、协程流程，构建时编译成字节数组嵌进程序。
  - 沙箱：自定义分配器限制 64 MB；`lua_sethook` 计数钩子检查耗时（每次回调 60 ms，加载 + `init` 1.5 s），画文字 / 图片等原生调用的耗时不计入；连续出错 3 次停用该脚本。
  - 绘图：`layers.c` 遇到 `script` 图层时设置好变换和裁剪，再回调组件的 `draw(g)`；`g.*` 直接映射到批渲染器。大字号文字按档位缓存字形后缩放绘制，避免每帧光栅化。
  - 触摸：`window.c` 处理 `WM_POINTER*`（每根手指一个编号，鼠标是 0 号）；按下时用图层四边形命中最上层的组件，同一手指后续事件发给同一组件；另外广播给 `uw.on("touch")`。
  - 视频控制：`playback.c` 的“停留区间”把单片段无缝循环推广到时间轴上任意一段，`uw.video.jump` / `hold` 都基于它，循环点没有接缝。
  - 运行副本：互动运行时总是作用于项目的克隆（`project_clone`），保存的项目不会被脚本改动；编辑器里的「互动预览」同样使用克隆。
  - **接口表只有一份**：`interact_api.c` 里的表同时生成接口参考、`uw.d.lua`、AI 编程指南和 AI 工具 `get_script_api` 的返回；单元测试检查接口表的每一项都有签名和说明，并检查三份生成文档的内容。

## 3. 命令行

```
UltraWall.exe                                  启动页（设置了「下次直接进入」时直接进入对应模式）
UltraWall.exe 文件...                          播放模式并播放第一个（双击 .uwv 时就是这样调用；有超宽屏时自动全屏）
UltraWall.exe --home                           强制显示启动页
UltraWall.exe --player [文件...]               播放模式
UltraWall.exe --edit [项目.uwv]                在编辑器中打开
UltraWall.exe --live-preview                   联调预览端：等待编辑端连接，全屏显示它正在编辑 / 播放的项目
UltraWall.exe --play 文件...                   纯输出的全屏播放器（F11 窗口 / 全屏，连按两次 Esc 退出）
UltraWall.exe --kiosk                          展厅模式（守护 + 计划 + 遥控）
UltraWallCli.exe --render-frame 项目 --time 5 --out f.png [--div 4]
UltraWallCli.exe --export 项目 --out a.mp4 [--codec 0..4] [--div 2] [--fps 30] [--end 10]
                 codec: 0 HEVC, 1 AV1, 2 H.264, 3 ProRes(.mov), 4 VP9(.webm)
UltraWallCli.exe --exec 脚本.json 项目 [--out 结果.json]
UltraWallCli.exe --ai "指令" 项目 [--yes] [--out 结果.json]
UltraWallCli.exe --api-doc --out api.md         生成命令参考
UltraWallCli.exe --pack 项目.json --out 项目.uwv  把 JSON 清单（素材用 src 指向文件）打包成 .uwv
UltraWallCli.exe --editor-shot 项目 --size 1920x1080 --sel N --out ui.png
UltraWallCli.exe --home-shot / --player-shot [文件...] --size 1600x900 --out ui.png
UltraWallCli.exe --play-test 项目或视频 [--time 跳转秒] [--end 秒]    无界面重放编辑器的 跳转 / 暂停 / 播放 序列，检查不会卡在“缓冲中”
UltraWallCli.exe --sysinfo / --bench 项目

互动脚本：
UltraWallCli.exe --script-check 脚本.lua | 项目.uwv | 项目.json [--json]   编译检查，列出声明的参数
UltraWallCli.exe --script-run 项目 [--frames 600] [--events "0.5,tap,960,540;2,event,next"]
                 [--out 截图.png] [--div 4] [--report 报告.json]          无界面试运行并注入事件
                 事件：秒,tap|down|move|up,x,y（画布像素） / 秒,event,名字 / 秒,key,键名
UltraWallCli.exe --script-api-doc [--decl | --guide] [--out 文件]         接口参考 / uw.d.lua / AI 编程指南
```

`--script-run` 的报告（JSON）包含 `ok`、`errors`（脚本名、行号、错误文字）、`log`（`print` 输出）、`scripts_running` / `scripts_failed`、模拟的帧数和秒数、每帧平均耗时 `ms_per_frame`；配合 `--out` 的截图，外部 AI 可以用它自检。

环境变量：`UW_SETTINGS_DIR` 指定设置目录（测试隔离）；`UW_AI_KEY` 临时提供 AI Key（不保存）。

调试与测试用的环境变量：

| 变量 | 作用 |
|---|---|
| `UW_DEBUG_OVERLAY=1` | 启动时打开调试面板（也可按 `F12`）：界面帧率、GPU 合成耗时、各路视频的解码 / 显示帧率 |
| `UW_AUTOPLAY=1` | 编辑器启动后自动播放 |
| `UW_MAX_FPS` | 界面帧率上限（默认 60） |
| `UW_SHOT_EVENTS` | `--editor-shot` 时向界面注入输入事件，用来在无头环境下测试真实控件：`m x,y` 移动、`d` / `u` 按下 / 抬起、`D` 双击、`r` 右键、`w n` 滚轮、`k 键` 按键、`M 位` 修饰键（1 Shift 2 Ctrl 4 Alt）、`f n` 多渲染几帧、`s 路径` 保存当前截图，用 `;` 分隔 |
| `UW_SHOT_LAYER=墙:序号` | `--editor-shot` 时选中指定图层 |
| `UW_SHOT_SCROLL=像素` | `--editor-shot` 时滚动左侧列表和属性面板 |
| `UW_SHOT_SCRIPT=脚本名[:行号]` | `--editor-shot` 时打开该脚本的代码编辑器（并跳到行号） |
| `UW_SHOT_IXPREVIEW=1` | `--editor-shot` 时开启互动预览（配合 `UW_SHOT_EVENTS` 在画布上点击） |
| `UW_SHOT_SYNC=文件夹` | `--editor-shot` 时把脚本同步到该文件夹（测试「同步到文件夹」） |
| `UW_PLAYER_EVENTS` | 全屏播放器的按键脚本：`秒 键` 用 `;` 分隔，键可以是 `F11`、`ESC`、`SPACE`、字母或虚拟键码（测试真全屏和连按 Esc） |
| `UW_RENDER_TFREE` / `UW_RENDER_ITER` | `--render-frame` 时指定自由时钟和循环圈数，用来检查循环接缝（见 `tests/loop_seam.py`） |

脚本格式（`--exec`）：

```json
[
  { "cmd": "set_wall_split", "args": { "preset": "1:2:1" } },
  { "cmd": "apply_template", "args": { "name": "01_enterprise_blue" } },
  { "cmd": "update_layer", "args": { "id": "nope" }, "expect_fail": true }
]
```

测试脚本位于 `tests/scripts/`（`api_basic`、`api_zones`、`api_library`、`api_text`、`api_presets`、`api_template_roles`、`api_ui`、`api_tracks`、`api_interact`、`api_vision`、`api_source`、`api_bars`、`api_join`）。`api_tracks` 需要 `testdata/clipA_1080p_h264.mp4 testdata/clipD_720p_4x3.mp4 testdata/tone_660.m4a` 作为输入。

单元测试 `uwtests.exe`（529 项检查）覆盖 JSON 往返、反射补丁、时间轴、视频画面框几何、轨道数据、版本迁移、`.uwv` 包、AI 会话，以及互动运行时：沙箱（`io` / `os` / `load` 不可用）、死循环和内存炸弹被中断、参数解析、脚本素材与图层的 JSON 往返、事件与触摸分发、每个内置组件的试运行、接口说明完整性。`python tests/loop_seam.py` 渲染循环点前后的两帧，检查墙面动效没有跳变。

### 看懂视频、自定义动效、联调预览（开发说明）

- **看懂视频**（`src/vision/`、`src/ai/vision.c`、`src/api/api_cmds_vision.c`）：`UltraWallCli --analyze-video <视频|项目> [--out 目录]` 输出故事板和 dossier.json；`--asr-test <视频> [--out json]` 只跑语音识别。命令 `analyze_video` / `inspect_video` / `review_design` / `look_at` 是异步命令（`ApiAsync`：start 在主线程检查参数，step 每帧推进需要显卡的部分，网络和解码在后台线程，finish 写结果）。`look_at` 看墙角时返回 `corner_measured`（程序量出的两侧颜色与结论）。
- **测试开关**：`UW_VISION_MOCK=<answers.json>` 用预设回答代替看图模型（`tests/data/vision_mock.json`，键 overview / inspect / look / review / closer / default），`UW_VISION_ASR=0`、`UW_VISION_OCR=0` 关闭语音 / 文字识别，`UW_VISION_THINKING=1` 打开看图模型的思考。离线全流程：`tests/scripts/api_vision.json`。
- **自定义动效**（`src/compose/fxcode.c`）：背景和动效图层可以带 `fx_code`（HLSL 语句，写 `col` / `alpha`）。它被包进 `shaders/fx_ps.hlsl` 的 main（同样的输入：`q`、`px`、`time`、`density`、`size`、`inten`、`base`、`palette()` 等；需要函数时写在前面，再单独一行 `//@main`），运行时用 D3DCompile 编译（ps_5_0）并按源码缓存；编译失败时不画动效。`fx_ps.hlsl` 和 `common.hlsli` 的文本在构建时嵌入程序，内置动效的源码由此取出。`fx_code` 是驻留字符串（`RF_ISTR`，`refl_intern`），结构体可以直接拷贝。命令：`get_effect_source`、`set_effect_code`（先编译，带行号的错误）、`get_template_source`、`save_template_source`；测试 `tests/scripts/api_source.json`。
- **两侧区域跟随片段**：`canvas.bars_follow = "clip"` 时合成器按当前片段的画面矩形覆盖两侧区域的宽度（`project_set_bar_override`），`bars_transition`（transition / timed / cut）、`bars_duration`、`bars_ease`（smooth / linear / out / back）决定从上一段的宽度过渡过来的方式；片段的 `bars_keep` 让这一段不参与。测试 `tests/scripts/api_bars.json`。
- **区域联动**：两侧区域的 `join`（`walls.bar_left.join`）让它与相邻的墙成为一组。`project_region_joined()`、`project_join_rect()`（墙 ∪ 两侧区域的设计宽度）、`project_join_rect_live()`。`compose.c` 的 `draw_region_bg()` 对组内每个区域设置裁剪后调用 `layers_draw_bg_group()`：用墙的背景在组矩形上画一次；动效通过 `g_yuv_g`（偏移 + 实际绘制尺寸）保持坐标原点不变，所以两侧区域随片段变宽时图案不滑动。组内图层按组矩形裁剪。`set_zone mode=join`；测试 `tests/scripts/api_join.json`。
- **真实转角与畸变矫正**：`canvas.corners`（0 = 跟随分界线）、`corner_lock`、`corner_hide`、`canvas.warp`（`UwWarp`）。`project_warp_params()` 由观看距离算出每个转角的幅度 `A = K / (r0 − K)`，`K = (a + b) / (2/Rin + 2/Rout)`，`a = hx / r0`、`b = d / r0`（`hx` = 两个转角间距的一半，`d` = 观看距离，`r0 = √(hx² + d²)`），再乘强度；`s(x) = 1 + Σ A (1 − |x − c| / R)²`，画面以视线高度为基准竖向缩放 `s(x)`。着色器 `shaders/warp_ps.hlsl`，`composer_present_warp()`；用在 `player_core_present()`、场地调整页（测试图先画到离屏图再矫正）、导出（`ExportOptions.warp`）、`--render-frame … --warp`；`player_core_to_canvas()` 用 `project_unwarp_y()` 反算触摸。场地配置 `.uwvenue` 也保存 `corners` 和 `warp`。
- **联调预览**（`src/app/live_link.c`）：一条 TCP 连接（端口 47800），帧格式 `u32 长度, u32 类型, 数据`；类型：HELLO（配对码）/ WELCOME / DENY、PKG_BEGIN / PKG_DATA / PKG_END（整个项目包，素材变化时重发）、PROJECT（项目 JSON，编辑后发送；素材沿用预览端已有的包）、STATE（播放状态、时间、是否在场地调整、场景、画布与分区几何，双向）、BYE。预览端每秒在 UDP 47801 广播一次，供编辑端列出。预览端就是编辑器进程，常驻在场地调整页的“展示”状态（`venue_adjust_present`）。测试开关：`UW_LIVE_HOST=1`、`UW_LIVE_CODE=123456`、`UW_LIVE_CONNECT=ip,配对码`、`UW_LIVE_TEST_EDIT=1`，配合 `--editor-shot` 可以在一台电脑上用两个进程离屏测试。
- **界面测试**：`UW_SHOT_DUMP=<目录>` + `UW_SHOT_DT=<秒>` 让 `--editor-shot` 把每一帧都存下来（查闪烁），`UW_SHOT_VENUE_ADJUST=1` 直接进入场地调整页。

## 4. 文件格式

### `.uwv` 项目包

完整规范见 [.uwv 文件格式规范](uwv-format.md)。简要结构：

```
Header (64 B, "UWV1")
素材 Blob × N（4 KB 对齐，不压缩，可直接被 FFmpeg 读取）
Manifest（项目 JSON，互动脚本的源码也在这里）
TOC（id、名称、偏移、大小、CRC32）
Footer（64 B，"UWVEND01" + Manifest / TOC 的偏移和大小 + Manifest CRC32）
```

- 再次保存同一文件时只追加新素材和新的 Manifest/TOC（增量保存）；废弃空间超过 30% 时自动整理。
- 文件末尾损坏时会向前查找上一个有效的 Footer 恢复。
- 播放时通过自定义 AVIOContext 直接读取包内偏移，无需解包。

### 项目 JSON（Manifest）

主要字段：`canvas`（width、height、split、safe_margin、bar_width、video_frame、bars_follow）、`assets`（`script` 类型的素材带 `code` 源码）、`clips`（含 `own_frame` / `frame`）、`tracks` 与 `track_clips`（V2.. / A2..）、`fill`、`walls`（left / center / right / bar_left / bar_right，每个含 `bg`、`layers`、`mode`、`template`、`content`；`script` 图层带 `params`）、`wall_link`、`loop`、`bgm`、`interactive`（`api` 接口版本、`scripts` 总控脚本列表）。清单版本当前为 3。字段说明可用命令 `get_property_schema` 查询（layer / text / clip / track_clip / track / fill / wall_background）。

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

### `.uwplugin` 插件

`{"format":"UltraWall plugin","version":1,"plugin":{...}}`，`plugin` 与项目清单 `plugins` 数组里的对象相同（含 `code` 和 `params`）。插件库在 `%APPDATA%\UltraWall\plugins\`。插件代码是 HLSL 函数体：能用 `canvas(uv)`、`blurred(uv)`、`uv`、`px`、`size`、`lines`（分界线 / 两侧区域边界）、`picture`（主视频清晰画面的范围）、`corners`、`time`、`color1/2` 和按名字的参数；`get_plugin_source` 返回带全部声明的完整源码和写法说明。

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

互动相关的命令在 `api_cmds_interact.c`：`list_scripts`、`read_script`、`write_script`（写入即编译，返回错误行号和参数）、`edit_script`、`delete_script`、`add_script_layer`、`update_script_params`、`set_director_script`、`list_components`、`add_component`、`test_script`（无界面试运行并注入事件）、`get_script_log`、`get_script_api`、`interactive_preview`。

## 互动脚本与外部工具

- 接口参考：[互动脚本接口参考](script-api.md)；写法规则和示例：[AI 编程指南](ai-script-guide.md)。
- 编辑器「互动 › 同步到文件夹」导出 `*.lua`、`AGENTS.md`、`uw.d.lua`（Lua Language Server 的类型声明）、`.luarc.json` 和 `check.cmd`，编辑器每秒检查一次双向同步，文件夹里的改动优先。
- 新增内置组件：把 `.lua` 放进 `assets/interactive/components/`（文件头写 `uw.meta` 和 `uw.param`），单元测试 `test_interact_probe` 会自动试运行它。

## 6. 第三方组件与许可

FFmpeg（LGPL 2.1，动态链接）、FreeType（FTL）、Clay（zlib）、yyjson（MIT）、miniaudio（MIT-0）、stb（MIT）、QR Code generator（MIT）、Lua 5.4.9（MIT）；字体：Inter、思源黑体 Noto Sans SC 以及 8 款艺术字体（SIL OFL 1.1，见 `assets/fonts/LibraryFonts-OFL.txt`）；图标：Lucide（ISC）。素材库中的背景图片与装饰元素均由 `scripts/gen_library.py` 程序化生成，为本软件原创内容。
