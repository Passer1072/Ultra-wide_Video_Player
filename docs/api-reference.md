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


## 画布与墙面

### `set_wall_split`

设置三面墙的分割：可给出左墙宽度与右墙宽度 (像素)，或分割线位置，或预设 1:2:1 / thirds / 1:3:1。画布总宽 = 左 + 中 + 右。

```json
{"type":"object","properties":{"left_width":{"type":"integer"},"right_width":{"type":"integer"},"split_left_center":{"type":"integer"},"split_center_right":{"type":"integer"},"preset":{"type":"string","enum":["1:2:1","thirds","1:3:1"]}}}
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

在编辑器中选中对象，方便用户查看：kind=wall(需 wall) / layer / clip / asset (需 id) / none。

```json
{"type":"object","properties":{"kind":{"type":"string","enum":["none","wall","layer","clip","asset"]},"id":{"type":"string"},"wall":{"type":"string","enum":["left","center","right","bar_left","bar_right"]}},"required":["kind"]}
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

打开设置对话框的某个分页给用户看：venue 场地配置 / output / kiosk / schedule / remote / ai / about。

```json
{"type":"object","properties":{"tab":{"type":"string","enum":["venue","output","kiosk","schedule","remote","ai","about"]}}}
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

设置显示区域：zone = left / right / bar_left (中墙左侧区域) / bar_right (中墙右侧区域)；mode = video_blur 显示视频模糊延伸，或 custom 显示自定义背景与图层；blur_mirror 模糊延伸时是否镜像衔接；bar_width 中墙两侧区域宽度 (像素，0 = 自动，即 16:9 视频两侧的空白)。

```json
{"type":"object","properties":{"zone":{"type":"string","enum":["left","right","bar_left","bar_right"]},"mode":{"type":"string","enum":["video_blur","custom"]},"blur_mirror":{"type":"boolean"},"bar_width":{"type":"integer"}},"required":["zone"]}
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

设置中墙视频画面框 (像素，相对中墙左上角)：x / y / w / h 任意组合；ratio = video (跟随视频比例) 或 W:H (16:9、4:3、21:9、1:1)；fill = height (铺满高度，例如 720P 放大到 1080) / wall (铺满中墙)；center = both / horizontal / vertical；bars_follow = frame (两侧区域跟随画面框) / clip (跟随当前片段)。中墙两侧区域会自动填满画面框外的空间；单个片段可用 update_clip 的 own_frame + frame 设置独立位置。

```json
{"type":"object","properties":{"x":{"type":"number"},"y":{"type":"number"},"w":{"type":"number"},"h":{"type":"number"},"ratio":{"type":"string"},"fill":{"type":"string","enum":["height","wall"]},"center":{"type":"string","enum":["both","horizontal","vertical"]},"bars_follow":{"type":"string","enum":["frame","clip"]}}}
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

