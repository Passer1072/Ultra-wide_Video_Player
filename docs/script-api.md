# 互动脚本接口参考

> 由程序自动生成（`UltraWallCli.exe --script-api-doc`），接口版本 1。用法和示例见「互动内容」一章。


## 回调与内置变量

| 接口 | 说明 |
|---|---|
| `function init()` | 加载后调用一次。准备变量、开始定时器。 |
| `function update(dt)` | 每帧调用。dt = 距上一帧的秒数（通常约 0.016）。 |
| `function draw(g)` | 每帧调用，用 g 画出组件。坐标以组件框左上角为原点，单位是画布像素，g.w / g.h 是框的大小。总控脚本的 draw(g) 画在整张画布上（最上层）。 |
| `function on_pointer(e)` | 手指 / 鼠标在组件上按下、移动、抬起。e.phase = "down" / "move" / "up" / "cancel"，e.x / e.y = 组件内坐标，e.cx / e.cy = 画布坐标，e.id = 手指编号（多点触摸各不相同，鼠标是 0）。按下后同一根手指的后续事件都发给这个组件。总控脚本收到没有落在任何组件上的触摸（坐标是画布像素）。 |
| `function on_tap(e)` | 轻点（按下后很快抬起、没有拖动）。字段同 on_pointer。 |
| `function on_key(e)` | 键盘：e.key = "space" / "enter" / "left" / "a" / "1" / "f1" ……，e.down = 按下还是抬起。 |
| `function on_event(name, data)` | 收到事件：手机遥控按钮（name = 按钮 id）、其他脚本的 uw.emit。 |
| `function on_video(e)` | 视频切换：e.type = "clip"（换到另一个片段，e.clip / e.prev 是片段号）或 "loop"（播放列表或停留的片段又循环了一次）。 |
| `self` | 本组件的信息：self.id（图层 ID）、self.name、self.wall（所在区域）、self.w / self.h（框的大小）、self.director（是否总控脚本）。 |
| `P` | 参数的当前值：P.颜色名 等，名字就是 uw.param 里的 name。用户在属性面板里改参数后，组件会重新加载。 |

## 组件信息与参数

| 接口 | 说明 |
|---|---|
| `uw.meta{ name, description, kind, size }` | 组件信息（写在脚本开头）：name 名称、description 说明、kind = "component"（互动组件，默认）或 "director"（总控脚本）、size = {宽, 高} 建议尺寸。 |
| `uw.param{ name, type, default, label, min, max, step, options, hint }` | 声明一个可在属性面板里调整的参数，返回当前值（同时可用 P.name 读取）。type：number 数字、color 颜色 ("#RRGGBB")、text 文字、bool 开关、choice 选项（options = {"a", "b"}）、image 图片（素材名）、sound 声音（素材名）、layer 图层（图层名）。 |

## 绘图 (g)

| 接口 | 说明 |
|---|---|
| `g.rect(x, y, w, h, color, radius)` | 填充矩形；radius 圆角（可省略）。颜色写成 "#RRGGBB" / "#RRGGBBAA"，或 {r, g, b, a}（0~1），或 0xRRGGBB。 |
| `g.border(x, y, w, h, color, width, radius)` | 矩形边框。 |
| `g.circle(x, y, r, color)` | 实心圆（x, y 是圆心）。 |
| `g.ring(x, y, r, color, width)` | 圆环。 |
| `g.line(x1, y1, x2, y2, color, width)` | 直线（两端圆头）。 |
| `g.gradient(x, y, w, h, color1, color2, dir, radius)` | 渐变矩形；dir = "v" 上下（默认）或 "h" 左右。 |
| `g.glow(x, y, w, h, color, blur, radius)` | 柔和的发光 / 阴影（模糊半径 blur，默认 24）。 |
| `g.image(name, x, y, w, h, alpha, fit, radius)` | 画图片：name 是项目里图片素材的文件名或 ID，或内置素材 "lib:decor/dec_orb_blue.png"、"lib:backgrounds/bg_nebula_blue.jpg"。w / h 省略时用原尺寸；fit = "stretch"（默认）/ "contain" / "cover"。 |
| `g.text(s, x, y, opts)` | 写字。opts = { size = 48, color = "#FFFFFF", align = "left" / "center" / "right", valign = "top" / "middle" / "bottom", font = "Noto Sans SC", weight = 500, spacing = 0, line_height = 1.25 }；也可以写成 g.text(s, x, y, 字号, 颜色, 对齐)。\n 换行。 |
| `g.measure(s, opts)` | 文字的宽和高（opts 同 g.text）。 |
| `g.push() / g.pop()` | 保存 / 恢复当前的变换和透明度。 |
| `g.translate(x, y) / g.rotate(deg) / g.scale(sx, sy)` | 移动 / 旋转（角度，顺时针）/ 缩放之后画的内容。 |
| `g.alpha(a)` | 之后画的内容的不透明度 0~1（再乘上图层自己的不透明度）。 |
| `g.blend(mode)` | 混合模式："normal" / "add"（发光叠加）/ "screen" / "multiply"。 |
| `g.clip(x, y, w, h) / g.unclip()` | 只在这个矩形里画（可以嵌套）。 |
| `g.w / g.h` | 组件框的宽和高（总控脚本：整张画布）。 |

## 视频控制 (uw.video)

| 接口 | 说明 |
|---|---|
| `uw.video.play() / pause() / toggle()` | 播放 / 暂停 / 切换。 |
| `uw.video.jump(clip, opts)` | 跳到某个片段的开头。clip = 片段号（1 开始）或视频文件名。opts.fade = 淡出淡入秒数；opts.hold = true 到了之后一直循环这一段；opts.after = 片段号：这一段播完后转去循环那一段（opts.after = true：循环这一段）。返回片段号。 |
| `uw.video.hold(clip)` | 停留：无缝地反复播放这一段（省略 clip = 当前片段），直到 release / jump / seek。停留期间附加轨道（V2.. / A2..）暂停。 |
| `uw.video.release()` | 结束停留，从当前位置继续按播放列表播放。 |
| `uw.video.seek(seconds) / next() / prev()` | 跳到时间轴上的某一秒 / 下一段 / 上一段。 |
| `uw.video.volume(v) / mute(on)` | 音量 0~2，静音。 |
| `uw.video.time / duration / clip / clips / playing / loops / hold` | 只读的播放状态：时间轴时间、总时长、当前片段号、片段数、是否在播、循环次数、停留的片段号（0 = 没有）。 |
| `uw.video.clip_name(n)` | 片段的视频文件名。 |

## 图层与区域

| 接口 | 说明 |
|---|---|
| `uw.layer(name)` | 按图层名称或 ID 找到项目里的图层，返回一个可以读写的对象（找不到返回 nil）。可读写：x y w h scale rotation opacity visible text color；只读：id name wall。修改只影响这次播放，不会改动保存的文件。 |
| `layer:show() / hide() / toggle()` | 显示 / 隐藏图层。 |
| `layer:animate(props, seconds, ease, done)` | 把图层的数值属性在若干秒内变到目标值，例如 L:animate({ y = 300, opacity = 1 }, 0.6, "back")。 |
| `uw.layers(region)` | 某个区域（"left" "center" "right" "bar_left" "bar_right"）的全部图层，省略 = 全部。 |
| `uw.region(name)` | 区域在画布上的位置 {x, y, w, h}（画布像素）。 |
| `uw.canvas` | 画布大小 {w, h}。 |

## 时间、动画与流程

| 接口 | 说明 |
|---|---|
| `uw.time / uw.dt / uw.frame` | 连续时钟（秒，视频循环时不会跳回 0）/ 本帧间隔 / 帧号。 |
| `uw.after(seconds, fn)` | 若干秒后调用一次，返回句柄（句柄:cancel() 取消）。 |
| `uw.every(seconds, fn)` | 每隔若干秒调用一次。 |
| `uw.tween(obj, props, seconds, ease, done)` | 把表（或图层）里的数值平滑地变到目标值。ease：linear in out in_out back elastic bounce，或自己的函数。 |
| `uw.run(fn) / uw.wait(seconds) / uw.wait_event(name)` | 像写剧本一样按顺序写流程：uw.run(function() 做A; uw.wait(2); 做B end)。wait 只暂停这个流程，不会卡住画面。 |
| `uw.ease.out(t) ……` | 缓动函数（输入 0~1，输出 0~1）。 |
| `uw.clock()` | 电脑的当前时间 {year, month, day, hour, min, sec, ms, wday}（wday 1 = 星期一）。 |

## 事件、遥控与数据

| 接口 | 说明 |
|---|---|
| `uw.emit(name, data)` | 发出事件（下一帧送到所有脚本的 on_event 和 uw.on）。用于组件之间配合。 |
| `uw.on(name, fn)` | 订阅事件，返回句柄。name = "video" 时收到视频切换事件。 |
| `uw.on("touch", fn)` | 每次有手指按下（不论落在哪个组件上）都会调用 fn(e)，e.x / e.y 是画布坐标、e.id 是手指编号。总控脚本用它判断有没有人在操作（例如无人操作 60 秒后回到待机）。 |
| `uw.remote.button{ id, label, group }` | 在手机遥控页面上加一个按钮；点击后所有脚本收到 on_event(id)。 |
| `uw.state` | 所有脚本共享的表（例如总控脚本记录当前章节，组件读取）。 |
| `uw.store.get(key, default) / uw.store.set(key, value)` | 保存在这台电脑上的小数据（重启后还在），例如游戏最高分。每个值最多 64 KB。 |
| `uw.sound(name, volume)` | 播放一段声音素材（项目里音频素材的文件名）。 |

## 其他

| 接口 | 说明 |
|---|---|
| `print(...) / uw.log(...) / uw.warn(...)` | 输出到「互动」分页的控制台。 |
| `require(name)` | 加载项目里的另一个脚本作为模块（它 return 的值）。 |
| `uw.clamp(x, a, b) / uw.lerp(a, b, t) / uw.dist(x1, y1, x2, y2)` | 常用数学。 |
| `uw.rgba(r, g, b, a) / uw.hsv(h, s, v, a)` | 组合颜色字符串（r g b a、s v 为 0~1，h 为 0~360 度）。 |
| `uw.image_size(name) / uw.text_width(s, size, font, weight)` | 图片尺寸 / 文字宽度。 |
| `uw.api / uw.version` | 接口版本（1）/ 软件版本。 |
| `可用的 Lua 标准库` | string table math utf8 coroutine 以及 pairs ipairs type tostring tonumber select pcall error assert setmetatable 等。没有 io os package debug load loadfile dofile：脚本不能读写文件、不能联网、不能运行程序。 |
