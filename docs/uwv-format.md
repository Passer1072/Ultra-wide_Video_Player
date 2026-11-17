# .uwv 文件格式规范 1.0

本文定义 UltraWall Studio 的项目文件 `.uwv`：一个单文件容器，里面装着素材（视频、图片、音频、字体）、项目清单（JSON）以及互动脚本（Lua）。读完本文，你可以自己写程序读取或生成 `.uwv`，也可以判断别人给的文件能做什么、不能做什么。

> 适用版本：UltraWall Studio 0.3 及以后。本文中“必须 / 应当 / 可以”的含义同 RFC 2119 的 MUST / SHOULD / MAY。

## 1. 三个版本号

| 版本号 | 当前值 | 位置 | 什么时候变 |
|---|---|---|---|
| 容器版本 | `1` | 文件头、文件尾的 `version` | 二进制布局变化时（极少） |
| 清单版本 | `3` | 清单根对象的 `version` | 项目数据结构有不兼容的变化时 |
| 互动接口版本 | `1` | 清单 `interactive.api`、脚本里的 `uw.api` | 脚本接口有不兼容的变化时 |

清单版本历史：`1` 首个版本；`2` 加入模板内容角色（`role`、`from_template`）；`3` 加入互动内容（`script` 素材、`script` 图层、`interactive` 段）。

## 2. 容器结构

所有整数都是 **小端序**。文件从头到尾依次是：

```
┌──────────────────────────────┐ 0
│ 文件头 64 B                   │
├──────────────────────────────┤ 4096 的整数倍
│ 素材数据块 1（原样存放）        │
├──────────────────────────────┤ 4096 的整数倍
│ 素材数据块 2 …                │
├──────────────────────────────┤ 4096 的整数倍
│ 项目清单（UTF-8 JSON）         │
│ 目录（UTF-8 JSON 数组）        │
│ 文件尾 64 B                   │
└──────────────────────────────┘ 文件末尾
```

### 2.1 文件头（64 字节）

| 偏移 | 长度 | 内容 |
|---|---|---|
| 0 | 4 | 魔数 `UWV1`（ASCII） |
| 4 | 4 | u32 容器版本，当前 `1` |
| 8 | 8 | 保留，写 0 |
| 16 | 48 | 标签 `UltraWall Studio package`，其余补 0（仅供人识别，读取时忽略） |

### 2.2 素材数据块

- 每个块从 **4096 字节对齐** 的位置开始，块之间的空隙填 0。
- 块的内容就是原始文件的字节（mp4、png、ttf……），**不压缩、不加密**。播放器直接从文件里按偏移读取视频，不需要解压到临时目录。
- 块用一个 ID 标识（例如 `b3f9a01c2`），清单里的素材通过 `blob` 字段引用它。
- 互动脚本 **不是** 数据块：脚本源码直接写在清单里（见 §5）。

### 2.3 项目清单

UTF-8 JSON 对象，格式见 §3。写入时紧跟在最后一个数据块之后（对齐到 4096）。

### 2.4 目录（TOC）

UTF-8 JSON 数组，紧跟在清单后面，每个元素描述一个数据块：

```json
[{ "id": "b3f9a01c2", "name": "主视频.mp4", "offset": 4096, "size": 734003200, "crc": 2864434397 }]
```

| 字段 | 类型 | 说明 |
|---|---|---|
| `id` | 字符串 | 数据块 ID，最长 23 字节 |
| `name` | 字符串 | 原始文件名（仅供人看） |
| `offset` | 整数 | 数据块在文件中的起始字节 |
| `size` | 整数 | 数据块字节数 |
| `crc` | 整数 | 数据块内容的 CRC-32（IEEE 802.3，与 zlib 的 `crc32` 相同） |

### 2.5 文件尾（64 字节）

| 偏移 | 长度 | 内容 |
|---|---|---|
| 0 | 8 | 魔数 `UWVEND01` |
| 8 | 8 | i64 清单偏移 |
| 16 | 8 | i64 清单字节数 |
| 24 | 8 | i64 目录偏移 |
| 32 | 8 | i64 目录字节数 |
| 40 | 4 | u32 清单的 CRC-32 |
| 44 | 4 | u32 容器版本，当前 `1` |
| 48 | 16 | 保留，写 0 |

### 2.6 读取步骤

1. 读前 4 字节，必须是 `UWV1`；文件至少 128 字节。
2. 读最后 64 字节作为文件尾，检查魔数 `UWVEND01`，并检查清单和目录都落在文件头之后、文件尾之前。
3. 读清单，计算 CRC-32，必须等于文件尾里的值；不相等就视为损坏。
4. 读目录。偏移或大小越界的条目应当忽略。
5. 清单里某个素材引用的数据块在目录中不存在时，应当把它当作“没有内嵌”，退回到它的 `src`（外部文件路径）。

**损坏恢复**：如果末尾的文件尾无效（例如保存时断电），读取方应当从文件末尾向前搜索魔数 `UWVEND01`（UltraWall 最多向前搜索 512 MB），找到第一个各项检查都通过的文件尾，就打开那个版本。这样一次中断的保存最多丢失这次修改。

### 2.7 写入规则

- **完整写入**：先写到 `原文件名.saving`，刷新到磁盘后再原子替换原文件。
- **增量保存**（UltraWall 的默认做法）：同一个文件再次保存时，已有的数据块原地保留，只把新加的素材、新的清单、目录和文件尾 **追加到文件末尾**。旧的清单和目录变成垃圾，不影响读取，也正好给 §2.6 的损坏恢复用。
- 垃圾超过 64 MB 且超过文件大小的 30% 时，下一次保存改为完整写入（压缩整理）。
- 其他程序生成 `.uwv` 时只需要做完整写入：文件头 → 各数据块 → 清单 → 目录 → 文件尾。

### 2.8 用 Python 读出清单（示例）

```python
import json, struct, zlib

def read_manifest(path):
    with open(path, "rb") as f:
        assert f.read(4) == b"UWV1", "不是 .uwv 文件"
        f.seek(-64, 2)
        foot = f.read(64)
        magic, m_off, m_size, t_off, t_size, m_crc, ver = struct.unpack("<8sqqqqII", foot[:48])
        assert magic == b"UWVEND01", "文件尾无效（可能需要向前搜索恢复）"
        f.seek(m_off); manifest = f.read(m_size)
        assert zlib.crc32(manifest) == m_crc, "清单校验失败"
        f.seek(t_off); toc = json.loads(f.read(t_size))
        return json.loads(manifest), toc
```

## 3. 项目清单

清单根对象的字段（未知字段必须忽略，缺少的字段取默认值）：

| 字段 | 类型 | 说明 |
|---|---|---|
| `format` | 字符串 | 固定 `"uwv"` |
| `version` | 整数 | 清单版本，当前 `3` |
| `app` | 字符串 | 写入的软件和版本，例如 `"UltraWall Studio 0.3.0"`（仅供参考） |
| `title` | 字符串 | 项目标题 |
| `canvas` | 对象 | 画布与分区，见 §4.1 |
| `clips` | 数组 | 播放列表（中墙主视频的片段顺序），见 §6.1 |
| `tracks` | 数组 | 多轨时间轴的附加轨道，见 §6.2 |
| `track_clips` | 数组 | 附加轨道上的片段，见 §6.2 |
| `loop` | 布尔 | 播放列表播完后是否从头循环，默认 `true` |
| `wall_link` | 字符串 | 左右联动：`none` 各自独立 / `copy` 右侧（右墙、中墙右侧区域）复制左侧 / `mirror` 右侧镜像左侧。联动时右侧自己的图层不显示 |
| `master_volume` | 数字 | 总音量 0~2，默认 1 |
| `bgm` | 对象 | 背景音乐 `{ "asset": 素材ID, "volume": 0~2 }`，`asset` 为空表示没有 |
| `fill` | 对象 | 中墙主视频黑边的默认填充方式（模糊延伸、镜像、纯色……） |
| `assets` | 数组 | 素材表，见 §5 |
| `walls` | 对象 | 五个区域的背景和图层，见 §4.2 |
| `interactive` | 对象 | 互动部分（可选），见 §7 |
| `scenes` | 数组 | 可选，场景（每段视频一套墙面设计）：`{ id, name, walls }`；正在编辑的那个场景标 `"current": true`，它的内容就是根上的 `walls`。片段的 `scene` 字段指定播放时用哪个场景 |
| `plugins` | 数组 | 可选，插件（整张画面的后处理）：`{ id, kind, name, enabled, values, colors, code? }`，按数组顺序执行。`kind` 是内置插件名（`border_blend`、`color_grade`）或 `custom`；有 `code` 时用它代替内置代码，`params` 定义自定义插件的参数 |
| `id_counter` | 整数 | 生成新 ID 用的计数器（读取方可以忽略） |

- **ID**：素材、片段、图层、轨道的 ID 都是字符串，最长 23 字节，在整个项目内唯一。UltraWall 生成的形如 `a12`、`l35`，其他程序可以用任何不重复的字符串。
- **颜色**：字符串 `"#RRGGBB"` 或 `"#RRGGBBAA"`。
- **时间**：秒，浮点数。
- **坐标**：画布像素。

图层、片段、轨道、填充、墙面背景这些对象的 **完整字段表**（含取值范围和中文说明）由软件自动生成，执行 `UltraWallCli.exe --api-doc` 可以导出（也就是 AI 助手看到的同一份说明）。本文只列结构和关键字段。

## 4. 画布与区域

### 4.1 画布 `canvas`

```json
"canvas": { "width": 7680, "height": 1080, "split": [1920, 5760], "safe_margin": 60, "bar_width": 0 }
```

| 字段 | 说明 |
|---|---|
| `width` / `height` | 画布像素，默认 7680×1080，范围 64~32768 × 64~16384 |
| `split` | 两条分界线的 x 坐标：`[左墙右边缘, 右墙左边缘]`，中墙在两者之间 |
| `safe_margin` | 文字安全边距（像素） |
| `bar_width` | 中墙两侧区域的宽度（像素），0 = 没有两侧区域 |
| `video_frame` | 可选，`[x, y, w, h]`，主视频画面框，占中墙宽高的比例；缺省时自动计算 |
| `bars_follow` | 可选，`"clip"` = 两侧区域宽度跟随当前视频的实际画面 |
| `bars_transition` / `bars_duration` / `bars_ease` | `bars_follow = "clip"` 时宽度怎样变化：`transition`（随片段转场，默认）/ `timed`（用 `bars_duration` 秒）/ `cut`；曲线 `smooth` / `linear` / `out` / `back`。片段的 `bars_keep: true` 表示这一段不让两侧区域变化 |
| `corners` | 可选，`[左, 右]` 真实转角的画布 x 位置；缺省或 0 = 在分界线上。与 `split` 互相独立。`corner_lock`、`corner_hide` 为可选的布尔值 |
| `split_lock` / `frame_lock` | 可选，`true` = 分界线 / 视频画面框已锁定（编辑器里不能拖动，AI 不改动） |
| `warp` | 可选，转角畸变矫正：`enabled`、`eye_distance`（观看距离，以两个转角的间距为单位）、`eye_height`（视线高度 0~1）、`left` / `right`：`strength`（-2~2）、`range_center`、`range_wall`（像素） |
| `join`（`walls.bar_left` / `walls.bar_right`） | 可选，`true` = 这个两侧区域与相邻的左 / 右墙联动，共用那面墙的背景并连成一整块 |
| `fx_code`（背景 `bg` 与动效图层） | 可选，自定义动效的 HLSL 源码；有内容时代替 `effect` |

### 4.2 区域 `walls`

`walls` 对象有五个键：`left` 左墙、`center` 中墙、`right` 右墙、`bar_left` 中墙左侧区域、`bar_right` 中墙右侧区域。每个区域：

| 字段 | 说明 |
|---|---|
| `bg` | 背景：`type` 为 `color` / `gradient` / `image` / `video` / `effect` / `video_blur`，加上对应参数（颜色、素材、动效类型等） |
| `layers` | 图层数组，**数组顺序 = 从下到上的叠放顺序** |
| `mode` | 可选，`follow`（默认，跟随主视频）/ `custom` 自定义 / `locked` 锁定 |
| `template` | 可选，最近套用的模板名 |
| `content` | 可选，模板内容角色的填写值 `[{ "role", "text", "asset" }]`，换模板时用来带走用户填写的标题、Logo 等 |

### 4.3 图层

每个图层是一个对象，公共字段：

| 字段 | 说明 |
|---|---|
| `id`、`name` | ID 与名称 |
| `type` | `image` / `text` / `video` / `effect` / `shape` / `script`（互动组件，见 §7.2） |
| `visible`、`locked` | 显示、锁定 |
| `x`、`y` | **中心点** 坐标，相对所在区域的左上角 |
| `w`、`h` | 宽高 |
| `scale`、`rotation`、`opacity`、`blend` | 缩放、旋转（度，顺时针）、不透明度、混合模式 `normal` / `add` / `screen` / `multiply` |
| `start`、`end` | 显示时间段（秒）；`start >= end` 表示全程显示 |
| `anchor_clip` | 可选，锚定的播放列表片段 ID；设置后 `start` / `end` 相对该片段开始 |
| `anim_in`、`anim_out`、`in_dur`、`out_dur` | 入场 / 出场动画与时长 |
| `loop`、`loop_speed`、`loop_amount` | 循环动画 |
| `keys` | 可选，关键帧：`{ "x": [[t, v, "ease_out"], …], "opacity": […] }`，属性可以是 `x` `y` `scale` `rotation` `opacity`，缓动可以是 `linear` `ease_in` `ease_out` `ease_in_out` `hold` |
| `asset` | 图片 / 视频图层的素材 ID；`script` 图层的脚本素材 ID |
| `text` | 文字图层的文字属性（内容、字体、字号、颜色、描边、阴影……） |
| `effect`、`fx`、`fx_colors` | 动效图层的类型、参数、配色 |
| `params` | `script` 图层的参数值（对象） |
| `role`、`from_template` | 模板内容角色、是否由模板创建 |

## 5. 素材 `assets`

```json
{ "id": "a3", "type": "video", "name": "主视频.mp4", "src": "D:/素材/主视频.mp4", "blob": "b3f9a01c2",
  "size": 734003200, "crc": 2864434397,
  "info": { "duration": 120.0, "width": 5760, "height": 1080, "fps": 30, "has_video": true, "has_audio": true,
            "is_image": false, "rotation": 0, "vcodec": "hevc", "acodec": "aac", "pix_fmt": "yuv420p", "bit_depth": 8, "hdr": false } }
```

| 字段 | 说明 |
|---|---|
| `type` | `video` / `image` / `audio` / `font` / `script` |
| `src` | 可选，外部源文件路径（编辑时的来源；没有内嵌时从这里读） |
| `blob` | 可选，内嵌数据块 ID |
| `size`、`crc` | 内嵌数据的字节数和 CRC-32 |
| `info` | 媒体信息（时长、分辨率、编码……），读取方可以用来显示，也可以自己重新探测 |
| `code` | **仅 `script` 素材**：Lua 源码（UTF-8 文本），最长 256 KB。`script` 素材没有 `blob`、`size`、`crc`、`info` |

一个素材应当至少有 `blob` 或 `src` 之一（`script` 素材除外）。两者都有时，播放器优先用 `blob`。

## 6. 时间轴

### 6.1 播放列表 `clips`

中墙主视频按数组顺序依次播放，播完按 `loop` 决定是否循环。每个片段：

| 字段 | 说明 |
|---|---|
| `id`、`asset` | 片段 ID、引用的视频素材 |
| `in`、`out` | 入点、出点（秒），`out` = 0 表示到素材结尾 |
| `fit`、`scale`、`offset_x`、`offset_y` | 在视频画面框里的适配方式：`contain` / `cover` / `stretch` / `original` / `custom` |
| `fill_override`、`fill` | 是否使用片段自己的黑边填充 |
| `volume`、`muted` | 音量、静音 |
| `transition`、`transition_dur` | 切换到下一个片段的转场：`cut` / `crossfade` / `fade_black` |
| `own_frame`、`frame` | 使用自己的画面框 `[x, y, w, h]`（占中墙宽高的比例） |

“片段号”（互动脚本里 `uw.video.jump(2)` 的 2）就是播放列表里的序号，**从 1 开始**。

### 6.2 附加轨道 `tracks` / `track_clips`

播放列表是主轨（V1 / A1）。`tracks` 定义额外的视频轨或音轨（`kind`：`video` / `audio`），`track_clips` 是放在这些轨道上的片段，按时间轴上的绝对时间 `start` 定位，带 `in` / `out`、画面位置 `frame`、`opacity`、`blend`、淡入淡出等。引用了不存在轨道的片段必须忽略。

## 7. 互动部分

互动内容由两种脚本组成：**互动组件**（一个 `script` 图层）和 **总控脚本**（项目级）。两者的源码都是 `script` 素材。

### 7.1 脚本素材

```json
{ "id": "a7", "type": "script", "name": "点击涟漪", "code": "uw.meta{ name = \"点击涟漪\", kind = \"component\" }\n…" }
```

`name` 也是脚本的文件名（导出、同步到文件夹时为 `name.lua`），同一项目内应当唯一。

### 7.2 互动组件 = `script` 图层

```json
{ "id": "l12", "type": "script", "name": "点击涟漪", "asset": "a7",
  "x": 960, "y": 540, "w": 1920, "h": 1080,
  "params": { "color": "#38BDF8", "radius": 420 } }
```

- 图层框就是组件的绘制范围和触摸范围；组件坐标以框的左上角为原点。
- `params` 只保存 **与默认值不同** 的参数也可以；脚本里没有声明的参数会被忽略，缺少的参数取脚本声明的默认值。
- 同一个脚本素材可以被多个图层引用，每个图层的 `params` 各自独立，运行时也是各自独立的实例。

### 7.3 总控脚本 `interactive`

```json
"interactive": {
  "api": 1,
  "scripts": [ { "asset": "a9", "enabled": true, "params": { "idle": 1, "show": 2, "timeout": 90 } } ]
}
```

| 字段 | 说明 |
|---|---|
| `api` | 互动接口版本，当前 `1` |
| `scripts` | 总控脚本列表：`asset` 脚本素材 ID、`enabled` 是否启用（默认 `true`）、`params` 参数值 |

没有总控脚本时 UltraWall 不写 `interactive` 段；项目里只有互动组件也是合法的。

### 7.4 脚本文件的约定

脚本是 Lua 5.4 源码，顶层应当先声明元信息和参数：

```lua
uw.meta{ name = "点击涟漪", description = "点哪里，哪里泛起发光的圆环。", kind = "component", size = { 1920, 1080 } }
uw.param{ name = "color", type = "color", default = "#38BDF8", label = "颜色" }
uw.param{ name = "radius", type = "number", default = 420, min = 50, max = 1500, label = "最大半径" }
```

- `kind`：`component`（互动组件）或 `director`（总控脚本）。`size` 可选，是放到墙上时的建议框大小。
- 参数类型：`number` `bool` `color` `text` `choice` `image` `sound` `layer`。编辑器按这些声明自动生成属性面板。
- 回调：`init` `update(dt)` `draw(g)` `on_pointer(e)` `on_tap(e)` `on_key(e)` `on_event(name, data)` `on_video(e)` `on_param(name, value)`，都是可选的。
- 完整接口见 [互动脚本接口参考](script-api.md)，写法规则见 [AI 编程指南](ai-script-guide.md)。

### 7.5 运行时语义

- **独立时钟**：`uw.time` 从项目开始运行起连续增长，视频循环、跳转时 **不回零**，所以两侧的互动画面在视频接缝处也不会跳。
- **运行副本**：脚本修改图层、跳转视频，都只作用于播放时的项目副本；**保存的文件永远不会被脚本改动**。
- **绘制顺序**：组件和普通图层一起按图层顺序叠放；总控脚本的 `draw` 画在整张画布最上层。
- **触摸分发**：按下时命中最上层的、可见的互动组件，同一根手指后续的移动和抬起都交给它；没有命中组件的触摸交给总控脚本的 `on_pointer` / `on_tap`。此外每次按下都会广播给所有 `uw.on("touch", fn)` 的监听者。最多同时跟踪 16 根手指。
- **手机遥控**：脚本用 `uw.remote.button{ id, label, group }` 声明按钮（每个项目最多 16 个），观众或工作人员在手机遥控页点击后，脚本收到 `on_event(id)`。

## 8. 版本与兼容规则

1. **读取方必须忽略不认识的字段**，遇到不认识的枚举值时取默认值，不得因此拒绝打开文件。（UltraWall 读到不认识的图层类型时按 `image` 处理。）
2. **新版本只加字段，不改已有字段的含义**。需要改含义时提升清单版本号，并在读取旧版本时迁移（例如清单版本 1 → 2 时，把旧图层都标记为 `from_template`）。
3. 清单版本 **高于** 读取方认识的版本时，读取方应当照常尝试读取，可以提示“文件由更新的版本创建，部分内容可能无法显示”。
4. 不认识 `script` 的读取方（UltraWall 0.2 及更早）打开 3 版项目时，互动内容不会运行，`script` 图层显示为空；视频和其他图层不受影响。再用旧版保存会丢失互动部分，所以含互动内容的项目应当只用 0.3 及以后的版本编辑。
5. 脚本应当检查 `uw.api`。接口版本 2 出现时，版本 1 的脚本将继续按版本 1 的语义运行。
6. 容器版本 `1` 的布局（§2）保持不变；如果将来需要改，魔数会换成 `UWV2`。

## 9. 安全模型

`.uwv` 的设计目标是：**别人给的文件可以放心双击打开**。

| 方面 | 规则 |
|---|---|
| 可用的 Lua 库 | 只有基础函数、`string`、`table`、`math`、`utf8`、`coroutine`。去掉了 `io`、`os`、`package`、`debug`、`load`、`loadfile`、`dofile`、`collectgarbage`、`string.dump`，也不能加载字节码 |
| 文件与网络 | 脚本 **不能读写文件、不能联网、不能运行程序、不能访问剪贴板**。`require` 只能加载同一项目里的其他脚本 |
| 内存 | 每个项目的脚本共享 64 MB 上限，超出即报错 |
| 时间 | 每次回调（`update`、`draw`、`on_tap`……）最多 60 毫秒；脚本加载加 `init` 最多 1.5 秒；超时立即中断。绘制文字、图片的耗时不计入 |
| 出错 | 一个脚本连续出错 3 次就被停用，只影响它自己；视频和其他脚本照常运行 |
| 隔离 | 每个组件实例有自己的环境（全局变量互不干扰）；脚本之间只能通过 `uw.emit` / `uw.on` 事件和 `uw.state` 共享表通信 |
| 持久数据 | 唯一能跨次运行保存的是 `uw.store`：存在这台电脑的设置目录（`interactive_store.json`），按项目标题分开，每个值最多 64 KB |
| 修改项目 | 脚本对图层、视频的修改只作用于运行副本，不会写回 `.uwv` |
| 素材 | 数据块原样存放、不执行；视频由 FFmpeg、图片由 stb_image 解码 |

将来如果开放联网等能力（例如实时数据大屏），会在 `uw.meta` 里增加权限声明（例如 `permissions = { "net" }`），并在打开文件时请用户确认。版本 1 不支持任何权限声明，出现时会被忽略。

## 10. 最小示例

一个只有一段视频和一个点击涟漪组件的项目清单：

```json
{
  "format": "uwv", "version": 3, "app": "UltraWall Studio 0.3.0", "title": "示例",
  "canvas": { "width": 7680, "height": 1080, "split": [1920, 5760], "safe_margin": 60, "bar_width": 0 },
  "loop": true, "wall_link": "none", "master_volume": 1,
  "assets": [
    { "id": "a1", "type": "video", "name": "主视频.mp4", "blob": "b00000001", "size": 52428800, "crc": 123456789 },
    { "id": "a2", "type": "script", "name": "点击涟漪",
      "code": "uw.meta{ name = \"点击涟漪\", kind = \"component\" }\nfunction on_tap(e) print(e.x, e.y) end\n" }
  ],
  "clips": [ { "id": "c1", "asset": "a1", "in": 0, "out": 0, "fit": "contain" } ],
  "walls": {
    "left":   { "bg": { "type": "color", "c1": "#0B1020FF" },
                "layers": [ { "id": "l1", "type": "script", "name": "点击涟漪", "asset": "a2",
                              "x": 960, "y": 540, "w": 1920, "h": 1080, "params": {} } ] },
    "center": { "bg": { "type": "color", "c1": "#000000FF" }, "layers": [] },
    "right":  { "bg": { "type": "video_blur" }, "layers": [] }
  }
}
```

## 11. 相关工具

```
UltraWallCli.exe --pack 项目.json --out 项目.uwv          把 JSON 清单（素材用 src 指向本地文件）打包成 .uwv
UltraWallCli.exe --script-check 项目.uwv                  检查项目里所有脚本的语法和参数声明
UltraWallCli.exe --script-run 项目.uwv --frames 600 …     无界面试运行互动内容并截图
UltraWallCli.exe --api-doc                               导出图层、片段等全部字段的说明
UltraWallCli.exe --script-api-doc                        导出互动脚本接口参考
```

另见：[互动内容](09-interactive.md)、[互动脚本接口参考](script-api.md)、[AI 编程指南](ai-script-guide.md)、[开发者参考](08-developer.md)。
