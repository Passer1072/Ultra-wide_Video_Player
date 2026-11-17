# Command API 参考

> 由程序注册表自动生成。AI 助手、局域网遥控与脚本 (`--exec`) 共用这些命令。


## 查询

### `get_project_overview` · 只读

获取项目概览：画布尺寸、三面墙的位置与宽度、素材/片段/图层数量、当前选中项、播放状态。开始任何操作前先调用它了解现状。

### `list_assets` · 只读

列出项目中的所有素材 (视频/图片/音频/字体) 及其 ID、尺寸、时长。

### `list_clips` · 只读

列出中墙播放列表的所有片段：顺序、ID、对应素材、开始时间、时长、适配方式、转场。

### `get_clip` · 只读

获取单个片段的全部属性。

```json
{"type":"object","properties":{"id":{"type":"string","description":"片段 ID"},"index":{"type":"integer","description":"或片段序号(从0开始)"}}}
```

### `list_layers` · 只读

列出图层 (可按墙过滤)：ID、名称、类型、所在墙、中心位置、尺寸、在墙内的包围盒、文字内容、动画。数组顺序为从底到顶。

```json
{"type":"object","properties":{"wall":{"type":"string","enum":["left","center","right","bar_left","bar_right"]}}}
```

### `get_layer` · 只读

获取单个图层的全部属性 (完整 JSON)。用 id，或用 wall + role 指定模板中的位置 (例如 wall=left, role=title)。

```json
{"type":"object","properties":{"id":{"type":"string"},"wall":{"type":"string"},"role":{"type":"string"}}}
```

### `get_wall` · 只读

获取某面墙的背景设置与矩形区域。

```json
{"type":"object","properties":{"wall":{"type":"string","enum":["left","center","right","bar_left","bar_right"]}},"required":["wall"]}
```

### `get_center_fill` · 只读

获取中墙默认的黑边填充参数 (模糊延伸等)。

### `get_property_schema` · 只读

获取某类对象全部可修改属性的说明与取值范围 (layer / text / clip / fill / wall_background / track_clip / track)，用于 update_layer 等命令的 patch。

```json
{"type":"object","properties":{"kind":{"type":"string","enum":["layer","text","clip","fill","wall_background","track_clip","track"]}},"required":["kind"]}
```

### `get_catalog` · 只读

获取可用的动效、入场动画、循环动画、模板与内置字体列表。

### `list_fonts` · 只读

列出本机已安装的字体族名称 (可按关键词过滤)。

```json
{"type":"object","properties":{"query":{"type":"string"}}}
```

### `describe_canvas` · 只读

用文字描述当前三面墙上的内容 (背景、每个图层的位置/尺寸/文字/颜色)，用于检查设计效果。

### `check_layout_issues` · 只读

检查排版问题：图层超出墙面、靠近墙角安全区、图层重叠、文字与背景对比度过低 (基于实际渲染画面采样)。完成设计后务必调用。

### `extract_palette` · 只读

从素材 (图片/视频) 或某面墙的当前画面提取 5 个主色 (#RRGGBB)，用于统一配色。

```json
{"type":"object","properties":{"source":{"type":"string","description":"素材 ID，或 left / center / right"}},"required":["source"]}
```


## 素材与文件

### `import_files`

把指定路径的文件导入为素材（不弹窗）：用户贴进对话的附件就用它。视频 add_to_playlist=true 时同时加到播放列表末尾（默认不加）。

```json
{"type":"object","properties":{"paths":{"type":"array","items":{"type":"string"}},"add_to_playlist":{"type":"boolean"}},"required":["paths"]}
```


## 画布与墙面

### `set_wall_split`

设置三面墙的分割：可给出左墙宽度与右墙宽度 (像素)，或分割线位置，或预设 1:2:1 / thirds / 1:3:1。画布总宽 = 左 + 中 + 右。corners = [左, 右] 是墙面真正拐弯的画布 x 位置（真实转角，和分界线是两条独立的线，移动分界线不会带动转角；0 = 放在当前分界线上）。locks = {split, corners, video_frame} 锁定 / 解锁分界线、转角辅助线、视频画面框（用户防止误拖用）；被锁定的线默认拒绝修改，确实要改先问用户，同意后加 unlock:true。corner_correction 设置转角畸变矫正：{enabled, eye_distance (观看距离，以中墙宽度为单位), eye_height (视线高度 0~1), left / right: {strength (-2~2), range_center, range_wall (像素)}}；矫正只影响全屏播放 / 展厅输出，需要用户在现场对着测试图调，不要自行开启。

```json
{"type":"object","properties":{"left_width":{"type":"integer"},"right_width":{"type":"integer"},"split_left_center":{"type":"integer"},"split_center_right":{"type":"integer"},"preset":{"type":"string","enum":["1:2:1","thirds","1:3:1"]},"corners":{"type":"array","items":{"type":"integer"},"minItems":2,"maxItems":2},"corner_correction":{"type":"object"},"locks":{"type":"object","properties":{"split":{"type":"boolean"},"corners":{"type":"boolean"},"video_frame":{"type":"boolean"}}},"unlock":{"type":"boolean"}}}
```

### `set_project_settings`

修改项目设置：标题、循环播放、总音量、墙角安全边距(px)、左右墙联动 (none 独立 / copy 右墙复制左墙 / mirror 右墙镜像左墙)、画布尺寸 canvas_width/canvas_height (按比例保持墙面分割)、背景音乐 bgm (音频素材 ID，空字符串关闭) 与 bgm_volume。

```json
{"type":"object","properties":{"title":{"type":"string"},"loop":{"type":"boolean"},"master_volume":{"type":"number"},"safe_margin":{"type":"integer"},"wall_link":{"type":"string","enum":["none","copy","mirror"]},"canvas_width":{"type":"integer"},"canvas_height":{"type":"integer"},"bgm":{"type":"string"},"bgm_volume":{"type":"number"}}}
```

### `set_center_fill`

修改中墙默认的黑边填充 (16:9 视频两侧空白的填充效果)。fill 为要修改的字段，例如 {"mode":"blur","blur":0.8,"brightness":0.7}。字段说明见 get_property_schema(kind=fill)。

```json
{"type":"object","properties":{"fill":{"type":"object"}},"required":["fill"]}
```

### `set_wall_background`

修改某面墙的背景。background 为要修改的字段，例如 {"type":"effect","effect":"aurora","fx_colors":["#2B6CFF","#00D1C1","#8A5CFF","#05070D"]} 或 {"type":"gradient","c1":"#0B1020","c2":"#15203A","angle":90}，或 {"ambient":0.7} 开启主视频氛围光。字段见 get_property_schema(kind=wall_background)。

```json
{"type":"object","properties":{"wall":{"type":"string","enum":["left","center","right","bar_left","bar_right"]},"background":{"type":"object"}},"required":["wall","background"]}
```


## 播放列表

### `add_clip`

把视频素材加入中墙播放列表 (index 省略则追加到末尾)。

```json
{"type":"object","properties":{"asset":{"type":"string"},"index":{"type":"integer"}},"required":["asset"]}
```

### `remove_clip`

从播放列表移除片段 (素材保留)。

```json
{"type":"object","properties":{"id":{"type":"string"},"index":{"type":"integer"}}}
```

### `move_clip`

调整片段在播放列表中的顺序。

```json
{"type":"object","properties":{"id":{"type":"string"},"to_index":{"type":"integer"}},"required":["id","to_index"]}
```

### `update_clip`

修改片段属性。patch 示例：{"fit":"cover"}、{"transition":"crossfade","transition_dur":1.5}、{"volume":0.5}、{"in":2,"out":30}、{"fill":{"mode":"mirror"}} (设置 fill 会自动启用片段独立填充)。字段见 get_property_schema(kind=clip)。

```json
{"type":"object","properties":{"id":{"type":"string"},"index":{"type":"integer"},"patch":{"type":"object"}},"required":["patch"]}
```


## 图层

### `add_text_layer`

在某面墙添加文字图层。x/y 为文字中心相对该墙左上角的像素坐标 (墙高 1080)。可选 size 字号(px)、weight 字重、color、font、properties (其他任意图层属性，如 {"text.gradient":true,"text.color2":"#8FD8FF","anim_in":"slide_up"})。返回新图层 ID。

```json
{"type":"object","properties":{"wall":{"type":"string","enum":["left","center","right","bar_left","bar_right"]},"text":{"type":"string"},"x":{"type":"number"},"y":{"type":"number"},"size":{"type":"number"},"weight":{"type":"integer"},"color":{"type":"string"},"font":{"type":"string"},"name":{"type":"string"},"properties":{"type":"object"}},"required":["wall","text"]}
```

### `add_image_layer`

在某面墙添加图片 / Logo 图层 (asset 为图片素材 ID)。width/height 只给一个时按比例缩放。

```json
{"type":"object","properties":{"wall":{"type":"string","enum":["left","center","right","bar_left","bar_right"]},"asset":{"type":"string"},"x":{"type":"number"},"y":{"type":"number"},"width":{"type":"number"},"height":{"type":"number"},"name":{"type":"string"},"properties":{"type":"object"}},"required":["wall","asset"]}
```

### `add_video_layer`

在某面墙添加循环播放的视频图层 (静音、与时间轴同步)，可设置位置与尺寸。若要铺满整面墙作为背景，更推荐 set_wall_background {"type":"video","asset":ID}。

```json
{"type":"object","properties":{"wall":{"type":"string","enum":["left","center","right","bar_left","bar_right"]},"asset":{"type":"string"},"x":{"type":"number"},"y":{"type":"number"},"width":{"type":"number"},"height":{"type":"number"},"properties":{"type":"object"}},"required":["wall","asset"]}
```

### `add_shape_layer`

添加圆角矩形形状 (常用作文字的半透明衬底卡片)。color 支持 #RRGGBBAA 透明度。

```json
{"type":"object","properties":{"wall":{"type":"string","enum":["left","center","right","bar_left","bar_right"]},"x":{"type":"number"},"y":{"type":"number"},"width":{"type":"number"},"height":{"type":"number"},"color":{"type":"string"},"radius":{"type":"number"},"properties":{"type":"object"}},"required":["wall"]}
```

### `add_effect_layer`

添加程序化动效图层 (默认铺满整面墙，叠加在背景上)。

```json
{"type":"object","properties":{"wall":{"type":"string","enum":["left","center","right","bar_left","bar_right"]},"effect":{"type":"string","enum":["flow_gradient","particles","light_sweep","aurora","dot_grid","starfield","plexus","waves","smoke","rays","grid","ripple","hexgrid","confetti","datastream"]},"properties":{"type":"object"}},"required":["wall","effect"]}
```

### `update_layer`

修改图层属性。patch 只需包含要改的字段，支持点号路径，例如 {"x":960,"y":400,"opacity":0.9}、{"text.text":"新标题","text.size":140,"text.color":"#FFD27A"}、{"scale":1.2,"rotation":-5}。全部字段见 get_property_schema(kind=layer)。图层用 id 指定，或用 wall + role 指定模板中的位置 (title 标题 / subtitle 副标题 / english / logo / statN …)。

```json
{"type":"object","properties":{"id":{"type":"string"},"wall":{"type":"string"},"role":{"type":"string"},"patch":{"type":"object"}},"required":["patch"]}
```

### `delete_layer`

删除图层 (可撤销)。

```json
{"type":"object","properties":{"id":{"type":"string"}},"required":["id"]}
```

### `duplicate_layer`

复制图层 (副本偏移 40px)。

```json
{"type":"object","properties":{"id":{"type":"string"}},"required":["id"]}
```

### `move_layer`

把图层移到另一个区域（左墙 / 右墙 / 中墙两侧区域 / 中墙叠加 center）。默认保持它在画布上的位置（原位置不在新区域里、或 keep_position=false 时放到新区域中央），放在新区域的最上层。

```json
{"type":"object","properties":{"id":{"type":"string"},"wall":{"type":"string","enum":["left","center","right","bar_left","bar_right"]},"keep_position":{"type":"boolean"}},"required":["id","wall"]}
```

### `reorder_layer`

调整图层叠放顺序：to=top 置顶 / bottom 置底，或 delta=+1 上移一层 / -1 下移一层。

```json
{"type":"object","properties":{"id":{"type":"string"},"to":{"type":"string","enum":["top","bottom"]},"delta":{"type":"integer"}},"required":["id"]}
```

### `align_layers`

对齐图层到所在墙面 (或安全区)：left / center / right 水平，top / middle / bottom 垂直。

```json
{"type":"object","properties":{"ids":{"type":"array","items":{"type":"string"}},"align":{"type":"string","enum":["left","center","right","top","middle","bottom"]},"reference":{"type":"string","enum":["wall","safe_area"]}},"required":["ids","align"]}
```

### `distribute_layers`

把同一面墙上的多个图层沿垂直 (vertical, 默认) 或水平方向依次排列并整体居中，gap 为间距像素。

```json
{"type":"object","properties":{"ids":{"type":"array","items":{"type":"string"}},"axis":{"type":"string","enum":["vertical","horizontal"]},"gap":{"type":"number"}},"required":["ids"]}
```

### `set_layer_animation`

设置图层动画：enter 入场 / exit 出场 (fade, slide_up, slide_down, slide_left, slide_right, zoom, typewriter, blur, none)，loop 循环 (float, breathe, pulse, sway, rotate, marquee, shine, none)，以及时长、速度、幅度。

```json
{"type":"object","properties":{"id":{"type":"string"},"enter":{"type":"string"},"enter_duration":{"type":"number"},"exit":{"type":"string"},"exit_duration":{"type":"number"},"loop":{"type":"string"},"loop_speed":{"type":"number"},"loop_amount":{"type":"number"}},"required":["id"]}
```

### `set_layer_time`

设置图层出现的时间段 (秒)。whole_timeline=true 表示全程显示；anchor_clip 设置后 start/end 相对该片段开始计算，随播放列表顺序自动移动。

```json
{"type":"object","properties":{"id":{"type":"string"},"whole_timeline":{"type":"boolean"},"start":{"type":"number"},"end":{"type":"number"},"anchor_clip":{"type":"string"}},"required":["id"]}
```

### `set_keyframe`

添加/更新关键帧 (专业动画)：property 为 x / y / scale / rotation / opacity，time 为相对图层开始的秒数，ease 为 linear / ease_in / ease_out / ease_in_out / hold。clear=true 清除该属性所有关键帧。

```json
{"type":"object","properties":{"id":{"type":"string"},"property":{"type":"string","enum":["x","y","scale","rotation","opacity"]},"time":{"type":"number"},"value":{"type":"number"},"ease":{"type":"string"},"clear":{"type":"boolean"}},"required":["id","property"]}
```


## 素材与文件

### `request_user_file`

弹出文件选择对话框，让用户自己选择要导入的素材 (AI 不能直接读取磁盘)。kind: video / image / audio / font / any；purpose 会显示在对话框标题，告诉用户为什么需要这个文件。返回导入的素材 ID。

```json
{"type":"object","properties":{"kind":{"type":"string","enum":["video","image","audio","font","any"]},"purpose":{"type":"string"},"multiple":{"type":"boolean"},"add_to_playlist":{"type":"boolean"}},"required":["kind"]}
```

### `rename_asset`

重命名素材。

```json
{"type":"object","properties":{"id":{"type":"string"},"name":{"type":"string"}},"required":["id","name"]}
```

### `delete_asset` · ⚠ 需确认

删除素材，同时移除引用它的播放列表片段。

```json
{"type":"object","properties":{"id":{"type":"string"}},"required":["id"]}
```

### `save_project` · ⚠ 需确认

保存项目为 .uwv 单文件 (所有素材打包进去)。save_as=true 或从未保存过时会弹出另存为对话框。

```json
{"type":"object","properties":{"save_as":{"type":"boolean"}}}
```

### `new_project` · ⚠ 需确认

新建空白项目 (未保存的修改会提示用户)。

### `open_project` · ⚠ 需确认

弹出对话框让用户选择并打开一个 .uwv 项目。


## 播放

### `play`

在编辑器预览中开始播放。

### `pause`

暂停预览播放。

### `seek`

跳转到时间轴上的某个时间 (秒)。

```json
{"type":"object","properties":{"time":{"type":"number"}},"required":["time"]}
```

### `step_clip`

跳到下一个 (delta=1) 或上一个 (delta=-1) 片段。

```json
{"type":"object","properties":{"delta":{"type":"integer"}}}
```

### `get_playback_state` · 只读

获取播放状态：是否播放、当前时间、总时长、当前片段、音量。

### `set_preview_volume`

设置预览音量 (0~2) 或静音。

```json
{"type":"object","properties":{"volume":{"type":"number"},"muted":{"type":"boolean"}}}
```

### `play_fullscreen` · ⚠ 需确认

在超宽显示器上全屏播放当前项目 (会占用整个屏幕，按 Esc 退出)。


## 界面

### `select`

在编辑器中选中对象，方便用户查看：kind=wall(需 wall) / layer / clip / track_clip (V2.. A2.. 上的片段) / asset (需 id) / none。

```json
{"type":"object","properties":{"kind":{"type":"string","enum":["none","wall","layer","clip","track_clip","asset"]},"id":{"type":"string"},"wall":{"type":"string","enum":["left","center","right","bar_left","bar_right"]}},"required":["kind"]}
```

### `set_ui`

调整编辑器界面：mode basic/pro，theme dark/light，focus_wall 聚焦视图显示的墙，left_tab assets/playlist/layers，show_guides。

```json
{"type":"object","properties":{"mode":{"type":"string","enum":["basic","pro"]},"theme":{"type":"string","enum":["dark","light"]},"focus_wall":{"type":"string","enum":["left","center","right"]},"left_tab":{"type":"string","enum":["assets","playlist","layers"]},"show_guides":{"type":"boolean"}}}
```

### `undo`

撤销上一步修改。

### `redo`

重做。


## 批量

### `apply_operations`

一次执行多个命令 (减少往返)，operations 为 [{"name":命令名,"arguments":{参数}}]，按顺序执行，单个失败不影响后续。不能包含危险命令或弹窗命令。

```json
{"type":"object","properties":{"operations":{"type":"array","items":{"type":"object","properties":{"name":{"type":"string"},"arguments":{"type":"object"}},"required":["name"]}}},"required":["operations"]}
```


## 规划

### `update_plan` · 只读

发布或更新本轮任务的执行计划，用户会在对话中看到一个带进度的清单。复杂任务开始前先调用一次 (第一步 in_progress，其余 pending)，之后每完成一步再调用，传入完整的步骤列表和最新状态。

```json
{"type":"object","properties":{"steps":{"type":"array","items":{"type":"object","properties":{"title":{"type":"string","description":"一句话描述这一步"},"status":{"type":"string","enum":["pending","in_progress","done","skipped"]}},"required":["title","status"]}}},"required":["steps"]}
```


## 帮助

### `search_help_docs` · 只读

在软件使用手册中搜索 (关键词可用空格分隔)，返回最相关的章节原文。回答“怎么用 / 在哪里设置”类问题前先查阅。

```json
{"type":"object","properties":{"query":{"type":"string"}},"required":["query"]}
```


## 展厅与系统

### `get_app_settings` · 只读

获取软件设置：播放输出 (显示器/输出区域/声卡/硬件解码)、展厅模式 (播放项目/项目库/开机自启/文件关联)、定时计划、局域网遥控、AI 审批模式。

### `list_devices` · 只读

列出本机显示器 (分辨率、刷新率、是否被自动选为超宽输出) 和声音输出设备。

### `set_output_settings` · ⚠ 需确认

设置全屏播放的输出：monitor (-1 自动选择超宽屏，或 list_devices 中的 index)、custom_rect + rect [x,y,宽,高] 自定义输出区域、audio_device (设备名称，"default" 为系统默认)、hw_decode 显卡硬件解码。

```json
{"type":"object","properties":{"monitor":{"type":"integer"},"custom_rect":{"type":"boolean"},"rect":{"type":"array","items":{"type":"integer"}},"audio_device":{"type":"string"},"hw_decode":{"type":"boolean"}}}
```

### `set_kiosk_settings` · ⚠ 需确认

设置展厅模式：project 开机后播放的项目 ("current" 表示当前已保存的项目，或 list_recent_projects 中的路径)、library_dir 遥控可切换的项目库文件夹 ("current_folder" 为当前项目所在文件夹)、autostart 开机自动进入展厅模式、file_association=true 关联 .uwv 文件双击播放。

```json
{"type":"object","properties":{"project":{"type":"string"},"library_dir":{"type":"string"},"autostart":{"type":"boolean"},"file_association":{"type":"boolean"}}}
```

### `set_schedule` · ⚠ 需确认

设置定时播放计划 (展厅模式下生效)：enabled、default_action 规则之外的时间 play / standby、default_project、rules (整体替换) 每条 {days: [1..7] 或 "weekdays"/"weekend"/"everyday", start "HH:MM", end "HH:MM" (可跨午夜), action play/standby, project "current" 或路径}。

```json
{"type":"object","properties":{"enabled":{"type":"boolean"},"default_action":{"type":"string","enum":["play","standby"]},"default_project":{"type":"string"},"rules":{"type":"array","items":{"type":"object","properties":{"enabled":{"type":"boolean"},"days":{},"start":{"type":"string"},"end":{"type":"string"},"action":{"type":"string","enum":["play","standby"]},"project":{"type":"string"}},"required":["start","end"]}}}}
```

### `set_remote` · ⚠ 需确认

设置局域网遥控 (手机浏览器控制展厅播放)：enabled、port (默认 8686)、pin 4~12 位数字 PIN 码。

```json
{"type":"object","properties":{"enabled":{"type":"boolean"},"port":{"type":"integer"},"pin":{"type":"string"}}}
```


## 界面

### `open_settings`

打开设置对话框的某个分页给用户看：venue 场地配置 / output / kiosk / schedule / remote / ai / local_ai 本地 AI 组件（语音识别、文字识别模型的下载与管理）/ about。

```json
{"type":"object","properties":{"tab":{"type":"string","enum":["venue","output","kiosk","schedule","remote","ai","local_ai","about"]}}}
```


## 素材与文件

### `list_recent_projects` · 只读

列出最近打开过的项目文件路径，以及当前项目路径。


## 导出

### `export_video` · ⚠ 需确认

把当前项目导出为视频文件。会弹出对话框让用户选择保存位置，导出在后台进行。format mp4 (默认) / mov / mkv / webm；codec hevc (默认，显卡硬件编码，画质最好) / h264 (兼容性最好，任何播放器都能打开) / av1 / prores (剪辑母版，需 mov) / vp9 (网页，需 webm)；scale 输出尺寸比例 (1 原尺寸，0.5 一半)；fps 25/30/50/60；start/end 导出范围 (秒)；audio 是否包含声音；bitrate_mbps (0 自动)。常用：展厅母版 = mp4+hevc+1；通用播放 = mp4+h264+0.5；剪辑 = mov+prores。

```json
{"type":"object","properties":{"format":{"type":"string","enum":["mp4","mov","mkv","webm"]},"scale":{"type":"number"},"fps":{"type":"integer","enum":[25,30,50,60]},"codec":{"type":"string","enum":["hevc","h264","av1","prores","vp9"]},"start":{"type":"number"},"end":{"type":"number"},"audio":{"type":"boolean"},"bitrate_mbps":{"type":"integer"}}}
```

### `get_export_status` · 只读

查看导出进度：running、progress (0~1)、eta_seconds、finished、failed、path。

### `cancel_export`

取消正在进行的导出 (已写入的文件会被删除)。


## 画布与墙面

### `get_zones` · 只读

查看四个可自定义显示区域 (左墙、中墙左侧区域、中墙右侧区域、右墙) 的位置、显示方式 (video_blur 视频模糊延伸 / custom 自定义内容)、背景与图层数量，以及视频窗口位置。

### `set_zone`

设置显示区域：zone = left / right / bar_left (中墙左侧区域) / bar_right (中墙右侧区域)；mode = video_blur 显示视频模糊延伸，custom 显示自定义背景与图层，join（只用于 bar_left / bar_right）与相邻的左 / 右墙联动：两块区域合成一整块画面，相邻墙的背景（动效、渐变、图片）连续地画过交界线，墙上的图层也可以伸进来，这是让墙角看不出来的最好办法；blur_mirror 模糊延伸时是否镜像衔接；bar_width 中墙两侧区域宽度 (像素，0 = 自动，即 16:9 视频两侧的空白)。

```json
{"type":"object","properties":{"zone":{"type":"string","enum":["left","right","bar_left","bar_right"]},"mode":{"type":"string","enum":["video_blur","custom","join"]},"blur_mirror":{"type":"boolean"},"bar_width":{"type":"integer"}},"required":["zone"]}
```


## 墙面

### `set_region_mode`

设置区域对模板的跟随方式：follow 跟随模板 (换模板时换外观，用户改过的文字/图片按角色保留，用户自己加的图层保留) / custom 自定义 (以当前外观为准，换模板不改动它) / locked 锁定 (换模板和编辑都不改变它)。forget_user_content=true 清除为该区域保留的用户内容。

```json
{"type":"object","properties":{"region":{"type":"string","enum":["left","right","center","bar_left","bar_right"]},"mode":{"type":"string","enum":["follow","custom","locked"]},"forget_user_content":{"type":"boolean"}},"required":["region","mode"]}
```


## 预设库

### `list_library` · 只读

列出预设库内容：templates 模板 / backgrounds 背景图片 / effects 程序化特效 / motions 动画组合 / textstyles 艺术字样式 / decor 装饰元素 (光晕、科技角框、分隔线、印章等)。返回 id、名称、分类。

```json
{"type":"object","properties":{"category":{"type":"string","enum":["templates","backgrounds","effects","motions","textstyles","decor"]}},"required":["category"]}
```

### `apply_library_item`

应用预设库内容：backgrounds 设为 target 区域背景；effects 设为背景 (as_layer=true 时作为图层叠加)；motions 应用到 layer_id 图层的动画；textstyles 套用到 layer_id 文字图层，或省略 layer_id 在 target 区域新建艺术字 (可给 text)；decor 作为图片图层添加到 target。target 为 left / right / bar_left / bar_right / center，省略时用当前选中区域。

```json
{"type":"object","properties":{"category":{"type":"string","enum":["backgrounds","effects","motions","textstyles","decor"]},"id":{"type":"string"},"target":{"type":"string","enum":["left","center","right","bar_left","bar_right"]},"layer_id":{"type":"string"},"as_layer":{"type":"boolean"},"text":{"type":"string"}},"required":["category","id"]}
```

### `apply_template`

套用模板 (替换模板涉及区域的背景与图层，可撤销)。name 为模板名称或 id (list_library category=templates)。regions 可只套用部分区域，例如 ["left"] 只换左墙 (此时不改变左右墙联动和中墙填充)。模板会按当前场地尺寸自动适配。

```json
{"type":"object","properties":{"name":{"type":"string"},"regions":{"type":"array","items":{"type":"string","enum":["left","right","bar_left","bar_right","center"]}}},"required":["name"]}
```

### `save_template`

把当前设计保存为用户模板 (图片会打包进模板文件)。

```json
{"type":"object","properties":{"name":{"type":"string"},"category":{"type":"string"},"description":{"type":"string"}},"required":["name"]}
```


## 场地

### `list_venues` · 只读

列出场地配置 (展厅固定尺寸：画布、左/中/右墙宽度、安全边距、中墙两侧区域宽度)，以及默认场地和与当前项目一致的场地。

### `apply_venue`

把某个场地配置应用到当前项目 (改变画布与墙面尺寸，现有内容按比例自动调整)。

```json
{"type":"object","properties":{"name":{"type":"string"}},"required":["name"]}
```

### `save_venue`

把当前项目的尺寸保存为场地配置 (独立的 .uwvenue 文件)。set_default=true 时设为新项目默认场地。

```json
{"type":"object","properties":{"name":{"type":"string"},"note":{"type":"string"},"set_default":{"type":"boolean"}},"required":["name"]}
```

### `set_default_venue` · ⚠ 需确认

设置新建项目默认使用的场地配置。

```json
{"type":"object","properties":{"name":{"type":"string"}},"required":["name"]}
```


## 预设库

### `create_effect_preset`

新建或修改 (传 id) 用户特效预设：effect 动效类型 (flow_gradient 流动渐变 / particles 粒子光斑 / light_sweep 光带扫光 / aurora 极光 / dot_grid 点阵 / starfield 星空穿梭 / plexus 粒子连线 / waves 流光丝带 / smoke 烟雾云海 / rays 光束圣光 / grid 科技网格 / ripple 水波涟漪 / hexgrid 六边形脉冲 / confetti 彩纸花瓣 / datastream 数据流)，fx [速度,密度,大小,强度] (0~3)，colors 4 色 (3 主色 + 底色)，blend 作为图层时的混合模式。

```json
{"type":"object","properties":{"id":{"type":"string"},"name":{"type":"string"},"category":{"type":"string"},"effect":{"type":"string","enum":["flow_gradient","particles","light_sweep","aurora","dot_grid","starfield","plexus","waves","smoke","rays","grid","ripple","hexgrid","confetti","datastream"]},"fx":{"type":"array","items":{"type":"number"},"description":"[速度, 密度, 大小, 强度] 0~3"},"colors":{"type":"array","items":{"type":"string"},"description":"4 个颜色：3 个主色 + 底色"},"blend":{"type":"string","enum":["normal","add","screen","multiply"]}},"required":["name"]}
```

### `create_text_style`

新建或修改 (传 id) 用户艺术字样式：font 字体 (Noto Sans SC / Inter / Ma Shan Zheng 毛笔 / Zhi Mang Xing 行书 / ZCOOL QingKe HuangYou 粗标题 / ZCOOL XiaoWei 典雅 / Orbitron / Bebas Neue / Cinzel / Playfair Display 或系统字体)、weight、size、color、color2 (渐变底色)、stroke + stroke_color (描边)、shadow + shadow_color (阴影/发光，偏移 0 即发光)、letter_spacing、italic、loop (shine 扫光 / pulse 脉动)、sample 预览文字。

```json
{"type":"object","properties":{"id":{"type":"string"},"name":{"type":"string"},"category":{"type":"string"},"sample":{"type":"string"},"font":{"type":"string"},"weight":{"type":"integer"},"size":{"type":"number"},"color":{"type":"string"},"color2":{"type":"string"},"gradient":{"type":"boolean"},"stroke":{"type":"number"},"stroke_color":{"type":"string"},"shadow":{"type":"number"},"shadow_color":{"type":"string"},"shadow_dx":{"type":"number"},"shadow_dy":{"type":"number"},"letter_spacing":{"type":"number"},"italic":{"type":"boolean"},"loop":{"type":"string"}},"required":["name"]}
```

### `create_motion_preset`

新建或修改 (传 id) 用户动效组合：anim_in 入场 (fade slide_up slide_down slide_left slide_right zoom typewriter blur none)、in_dur、loop 循环 (float breathe pulse sway rotate marquee shine none)、loop_speed、loop_amount、anim_out 出场、out_dur。

```json
{"type":"object","properties":{"id":{"type":"string"},"name":{"type":"string"},"desc":{"type":"string"},"anim_in":{"type":"string"},"in_dur":{"type":"number"},"loop":{"type":"string"},"loop_speed":{"type":"number"},"loop_amount":{"type":"number"},"anim_out":{"type":"string"},"out_dur":{"type":"number"}},"required":["name"]}
```

### `save_as_preset`

把现有内容存为用户预设：kind=textstyle (文字图层的样式) / motion (图层的动画) / effect (动效图层，或用 wall 指定背景为动效的区域)。

```json
{"type":"object","properties":{"kind":{"type":"string","enum":["textstyle","motion","effect"]},"layer_id":{"type":"string"},"wall":{"type":"string"},"name":{"type":"string"},"category":{"type":"string"},"desc":{"type":"string"}},"required":["kind","name"]}
```

### `get_preset` · 只读

查看某个预设的完整参数 (修改前先读取)。user=true 表示用户自己的预设，可以修改和删除。

```json
{"type":"object","properties":{"category":{"type":"string","enum":["templates","backgrounds","effects","motions","textstyles","decor"]},"id":{"type":"string"}},"required":["category","id"]}
```

### `delete_preset` · ⚠ 需确认

删除用户自己的预设或模板 (内置内容不能删除)。

```json
{"type":"object","properties":{"category":{"type":"string","enum":["templates","backgrounds","effects","motions","textstyles"]},"id":{"type":"string"}},"required":["category","id"]}
```

### `bake_background`

把某个区域当前的画面 (背景 + 图层，可用 include_layers=false 只取背景) 烘焙成一张静态背景图片，保存到预设库「背景」。可用 apply_to 立即设为若干区域的背景；remove_layers=true 时同时移除该区域原来的图层 (它们已经画进图片)。适合：用多个形状、渐变、文字、装饰、特效组合设计出静态背景。

```json
{"type":"object","properties":{"wall":{"type":"string","enum":["left","right","bar_left","bar_right"]},"name":{"type":"string"},"include_layers":{"type":"boolean"},"remove_layers":{"type":"boolean"},"apply_to":{"type":"array","items":{"type":"string","enum":["left","right","bar_left","bar_right"]}}},"required":["wall","name"]}
```

### `generate_background`

用程序化特效生成一张静态背景图片 (定格在 time 秒的画面)，保存到预设库「背景」，可用 apply_to 立即应用。例如 smoke 云雾、rays 光束、flow_gradient 渐变、waves 丝带、starfield 星空、hexgrid 蜂巢。

```json
{"type":"object","properties":{"name":{"type":"string"},"effect":{"type":"string","enum":["flow_gradient","particles","light_sweep","aurora","dot_grid","starfield","plexus","waves","smoke","rays","grid","ripple","hexgrid","confetti","datastream"]},"fx":{"type":"array","items":{"type":"number"},"description":"[速度, 密度, 大小, 强度] 0~3"},"colors":{"type":"array","items":{"type":"string"},"description":"4 个颜色：3 个主色 + 底色"},"time":{"type":"number"},"width":{"type":"integer"},"height":{"type":"integer"},"apply_to":{"type":"array","items":{"type":"string","enum":["left","right","bar_left","bar_right"]}}},"required":["name","effect"]}
```

### `delete_template` · ⚠ 需确认

删除用户保存的模板 (内置模板不能删除)。

```json
{"type":"object","properties":{"name":{"type":"string"}},"required":["name"]}
```


## 界面

### `get_ui_state` · 只读

读取用户此刻看到的界面：窗口与主题、左侧面板分页/预设分类、聚焦墙、打开的对话框（及表单内容）、选中的对象（图层完整属性）、右侧属性面板显示的分组（id/标题/是否展开）、播放状态、项目概况、导出进度。回答“这个怎么调”“我现在选的是什么”之类的问题前先调用。

### `ui_navigate` · 只读

带用户跳转到软件内的某个页面/对话框/对象（只改变界面显示，不修改项目）。target 为 uw:// 地址，例如 uw://settings/venue、uw://presets/effects、uw://select/layer/<ID>、uw://section/<分组ID>。也可以在回复里写 [按钮文字](uw://...) 让用户自己点击跳转。

```json
{"type":"object","properties":{"target":{"type":"string","description":"uw:// 跳转地址"}},"required":["target"]}
```

### `ui_highlight` · 只读

在界面上闪烁标出某个按钮/面板几秒钟，引导用户去点（会先切换到能看到它的分页）。control 例如 save、export、inspector、preset:effects、section:<分组ID>、layer:<图层ID>。

```json
{"type":"object","properties":{"control":{"type":"string"},"seconds":{"type":"number"}},"required":["control"]}
```

### `ui_section` · 只读

展开或收起右侧属性面板中的分组（id 见 get_ui_state 的 inspector.sections）。

```json
{"type":"object","properties":{"id":{"type":"string"},"open":{"type":"boolean"}},"required":["id"]}
```

### `close_dialog` · 只读

关闭当前打开的对话框（设置、导出、模板库、保存模板）。

### `fill_dialog`

替用户填写对话框表单：dialog=save_template，fields {name, category, description}。submit=false (默认) 只填好并打开对话框、标出“保存”按钮，由用户确认；submit=true 直接保存（仅在用户明确要求时）。

```json
{"type":"object","properties":{"dialog":{"type":"string","enum":["save_template"]},"fields":{"type":"object","properties":{"name":{"type":"string"},"category":{"type":"string"},"description":{"type":"string"}}},"submit":{"type":"boolean"}},"required":["dialog","fields"]}
```


## 诊断

### `get_debug_stats` · 只读

读取运行诊断数据：界面帧率/帧间隔/各阶段耗时、画布合成 CPU/GPU 耗时、每个视频的解码方式与解码/显示帧率、队列、播放时钟、CPU/内存/显存。用户反馈“卡顿”“掉帧”“视频不流畅”时先调用它定位原因。

### `set_debug_overlay` · 只读

显示/隐藏调试信息面板 (F12)；continuous=true 让界面持续刷新以测量最大帧率。

```json
{"type":"object","properties":{"show":{"type":"boolean"},"continuous":{"type":"boolean"}}}
```


## 中墙视频

### `get_video_frame` · 只读

查看中墙视频画面框 (所有片段共用的位置与大小) 和中墙两侧区域的宽度。

### `set_video_frame`

设置中墙视频画面框 (像素，相对中墙左上角)：x / y / w / h 任意组合；ratio = video (跟随视频比例) 或 W:H (16:9、4:3、21:9、1:1)；fill = height (铺满高度，例如 720P 放大到 1080) / wall (铺满中墙)；center = both / horizontal / vertical；bars_follow = frame (两侧区域宽度不变，片段比例不同时空余部分用模糊延伸填充；默认) / clip (两侧区域宽度跟随当前片段的画面，例如横屏后接竖屏时两侧区域变宽)。bars_follow=clip 时宽度怎样变化：bars_transition = transition (跟随片段之间的转场，默认) / timed (片段开始后用 bars_duration 秒过渡) / cut (直接切换)；bars_ease = smooth / linear / out (减速) / back (回弹)。某一段不想让两侧区域变化时，用 update_clip 把它的 bars_keep 设为 true。中墙两侧区域会自动填满画面框外的空间；单个片段可用 update_clip 的 own_frame + frame 设置独立位置。

```json
{"type":"object","properties":{"x":{"type":"number"},"y":{"type":"number"},"w":{"type":"number"},"h":{"type":"number"},"ratio":{"type":"string"},"fill":{"type":"string","enum":["height","wall"]},"center":{"type":"string","enum":["both","horizontal","vertical"]},"bars_follow":{"type":"string","enum":["frame","clip"]},"bars_transition":{"type":"string","enum":["transition","timed","cut"]},"bars_duration":{"type":"number"},"bars_ease":{"type":"string","enum":["smooth","linear","out","back"]}}}
```

### `reset_video_frame`

一键还原中墙视频画面框为自动 (按第一段视频的比例放到最大)。


## 多轨

### `list_tracks` · 只读

列出所有轨道和其中的片段：V1 = 主视频 (播放列表)，V2.. = 叠加在中墙上的视频轨，A2.. = 音轨。

### `add_track`

新建轨道：kind=video (视频轨，画面叠加在中墙视频之上，可以做画中画) / audio (音轨，放音乐或解说)。

```json
{"type":"object","properties":{"kind":{"type":"string","enum":["video","audio"]},"name":{"type":"string"}},"required":["kind"]}
```

### `update_track`

修改轨道：patch 可含 name / hidden (隐藏视频轨) / muted / locked / volume。track 为轨道 ID 或 V2 / A2。

```json
{"type":"object","properties":{"track":{"type":"string"},"patch":{"type":"object"}},"required":["track","patch"]}
```

### `delete_track` · ⚠ 需确认

删除轨道及其中的全部片段。

```json
{"type":"object","properties":{"track":{"type":"string"}},"required":["track"]}
```

### `add_track_clip`

把素材放到轨道上：track (ID 或 V2 / A2) 或 kind (video / audio，用第一条该类轨道)；start 时间轴开始秒 (默认播放头)；in / out 素材入点出点；patch 可设 frame [x,y,w,h] (占中墙比例的画面位置，不设则用视频画面框)、fit、opacity、blend、volume、muted、fade_in、fade_out。

```json
{"type":"object","properties":{"track":{"type":"string"},"kind":{"type":"string","enum":["video","audio"]},"asset":{"type":"string"},"start":{"type":"number"},"in":{"type":"number"},"out":{"type":"number"},"patch":{"type":"object"}},"required":["asset"]}
```

### `update_track_clip`

修改轨道片段 (移动 / 裁剪 / 换轨道 / 画面位置 / 音量 / 淡入淡出)：patch 字段 start、in、out、track、frame、fit、opacity、blend、volume、muted、fade_in、fade_out。

```json
{"type":"object","properties":{"id":{"type":"string"},"track":{"type":"string"},"index":{"type":"integer"},"patch":{"type":"object"}},"required":["patch"]}
```

### `split_track_clip`

在 time (时间轴秒，默认播放头) 处把轨道片段拆成两段。片段用 id，或 track + index。

```json
{"type":"object","properties":{"id":{"type":"string"},"track":{"type":"string"},"index":{"type":"integer"},"time":{"type":"number"}}}
```

### `delete_track_clip`

删除轨道片段（id，或 track + index）。

```json
{"type":"object","properties":{"id":{"type":"string"},"track":{"type":"string"},"index":{"type":"integer"}}}
```


## 播放列表

### `split_clip`

在 time (时间轴秒，默认播放头) 处把主视频 (V1 播放列表) 的片段拆成两段，两段首尾相接、中间硬切。片段用 id 或 index。

```json
{"type":"object","properties":{"id":{"type":"string"},"index":{"type":"integer"},"time":{"type":"number"}}}
```


## 互动

### `list_scripts` · 只读

列出项目里的互动脚本：id、文件名、类型 kind (component 互动组件 / director 总控脚本)、名称与说明、语法检查结果 (check_ok / error / error_line)、声明的参数、用在哪些图层 (及其参数值)、总控脚本是否启用。

### `read_script` · 只读

读取一个脚本的完整源码。line_numbers=true 时每行前加行号 (只用于阅读，edit_script 的 find 不要带行号)。

```json
{"type":"object","properties":{"script":{"type":"string","description":"脚本 ID 或文件名"},"line_numbers":{"type":"boolean"}},"required":["script"]}
```

### `write_script`

新建或整体替换一个互动脚本 (Lua 5.4)。script = 要替换的脚本 ID / 文件名 (省略或不存在 = 新建)，name = 文件名，code = 完整源码。写入后立即做语法检查并返回 check_ok / error / error_line / 声明的参数。写之前先用 get_script_api 查接口；写完必须 test_script。新建的组件要用 add_script_layer 放到区域里，总控脚本用 set_director_script 启用。

```json
{"type":"object","properties":{"script":{"type":"string"},"name":{"type":"string"},"code":{"type":"string"}},"required":["code"]}
```

### `edit_script`

局部修改脚本：把 find 的原文 (必须与脚本中完全一致，包括缩进；要唯一) 替换为 replace。all=true 替换全部出现处。修改后自动做语法检查。适合改几行，比 write_script 省事。

```json
{"type":"object","properties":{"script":{"type":"string"},"find":{"type":"string"},"replace":{"type":"string"},"all":{"type":"boolean"}},"required":["script","find","replace"]}
```

### `delete_script` · ⚠ 需确认

删除一个脚本，以及使用它的所有互动组件图层。

```json
{"type":"object","properties":{"script":{"type":"string"}},"required":["script"]}
```

### `add_script_layer`

把一个互动组件脚本放到区域里，成为可触摸的图层。wall = left / right / center / bar_left / bar_right；默认铺满区域 (或脚本 uw.meta 建议的尺寸)；x / y 是框中心在区域内的坐标，width / height 是框大小；params 设置参数值 (名字见脚本的 uw.param)。

```json
{"type":"object","properties":{"script":{"type":"string"},"wall":{"type":"string","enum":["left","right","center","bar_left","bar_right"]},"x":{"type":"number"},"y":{"type":"number"},"width":{"type":"number"},"height":{"type":"number"},"name":{"type":"string"},"params":{"type":"object"}},"required":["script","wall"]}
```

### `update_script_params`

修改互动组件图层 (layer = 图层 ID) 或已启用的总控脚本 (script) 的参数值。params 只需包含要改的参数，例如 {"color":"#FFB020","radius":500}；值为 null 表示恢复默认。reset=true 先全部恢复默认。

```json
{"type":"object","properties":{"layer":{"type":"string"},"script":{"type":"string"},"params":{"type":"object"},"reset":{"type":"boolean"}},"required":["params"]}
```

### `set_director_script`

启用或停用一个总控脚本 (kind = director：负责整个项目的流程，例如待机循环、触摸后播放某段、无人操作自动返回)。可同时用 params 设置参数。通常一个项目只启用一个总控脚本。

```json
{"type":"object","properties":{"script":{"type":"string"},"enabled":{"type":"boolean"},"params":{"type":"object"}},"required":["script"]}
```

### `list_components` · 只读

列出软件内置的互动组件 (点击涟漪、粒子跟随、触摸按钮、章节导航、图片轮播、时钟倒计时、数字滚动、小游戏、待机唤醒总控等)。

### `add_component`

把一个内置互动组件加入项目并放到区域 wall (默认左墙)；总控脚本类的组件会被启用。params 可同时设置参数。

```json
{"type":"object","properties":{"component":{"type":"string"},"wall":{"type":"string","enum":["left","right","center","bar_left","bar_right"]},"params":{"type":"object"}},"required":["component"]}
```

### `test_script` · 只读

在后台用项目的副本试运行全部互动脚本若干秒 (seconds，默认 2，最多 10)，可注入触摸和事件 events = "秒,tap,x,y;秒,down,x,y;秒,move,x,y;秒,up,x,y;秒,event,名字;秒,key,space" (x / y 为画布像素，左墙在最左边)。返回是否有脚本出错被停用、错误 (带行号)、print 输出、每帧耗时。不会改动项目。

```json
{"type":"object","properties":{"seconds":{"type":"number"},"events":{"type":"string"}}}
```

### `get_script_log` · 只读

查看互动脚本的输出与错误 (编辑器画布、互动预览和试运行共用的控制台)，最新的在最后。

```json
{"type":"object","properties":{"count":{"type":"integer"},"errors_only":{"type":"boolean"}}}
```

### `get_script_api` · 只读

查询互动脚本接口 (写脚本前先查)。不带 topic 返回主题列表；topic = lifecycle / param / draw / video / layer / time / event / misc，或 all 返回全部。

```json
{"type":"object","properties":{"topic":{"type":"string"}}}
```

### `interactive_preview`

打开 (on=true) 或关闭编辑器的互动预览：打开后用户在画布上点击就像触摸墙面。只在用户要求试用时使用。

```json
{"type":"object","properties":{"on":{"type":"boolean"}}}
```


## 看懂视频

### `analyze_video` · 只读

看懂主视频（播放列表）：程序在本机逐帧分析（镜头、颜色、视频左右边缘色、亮度、节奏），挑出有代表性的画面拼成故事板，同时在本机把视频里的讲话识别成带时间的讲稿（装了语音识别组件时；声音不离开电脑），再请看图模型一起看，返回「视频简报」(主题、章节、读到的文字、讲了什么 narration_summary、可上墙的原句 key_lines、风格、情绪、设计建议) 和测量数据。耗时约半分钟到一分钟，结果有缓存。为视频定制模板时第一步调用。

```json
{"type":"object","properties":{"source":{"type":"string","description":"默认 playlist；也可以是一个视频素材 ID"},"depth":{"type":"string","enum":["quick","standard","detailed"],"description":"看多少画面，默认 standard"},"focus":{"type":"string","description":"用户特别关心的方面，例如“片中出现的公司名”"},"refresh":{"type":"boolean","description":"忽略缓存重新分析"}}}
```

### `inspect_video` · 只读

细看视频的一段：在 start–end 秒之间取 4~12 张画面拼成一张高清故事板（start 与 end 相差不到 0.6 秒时取一张大图，适合读小字），然后回答 question。用于确认 analyze_video 里 uncertain 的内容、读出标题或机构名。

```json
{"type":"object","properties":{"start":{"type":"number"},"end":{"type":"number"},"question":{"type":"string"},"frames":{"type":"integer","minimum":4,"maximum":12}},"required":["start","question"]}
```

### `review_design` · 只读

检查当前设计的实际效果：在视频的几个时间点渲染整张画布（默认取 analyze_video 里色调差异最大的画面），连同两个墙角的放大图交给看图模型，另外总会带上开场首帧（0 秒），检查入场动画开始前画面是否完整。返回评分和问题清单（每条带具体改法）。定制模板完成后调用，按问题修改，最多 2 轮。

```json
{"type":"object","properties":{"times":{"type":"array","items":{"type":"number"},"maxItems":3},"focus":{"type":"string"}}}
```

### `look_at` · 只读

亲眼看一块画面：由你决定看哪里、多大、什么时间。target=image 看一张图片：asset 给图片素材 ID，或 path 给图片文件（用户贴进对话的附件就用它）。target=canvas（默认）看墙面画布的渲染结果：region 选一面墙或区域（left / center / right / bar_left / bar_right / video / corner_left / corner_right / all），或 layer 给图层 ID / 名称（自动带上周围一圈），或 rect [x,y,宽,高]（画布像素）任意框选；time 是时间（秒；不给时取当前播放头，并避开开头入场动画的那两秒；time:0 = 开场首帧，观众最先看到的画面，每次循环开头也是它）。target=window 看软件界面：panel 选 left / canvas / timeline / inspector / ai / all，或 rect（窗口像素）。程序只截这一块并缩放到合适大小（max_size，默认 1280），很宽的范围会自动切段排列；grid=true 叠加画布坐标参考线，方便说出准确位置。question 写要确认什么，返回看图模型的回答。只看需要确认的那一块，比整屏截图清楚得多；改完文字、位置、配色后用它确认效果。看墙角 (corner_left / corner_right) 时结果里带 corner_measured：程序量出的墙角两侧颜色和亮度差，墙角是否有硬边以它为准。

```json
{"type":"object","properties":{"target":{"type":"string","enum":["canvas","window","image"]},"asset":{"type":"string"},"path":{"type":"string"},"region":{"type":"string","enum":["all","left","center","right","bar_left","bar_right","video","corner_left","corner_right"]},"layer":{"type":"string","description":"图层 ID 或名称"},"rect":{"type":"array","items":{"type":"number"},"minItems":4,"maxItems":4,"description":"[x,y,宽,高]"},"time":{"type":"number"},"panel":{"type":"string","enum":["all","left","canvas","timeline","inspector","ai"]},"max_size":{"type":"number","description":"图片长边像素，256~2048"},"grid":{"type":"boolean"},"question":{"type":"string","description":"想确认什么"}}}
```

### `capture_video_still`

把主视频某一秒的画面存为图片素材（可选 blur 模糊 / dark 压暗），用作墙面背景或图层，营造与视频一致的氛围。

```json
{"type":"object","properties":{"time":{"type":"number"},"style":{"type":"string","enum":["plain","blur","dark"]},"name":{"type":"string"}},"required":["time"]}
```

### `apply_palette`

按给定调色板给设计重新配色：区域里的背景色、渐变、动效配色、文字和形状颜色按明暗顺序换成新颜色，中性色（黑白灰）基本保留，文字自动保证与背景的对比度。常用于套用内置模板后换成视频的配色（colors 用 analyze_video 测量到的 palette）。

```json
{"type":"object","properties":{"colors":{"type":"array","items":{"type":"string"},"minItems":2,"maxItems":8},"regions":{"type":"array","items":{"type":"string","enum":["left","center","right","bar_left","bar_right"]},"description":"默认除中墙外的全部区域"}},"required":["colors"]}
```


## 源码

### `get_animation_source` · 只读

读取图层的自定义动画代码 (Lua) 和写法说明。自定义动画每帧运行一次，直接修改 x / y / scale / rotation / opacity，能做出内置入场 / 循环动画做不到的运动（绕圈、弹跳、抖动、按公式运动、错开节奏的呼吸）。

```json
{"type":"object","properties":{"layer":{"type":"string","description":"图层 ID；不给时只返回写法说明"}}}
```

### `set_animation_code`

给图层设置自定义动画代码 (Lua，写法见 get_animation_source 的 guide)。程序先检查并试运行，有错误时不应用并返回带行号的错误。code 为空字符串 = 去掉。check_only=true 只检查。可撤销。

```json
{"type":"object","properties":{"layer":{"type":"string"},"code":{"type":"string"},"check_only":{"type":"boolean"}},"required":["code"]}
```

### `get_source` · 只读

读取项目里一个对象的完整源码 (JSON)：target = layer（id 图层 ID：全部属性、文字样式、关键帧、图片编辑 adjust、动画代码 anim_code、动效代码 fx_code）/ region（id = left / center / right / bar_left / bar_right：背景和全部图层）/ clip（id 或 index）/ canvas（画布、分区、画面框、真实转角、畸变矫正）/ project（整个项目）/ plugin（id：插件定义、参数和完整着色器）/ shader（程序内置着色器的源码，只读；不给 id 列出文件名）。需要一次改很多属性、整体调整一面墙的版式、或者普通命令没有覆盖到的细节时，读出来修改，再用 set_source 写回。

```json
{"type":"object","properties":{"target":{"type":"string","enum":["layer","region","clip","canvas","project","plugin","shader"]},"id":{"type":"string"},"index":{"type":"integer"}},"required":["target"]}
```

### `set_source`

把修改后的源码写回：target = layer（整体替换这个图层，ID 不变；source 里没写的属性回到默认值）/ region（替换这面墙 / 区域的背景和全部图层；图层缺少 id 或 id 重复时自动分配新的）/ project（替换整个项目的描述；assets 必须保持原样，素材只能通过导入添加）。写入前会检查：字段类型、枚举值、动效 / 动画代码能否编译。可撤销。能用 update_layer、set_wall_background 等普通命令完成的修改仍然优先用它们；set_source 用于大改和它们做不到的事。

```json
{"type":"object","properties":{"target":{"type":"string","enum":["layer","region","project"]},"id":{"type":"string"},"source":{"type":"object"}},"required":["target","source"]}
```

### `get_effect_source` · 只读

读取动效的源码 (HLSL)：effect 给内置动效的名字（plexus、dot_grid、aurora…）取它的源码作为改写的起点；或 wall / layer 取那面墙背景 / 那个动效图层当前使用的代码（自定义的或内置的）。code 是可编辑的语句，full_source 是完整、可单独编译的着色器（全部声明、palette 等辅助函数、base / inten 等变量和 main）。结果里的 guide 说明可用的变量、函数和规则。想要内置动效做不到的画面（新的图案、不同的运动方式、把两种动效合在一起）时，先读源码，改写后用 set_effect_code 应用。

```json
{"type":"object","properties":{"effect":{"type":"string","description":"内置动效名"},"wall":{"type":"string","enum":["left","center","right","bar_left","bar_right"]},"layer":{"type":"string","description":"动效图层 ID"}}}
```

### `set_effect_code`

给一面墙 / 区域的背景 (wall) 或一个动效图层 (layer) 设置自定义动效源码 (HLSL，写法见 get_effect_source 的 guide)。程序先编译：有错误时不应用，并返回带行号的错误信息，改正后重试；编译通过才生效（背景会切换为动效类型）。code 为空字符串 = 清除自定义代码，用回内置动效。check_only=true 只检查能否编译。可撤销。

```json
{"type":"object","properties":{"wall":{"type":"string","enum":["left","center","right","bar_left","bar_right"]},"layer":{"type":"string"},"code":{"type":"string"},"check_only":{"type":"boolean"}},"required":["code"]}
```

### `get_template_source` · 只读

读取一个模板（内置或用户的）的完整源码 (JSON)：每个区域的背景、图层、动画、文字样式、配色。用于在现有模板的基础上精确修改，或学习内置模板的做法。include_code=true 时另外返回 effect_sources：模板用到的每个动效（内置的也包括）的完整着色器源码，按「区域.bg」「区域.layers[序号]」列出。

```json
{"type":"object","properties":{"name":{"type":"string","description":"模板名称或 id"},"include_code":{"type":"boolean"}},"required":["name"]}
```

### `save_template_source`

把模板源码 (get_template_source 的 source，修改后) 保存为用户模板。name 是新模板的名称（与已有的用户模板同名时覆盖；内置模板不会被改动）；based_on 填源码来自哪个模板，它内嵌的图片会自动带过来。源码里的自定义动效 (fx_code) 会先检查能否编译。保存后用 apply_template 套用。

```json
{"type":"object","properties":{"name":{"type":"string"},"source":{"type":"object"},"based_on":{"type":"string"}},"required":["name","source"]}
```


## 图片编辑

### `remove_background`

一键去除图片图层的背景（抠图），在本机完成。method = auto（默认：四周是单一颜色时按颜色去除，否则用 AI 抠图模型）/ color（纯色背景：Logo、产品图，边缘最干净；tolerance 0.02~0.45 控制和背景色相差多少以内算背景，默认 0.12）/ ai（照片、人物、复杂背景）。结果是一张带透明背景的新图片素材，图层改用它，原图保留。可撤销。

```json
{"type":"object","properties":{"id":{"type":"string","description":"图片图层 ID"},"method":{"type":"string","enum":["auto","color","ai"]},"tolerance":{"type":"number"}},"required":["id"]}
```

### `recolor_layer`

一键换色：把图片图层换成指定颜色。mode = auto（默认：带透明背景的图片整体换色，照片着色）/ solid（整体换成这个颜色，保留透明度；白色 Logo 换成品牌色、深色图标换成白色）/ colorize（着色，保留明暗）。amount 0~1 是强度，0 = 恢复原色。不改动素材。

```json
{"type":"object","properties":{"id":{"type":"string"},"color":{"type":"string","description":"#RRGGBB"},"amount":{"type":"number"},"mode":{"type":"string","enum":["auto","solid","colorize"]}},"required":["id","color"]}
```

### `crop_layer`

裁切图片图层：left / top / right / bottom 是四边各裁掉的比例 (0~0.9)；或 aspect 给出比例（如 1:1、16:9、3:4）做居中裁切，两者可以一起用（先按比例、再单独改某一边）。fit_box（默认 true）让图层的框变成裁切后的形状（宽度不变）。不改动素材，全部填 0 即恢复。

```json
{"type":"object","properties":{"id":{"type":"string"},"left":{"type":"number"},"top":{"type":"number"},"right":{"type":"number"},"bottom":{"type":"number"},"aspect":{"type":"string"},"fit_box":{"type":"boolean"}},"required":["id"]}
```

### `reset_image_edits`

清除图片图层的全部编辑（裁切、翻转、调色、换色、圆角），恢复素材原样。其余编辑项用 update_layer 的 patch 设置：{"adjust":{"flip_h":true,"brightness":0.1,"contrast":0.2,"saturation":-1,"hue":30,"invert":false,"radius":0.1}}（字段见 get_property_schema kind=layer 的 adjust）。

```json
{"type":"object","properties":{"id":{"type":"string"}},"required":["id"]}
```


## 场景与切屏

### `list_scenes` · 只读

列出场景。场景 = 一套完整的墙面设计（左右墙和中墙两侧区域的背景、图层）；每段主视频可以指定播放时显示哪个场景，不指定时全部片段共用一套。

### `add_scene`

新建场景并开始编辑它。默认复制当前正在编辑的设计；copy_from 可给另一个场景的 ID / 名称，或 empty 从空白开始。clip（片段序号，从 0 开始）让这一段使用新场景。之后的 apply_template、set_wall_background、add_*_layer 等只作用在新场景上——这就是“给第二段视频单独做一套模板”的做法。

```json
{"type":"object","properties":{"name":{"type":"string"},"copy_from":{"type":"string"},"clip":{"type":"integer"},"clip_id":{"type":"string"}}}
```

### `set_clip_scene`

指定一段主视频播放时显示哪个场景（scene 给场景 ID 或名称，default = 默认场景）。

```json
{"type":"object","properties":{"clip":{"type":"integer"},"clip_id":{"type":"string"},"scene":{"type":"string"}},"required":["scene"]}
```

### `select_scene`

切换正在编辑的场景：画布显示它，之后的墙面修改都作用在它上面（播放头进入另一段视频时会自动换成那一段的场景）。

```json
{"type":"object","properties":{"scene":{"type":"string"}},"required":["scene"]}
```

### `rename_scene`

给场景改名。

```json
{"type":"object","properties":{"scene":{"type":"string"},"name":{"type":"string"}},"required":["scene","name"]}
```

### `delete_scene`

删除一个场景（默认场景不能删）；使用它的片段回到默认场景。可撤销。

```json
{"type":"object","properties":{"scene":{"type":"string"}},"required":["scene"]}
```

### `list_transitions` · 只读

列出内置的全屏切屏过渡，以及每段主视频现在的转场设置。

### `get_transition_source` · 只读

读取全屏切屏过渡的源码 (HLSL) 和写法说明：name 给内置过渡的名称，或 clip 取那一段现在使用的过渡。想要内置里没有的过渡时，读一个接近的，改写后用 set_transition 的 code 应用。

```json
{"type":"object","properties":{"name":{"type":"string"},"clip":{"type":"integer"},"clip_id":{"type":"string"}}}
```

### `set_transition`

设置一段主视频切到下一段时的全屏切屏过渡：整张画布（视频 + 三面墙的设计）一起过渡，下一段用了另一个场景时墙面设计也在过渡里换过去。clip 是片段序号（从 0 开始），或 all=true 应用到所有片段。name = 内置过渡名称 (list_transitions)，none = 取消全屏过渡；code = 自定义过渡源码（程序先编译，报错时不应用并返回带行号的错误）；duration = 过渡时长（秒）。

```json
{"type":"object","properties":{"clip":{"type":"integer"},"clip_id":{"type":"string"},"all":{"type":"boolean"},"name":{"type":"string"},"code":{"type":"string"},"duration":{"type":"number"}}}
```


## 插件

### `list_plugins` · 只读

列出插件：项目里正在用的（参数、当前值、是否自定义代码）、内置插件（border_blend 边界融合、color_grade 统一调色）和用户插件库里的。插件是作用于整张画面的功能（在所有墙面、视频、图层画好之后运行），例如让模糊扩展与两侧区域的分界柔和过渡。

### `add_plugin`

把插件加到项目：kind = 内置插件（border_blend / color_grade），或 library = 插件库里的名称；可同时给 values {参数名: 值}、colors ["#RRGGBB"]。可撤销。

```json
{"type":"object","properties":{"kind":{"type":"string","enum":["border_blend","color_grade"]},"library":{"type":"string"},"values":{"type":"object"},"colors":{"type":"array","items":{"type":"string"}},"enabled":{"type":"boolean"}}}
```

### `update_plugin`

调整项目里的插件：values {参数名: 值}（开关用 true/false 或 0/1，选项可以给序号或选项文字）、colors、enabled、name、move（up / down / first / last，插件按顺序执行）。

```json
{"type":"object","properties":{"id":{"type":"string"},"values":{"type":"object"},"colors":{"type":"array","items":{"type":"string"}},"enabled":{"type":"boolean"},"name":{"type":"string"},"move":{"type":"string","enum":["up","down","first","last"]}},"required":["id"]}
```

### `remove_plugin`

从项目移除插件（可撤销）。

```json
{"type":"object","properties":{"id":{"type":"string"}},"required":["id"]}
```

### `get_plugin_source` · 只读

读取插件的源码：code 是可编辑的部分（函数体语句），full_source 是完整、可以单独编译的着色器（包含全部声明、辅助函数、参数变量和 main），definition 是参数和颜色的定义，guide 是写法说明。id = 项目里的插件，或 kind = 内置插件；都不给时只返回 guide。

```json
{"type":"object","properties":{"id":{"type":"string"},"kind":{"type":"string"}}}
```

### `set_plugin_code`

修改项目里插件的代码（code：函数体语句，或带 main 的完整着色器）；可同时给新的 params / colors 定义（同名参数保留当前值）。先编译，有错误不应用并返回带行号的错误。内置插件给空字符串 = 恢复原来的代码。check_only=true 只检查。可撤销。

```json
{"type":"object","properties":{"id":{"type":"string"},"code":{"type":"string"},"params":{"type":"array","items":{"type":"object"}},"colors":{"type":"array","items":{"type":"object"}},"check_only":{"type":"boolean"}},"required":["id","code"]}
```

### `create_plugin`

写一个新插件并加到项目（写法见 get_plugin_source 的 guide）：name、description、params（[{name 英文标识, label 中文名, type slider|toggle|choice, min, max, default, options "甲|乙"}]，最多 8 个，代码里用同名变量）、colors（[{label, value "#RRGGBB"}]，最多 2 个，代码里是 color1 / color2）、code。先编译，有错误不添加。save=true 同时存进插件库。

```json
{"type":"object","properties":{"name":{"type":"string"},"description":{"type":"string"},"params":{"type":"array","items":{"type":"object"}},"colors":{"type":"array","items":{"type":"object"}},"code":{"type":"string"},"save":{"type":"boolean"},"check_only":{"type":"boolean"}},"required":["name","code"]}
```

### `save_plugin`

把项目里的插件存进用户插件库（以后在任何项目里都能添加），或给 path 导出成 .uwplugin 文件（可以发给别人导入）。

```json
{"type":"object","properties":{"id":{"type":"string"},"name":{"type":"string"},"path":{"type":"string"}},"required":["id"]}
```

### `import_plugin`

导入 .uwplugin 文件（别人分享的插件）并加到项目；导入前检查代码能否编译。

```json
{"type":"object","properties":{"path":{"type":"string"}},"required":["path"]}
```

