/* The script API reference: the single source for docs/script-api.md, uw.d.lua, the AI guide and get_script_api. */
#include "interact.h"

static const IxApiDoc k_api[] = {
    /* ---- lifecycle ---- */
    { "lifecycle", "function init()", "加载后调用一次。准备变量、开始定时器。", "fun()" },
    { "lifecycle", "function update(dt)", "每帧调用。dt = 距上一帧的秒数（通常约 0.016）。", "fun(dt: number)" },
    { "lifecycle", "function draw(g)", "每帧调用，用 g 画出组件。坐标以组件框左上角为原点，单位是画布像素，g.w / g.h 是框的大小。总控脚本的 draw(g) 画在整张画布上（最上层）。", "fun(g: UwGraphics)" },
    { "lifecycle", "function on_pointer(e)", "手指 / 鼠标在组件上按下、移动、抬起。e.phase = \"down\" / \"move\" / \"up\" / \"cancel\"，e.x / e.y = 组件内坐标，e.cx / e.cy = 画布坐标，e.id = 手指编号（多点触摸各不相同，鼠标是 0）。按下后同一根手指的后续事件都发给这个组件。总控脚本收到没有落在任何组件上的触摸（坐标是画布像素）。", "fun(e: UwPointer)" },
    { "lifecycle", "function on_tap(e)", "轻点（按下后很快抬起、没有拖动）。字段同 on_pointer。", "fun(e: UwPointer)" },
    { "lifecycle", "function on_key(e)", "键盘：e.key = \"space\" / \"enter\" / \"left\" / \"a\" / \"1\" / \"f1\" ……，e.down = 按下还是抬起。", "fun(e: {key: string, down: boolean})" },
    { "lifecycle", "function on_event(name, data)", "收到事件：手机遥控按钮（name = 按钮 id）、其他脚本的 uw.emit。", "fun(name: string, data: any)" },
    { "lifecycle", "function on_video(e)", "视频切换：e.type = \"clip\"（换到另一个片段，e.clip / e.prev 是片段号）或 \"loop\"（播放列表或停留的片段又循环了一次）。", "fun(e: {type: string, clip: integer, prev: integer, loops: integer})" },
    { "lifecycle", "self", "本组件的信息：self.id（图层 ID）、self.name、self.wall（所在区域）、self.w / self.h（框的大小）、self.director（是否总控脚本）。", "{id: string, name: string, wall: string, w: number, h: number, director: boolean}" },
    { "lifecycle", "P", "参数的当前值：P.颜色名 等，名字就是 uw.param 里的 name。用户在属性面板里改参数后，组件会重新加载。", "table<string, any>" },
    /* ---- parameters ---- */
    { "param", "uw.meta{ name, description, kind, size }", "组件信息（写在脚本开头）：name 名称、description 说明、kind = \"component\"（互动组件，默认）或 \"director\"（总控脚本）、size = {宽, 高} 建议尺寸。", "fun(t: {name?: string, description?: string, kind?: string, size?: number[]})" },
    { "param", "uw.param{ name, type, default, label, min, max, step, options, hint }", "声明一个可在属性面板里调整的参数，返回当前值（同时可用 P.name 读取）。type：number 数字、color 颜色 (\"#RRGGBB\")、text 文字、bool 开关、choice 选项（options = {\"a\", \"b\"}）、image 图片（素材名）、sound 声音（素材名）、layer 图层（图层名）。", "fun(t: {name: string, type?: string, default?: any, label?: string, min?: number, max?: number, step?: number, options?: string[], hint?: string}): any" },
    /* ---- drawing ---- */
    { "draw", "g.rect(x, y, w, h, color, radius)", "填充矩形；radius 圆角（可省略）。颜色写成 \"#RRGGBB\" / \"#RRGGBBAA\"，或 {r, g, b, a}（0~1），或 0xRRGGBB。", "fun(x: number, y: number, w: number, h: number, color?: UwColor, radius?: number)" },
    { "draw", "g.border(x, y, w, h, color, width, radius)", "矩形边框。", "fun(x: number, y: number, w: number, h: number, color?: UwColor, width?: number, radius?: number)" },
    { "draw", "g.circle(x, y, r, color)", "实心圆（x, y 是圆心）。", "fun(x: number, y: number, r: number, color?: UwColor)" },
    { "draw", "g.ring(x, y, r, color, width)", "圆环。", "fun(x: number, y: number, r: number, color?: UwColor, width?: number)" },
    { "draw", "g.line(x1, y1, x2, y2, color, width)", "直线（两端圆头）。", "fun(x1: number, y1: number, x2: number, y2: number, color?: UwColor, width?: number)" },
    { "draw", "g.gradient(x, y, w, h, color1, color2, dir, radius)", "渐变矩形；dir = \"v\" 上下（默认）或 \"h\" 左右。", "fun(x: number, y: number, w: number, h: number, c1: UwColor, c2: UwColor, dir?: string, radius?: number)" },
    { "draw", "g.glow(x, y, w, h, color, blur, radius)", "柔和的发光 / 阴影（模糊半径 blur，默认 24）。", "fun(x: number, y: number, w: number, h: number, color?: UwColor, blur?: number, radius?: number)" },
    { "draw", "g.image(name, x, y, w, h, alpha, fit, radius)", "画图片：name 是项目里图片素材的文件名或 ID，或内置素材 \"lib:decor/dec_orb_blue.png\"、\"lib:backgrounds/bg_nebula_blue.jpg\"。w / h 省略时用原尺寸；fit = \"stretch\"（默认）/ \"contain\" / \"cover\"。", "fun(name: string, x: number, y: number, w?: number, h?: number, alpha?: number, fit?: string, radius?: number)" },
    { "draw", "g.text(s, x, y, opts)", "写字。opts = { size = 48, color = \"#FFFFFF\", align = \"left\" / \"center\" / \"right\", valign = \"top\" / \"middle\" / \"bottom\", font = \"Noto Sans SC\", weight = 500, spacing = 0, line_height = 1.25 }；也可以写成 g.text(s, x, y, 字号, 颜色, 对齐)。\\n 换行。", "fun(s: any, x: number, y: number, opts?: table|number, color?: UwColor, align?: string)" },
    { "draw", "g.measure(s, opts)", "文字的宽和高（opts 同 g.text）。", "fun(s: any, opts?: table|number): number, number" },
    { "draw", "g.push() / g.pop()", "保存 / 恢复当前的变换和透明度。", "fun()" },
    { "draw", "g.translate(x, y) / g.rotate(deg) / g.scale(sx, sy)", "移动 / 旋转（角度，顺时针）/ 缩放之后画的内容。", "fun(...)" },
    { "draw", "g.alpha(a)", "之后画的内容的不透明度 0~1（再乘上图层自己的不透明度）。", "fun(a: number)" },
    { "draw", "g.blend(mode)", "混合模式：\"normal\" / \"add\"（发光叠加）/ \"screen\" / \"multiply\"。", "fun(mode: string)" },
    { "draw", "g.clip(x, y, w, h) / g.unclip()", "只在这个矩形里画（可以嵌套）。", "fun(...)" },
    { "draw", "g.w / g.h", "组件框的宽和高（总控脚本：整张画布）。", "number" },
    /* ---- video ---- */
    { "video", "uw.video.play() / pause() / toggle()", "播放 / 暂停 / 切换。", "fun()" },
    { "video", "uw.video.jump(clip, opts)", "跳到某个片段的开头。clip = 片段号（1 开始）或视频文件名。opts.fade = 淡出淡入秒数；opts.hold = true 到了之后一直循环这一段；opts.after = 片段号：这一段播完后转去循环那一段（opts.after = true：循环这一段）。返回片段号。", "fun(clip: integer|string, opts?: {fade?: number, hold?: boolean, after?: integer|string|boolean}): integer" },
    { "video", "uw.video.hold(clip)", "停留：无缝地反复播放这一段（省略 clip = 当前片段），直到 release / jump / seek。停留期间附加轨道（V2.. / A2..）暂停。", "fun(clip?: integer|string): integer" },
    { "video", "uw.video.release()", "结束停留，从当前位置继续按播放列表播放。", "fun()" },
    { "video", "uw.video.seek(seconds) / next() / prev()", "跳到时间轴上的某一秒 / 下一段 / 上一段。", "fun(...)" },
    { "video", "uw.video.volume(v) / mute(on)", "音量 0~2，静音。", "fun(...)" },
    { "video", "uw.video.time / duration / clip / clips / playing / loops / hold", "只读的播放状态：时间轴时间、总时长、当前片段号、片段数、是否在播、循环次数、停留的片段号（0 = 没有）。", "number|boolean" },
    { "video", "uw.video.clip_name(n)", "片段的视频文件名。", "fun(n?: integer): string" },
    /* ---- layers ---- */
    { "layer", "uw.layer(name)", "按图层名称或 ID 找到项目里的图层，返回一个可以读写的对象（找不到返回 nil）。可读写：x y w h scale rotation opacity visible text color；只读：id name wall。修改只影响这次播放，不会改动保存的文件。", "fun(name: string): UwLayer|nil" },
    { "layer", "layer:show() / hide() / toggle()", "显示 / 隐藏图层。", "fun(self: UwLayer)" },
    { "layer", "layer:animate(props, seconds, ease, done)", "把图层的数值属性在若干秒内变到目标值，例如 L:animate({ y = 300, opacity = 1 }, 0.6, \"back\")。", "fun(self: UwLayer, props: table, seconds?: number, ease?: string, done?: function)" },
    { "layer", "uw.layers(region)", "某个区域（\"left\" \"center\" \"right\" \"bar_left\" \"bar_right\"）的全部图层，省略 = 全部。", "fun(region?: string): UwLayer[]" },
    { "layer", "uw.region(name)", "区域在画布上的位置 {x, y, w, h}（画布像素）。", "fun(name: string): {x: number, y: number, w: number, h: number}|nil" },
    { "layer", "uw.canvas", "画布大小 {w, h}。", "{w: number, h: number}" },
    /* ---- time & animation ---- */
    { "time", "uw.time / uw.dt / uw.frame", "连续时钟（秒，视频循环时不会跳回 0）/ 本帧间隔 / 帧号。", "number" },
    { "time", "uw.after(seconds, fn)", "若干秒后调用一次，返回句柄（句柄:cancel() 取消）。", "fun(seconds: number, fn: function): UwHandle" },
    { "time", "uw.every(seconds, fn)", "每隔若干秒调用一次。", "fun(seconds: number, fn: function): UwHandle" },
    { "time", "uw.tween(obj, props, seconds, ease, done)", "把表（或图层）里的数值平滑地变到目标值。ease：linear in out in_out back elastic bounce，或自己的函数。", "fun(obj: table, props: table, seconds?: number, ease?: string|function, done?: function): UwHandle" },
    { "time", "uw.run(fn) / uw.wait(seconds) / uw.wait_event(name)", "像写剧本一样按顺序写流程：uw.run(function() 做A; uw.wait(2); 做B end)。wait 只暂停这个流程，不会卡住画面。", "fun(...)" },
    { "time", "uw.ease.out(t) ……", "缓动函数（输入 0~1，输出 0~1）。", "table<string, fun(t: number): number>" },
    { "time", "uw.clock()", "电脑的当前时间 {year, month, day, hour, min, sec, ms, wday}（wday 1 = 星期一）。", "fun(): table" },
    /* ---- events & data ---- */
    { "event", "uw.emit(name, data)", "发出事件（下一帧送到所有脚本的 on_event 和 uw.on）。用于组件之间配合。", "fun(name: string, data?: any)" },
    { "event", "uw.on(name, fn)", "订阅事件，返回句柄。name = \"video\" 时收到视频切换事件。", "fun(name: string, fn: function): UwHandle" },
    { "event", "uw.on(\"touch\", fn)", "每次有手指按下（不论落在哪个组件上）都会调用 fn(e)，e.x / e.y 是画布坐标、e.id 是手指编号。总控脚本用它判断有没有人在操作（例如无人操作 60 秒后回到待机）。", "fun(name: \"touch\", fn: fun(e: {x: number, y: number, id: integer})): UwHandle" },
    { "event", "uw.remote.button{ id, label, group }", "在手机遥控页面上加一个按钮；点击后所有脚本收到 on_event(id)。", "fun(t: {id: string, label?: string, group?: string})" },
    { "event", "uw.state", "所有脚本共享的表（例如总控脚本记录当前章节，组件读取）。", "table" },
    { "event", "uw.store.get(key, default) / uw.store.set(key, value)", "保存在这台电脑上的小数据（重启后还在），例如游戏最高分。每个值最多 64 KB。", "fun(...)" },
    { "event", "uw.sound(name, volume)", "播放一段声音素材（项目里音频素材的文件名）。", "fun(name: string, volume?: number)" },
    /* ---- misc ---- */
    { "misc", "print(...) / uw.log(...) / uw.warn(...)", "输出到「互动」分页的控制台。", "fun(...)" },
    { "misc", "require(name)", "加载项目里的另一个脚本作为模块（它 return 的值）。", "fun(name: string): any" },
    { "misc", "uw.clamp(x, a, b) / uw.lerp(a, b, t) / uw.dist(x1, y1, x2, y2)", "常用数学。", "fun(...): number" },
    { "misc", "uw.rgba(r, g, b, a) / uw.hsv(h, s, v, a)", "组合颜色字符串（r g b a、s v 为 0~1，h 为 0~360 度）。", "fun(...): string" },
    { "misc", "uw.image_size(name) / uw.text_width(s, size, font, weight)", "图片尺寸 / 文字宽度。", "fun(...): number, number" },
    { "misc", "uw.api / uw.version", "接口版本（1）/ 软件版本。", "integer|string" },
    { "misc", "可用的 Lua 标准库", "string table math utf8 coroutine 以及 pairs ipairs type tostring tonumber select pcall error assert setmetatable 等。没有 io os package debug load loadfile dofile：脚本不能读写文件、不能联网、不能运行程序。", "" },
};

int interact_api_count(void) { return (int)UW_ARRAY_COUNT(k_api); }
const IxApiDoc *interact_api_get(int i) { return i >= 0 && i < (int)UW_ARRAY_COUNT(k_api) ? &k_api[i] : NULL; }

static const char *topic_title(const char *t) {
    if (!strcmp(t, "lifecycle")) return "回调与内置变量";
    if (!strcmp(t, "param")) return "组件信息与参数";
    if (!strcmp(t, "draw")) return "绘图 (g)";
    if (!strcmp(t, "video")) return "视频控制 (uw.video)";
    if (!strcmp(t, "layer")) return "图层与区域";
    if (!strcmp(t, "time")) return "时间、动画与流程";
    if (!strcmp(t, "event")) return "事件、遥控与数据";
    return "其他";
}

char *interact_api_markdown(void) {
    UwStr s = { 0 };
    uw_str_append(&s, "# 互动脚本接口参考\n\n");
    uw_str_appendf(&s, "> 由程序自动生成（`UltraWallCli.exe --script-api-doc`），接口版本 %d。用法和示例见「互动内容」一章。\n\n", UW_SCRIPT_API_VERSION);
    const char *topic = "";
    for (int i = 0; i < interact_api_count(); i++) {
        const IxApiDoc *d = &k_api[i];
        if (strcmp(topic, d->topic)) {
            topic = d->topic;
            uw_str_appendf(&s, "\n## %s\n\n| 接口 | 说明 |\n|---|---|\n", topic_title(topic));
        }
        uw_str_append(&s, "| `");
        for (const char *p = d->sig; *p; p++) { if (*p == '|') uw_str_append(&s, "\\|"); else uw_str_appendn(&s, p, 1); }
        uw_str_append(&s, "` | ");
        for (const char *p = d->desc; *p; p++) { if (*p == '|') uw_str_append(&s, "\\|"); else if (*p == '\n') uw_str_append(&s, " "); else uw_str_appendn(&s, p, 1); }
        uw_str_append(&s, " |\n");
    }
    return s.ptr;
}

char *interact_api_luadecl(void) {
    UwStr s = { 0 };
    uw_str_append(&s,
        "---@meta\n"
        "-- UltraWall Studio interactive script API (uw.d.lua) - type declarations for editors with Lua language support\n"
        "-- (VS Code + sumneko Lua). Generated by UltraWallCli.exe --script-api-doc --decl. Do not edit.\n\n"
        "---@alias UwColor string|integer|number[]\n"
        "---@class UwHandle\n---@field cancel fun(self: UwHandle)\n\n"
        "---@class UwPointer\n---@field phase string\n---@field id integer\n---@field x number\n---@field y number\n---@field cx number\n---@field cy number\n\n"
        "---@class UwLayer\n---@field x number\n---@field y number\n---@field w number\n---@field h number\n---@field scale number\n---@field rotation number\n"
        "---@field opacity number\n---@field visible boolean\n---@field text string\n---@field color string\n---@field id string\n---@field name string\n---@field wall string\n"
        "---@field show fun(self: UwLayer)\n---@field hide fun(self: UwLayer)\n---@field toggle fun(self: UwLayer)\n"
        "---@field animate fun(self: UwLayer, props: table, seconds?: number, ease?: string, done?: function): UwHandle\n\n"
        "---@class UwGraphics\n---@field w number\n---@field h number\n");
    static const char *gfuncs[][2] = {
        { "rect", "fun(x: number, y: number, w: number, h: number, color?: UwColor, radius?: number)" },
        { "border", "fun(x: number, y: number, w: number, h: number, color?: UwColor, width?: number, radius?: number)" },
        { "circle", "fun(x: number, y: number, r: number, color?: UwColor)" },
        { "ring", "fun(x: number, y: number, r: number, color?: UwColor, width?: number)" },
        { "line", "fun(x1: number, y1: number, x2: number, y2: number, color?: UwColor, width?: number)" },
        { "gradient", "fun(x: number, y: number, w: number, h: number, c1: UwColor, c2: UwColor, dir?: string, radius?: number)" },
        { "glow", "fun(x: number, y: number, w: number, h: number, color?: UwColor, blur?: number, radius?: number)" },
        { "image", "fun(name: string, x: number, y: number, w?: number, h?: number, alpha?: number, fit?: string, radius?: number)" },
        { "text", "fun(s: any, x: number, y: number, opts?: table|number, color?: UwColor, align?: string)" },
        { "measure", "fun(s: any, opts?: table|number): number, number" },
        { "push", "fun()" }, { "pop", "fun()" }, { "translate", "fun(x: number, y: number)" }, { "rotate", "fun(deg: number)" },
        { "scale", "fun(sx: number, sy?: number)" }, { "alpha", "fun(a: number)" }, { "blend", "fun(mode: string)" },
        { "clip", "fun(x: number, y: number, w: number, h: number)" }, { "unclip", "fun()" },
    };
    for (size_t i = 0; i < UW_ARRAY_COUNT(gfuncs); i++) uw_str_appendf(&s, "---@field %s %s\n", gfuncs[i][0], gfuncs[i][1]);
    uw_str_append(&s,
        "\n---@class UwVideo\n---@field time number\n---@field duration number\n---@field clip integer\n---@field clips integer\n"
        "---@field playing boolean\n---@field loops integer\n---@field hold integer\n"
        "---@field play fun()\n---@field pause fun()\n---@field toggle fun()\n---@field seek fun(seconds: number)\n---@field next fun()\n---@field prev fun()\n"
        "---@field jump fun(clip: integer|string, opts?: {fade?: number, hold?: boolean, after?: integer|string|boolean}): integer\n"
        "---@field hold fun(clip?: integer|string): integer\n---@field release fun()\n---@field volume fun(v: number)\n---@field mute fun(on?: boolean)\n"
        "---@field clip_name fun(n?: integer): string\n\n"
        "---@class uw\n---@field api integer\n---@field version string\n---@field time number\n---@field dt number\n---@field frame integer\n"
        "---@field canvas {w: number, h: number}\n---@field state table\n---@field video UwVideo\n---@field ease table<string, fun(t: number): number>\n"
        "---@field store {get: fun(key: string, default?: any): any, set: fun(key: string, value: any)}\n"
        "---@field remote {button: fun(t: {id: string, label?: string, group?: string})}\n"
        "uw = {}\n\n"
        "---@param t {name?: string, description?: string, kind?: string, size?: number[]}\nfunction uw.meta(t) end\n"
        "---@param t {name: string, type?: string, default?: any, label?: string, min?: number, max?: number, step?: number, options?: string[], hint?: string}\n---@return any\nfunction uw.param(t) end\n"
        "---@param name string\n---@return UwLayer|nil\nfunction uw.layer(name) end\n"
        "---@param region? string\n---@return UwLayer[]\nfunction uw.layers(region) end\n"
        "---@param name string\n---@return {x: number, y: number, w: number, h: number}|nil\nfunction uw.region(name) end\n"
        "---@param seconds number\n---@param fn function\n---@return UwHandle\nfunction uw.after(seconds, fn) end\n"
        "---@param seconds number\n---@param fn function\n---@return UwHandle\nfunction uw.every(seconds, fn) end\n"
        "---@param obj table\n---@param props table\n---@param seconds? number\n---@param ease? string|function\n---@param done? function\n---@return UwHandle\nfunction uw.tween(obj, props, seconds, ease, done) end\n"
        "---@param fn function\nfunction uw.run(fn, ...) end\n---@param seconds number\nfunction uw.wait(seconds) end\n---@param name string\n---@return any\nfunction uw.wait_event(name) end\n"
        "---@param name string\n---@param data? any\nfunction uw.emit(name, data) end\n---@param name string\n---@param fn function\n---@return UwHandle\nfunction uw.on(name, fn) end\n"
        "---@param name string\n---@param volume? number\nfunction uw.sound(name, volume) end\n"
        "---@return {year: integer, month: integer, day: integer, hour: integer, min: integer, sec: integer, ms: integer, wday: integer}\nfunction uw.clock() end\n"
        "---@return number, number\nfunction uw.image_size(name) end\n---@return number\nfunction uw.text_width(s, size, font, weight) end\n"
        "---@return number\nfunction uw.clamp(x, a, b) end\n---@return number\nfunction uw.lerp(a, b, t) end\n---@return number\nfunction uw.dist(x1, y1, x2, y2) end\n"
        "---@return string\nfunction uw.rgba(r, g, b, a) end\n---@return string\nfunction uw.hsv(h, s, v, a) end\n"
        "function uw.log(...) end\nfunction uw.warn(...) end\n\n"
        "---@class UwSelf\n---@field id string\n---@field name string\n---@field wall string\n---@field w number\n---@field h number\n---@field director boolean\n"
        "---@type UwSelf\nself = {}\n---@type table<string, any>\nP = {}\n");
    return s.ptr;
}

/* Self-contained guide for an external chat AI: rules, the API table, an example and a checklist. */
char *interact_ai_guide(void) {
    UwStr s = { 0 };
    uw_str_append(&s,
        "# UltraWall 互动脚本编程指南（请 AI 阅读）\n\n"
        "你要为 **UltraWall Studio** 编写一个互动脚本。脚本语言是 **Lua 5.4**，运行在沙箱里。请严格遵守本指南，最后只输出一个完整的 Lua 文件。\n\n"
        "## 1. 场景\n\n"
        "- 画布是三面墙投影拼成的超宽画面（常见 7680×1080）：左墙、中墙、右墙；中墙视频两侧还有「左侧区域」「右侧区域」。\n"
        "- 中墙播放视频（播放列表里的若干片段），两侧墙和两侧区域放图文、动效和互动内容。\n"
        "- 观众站在 2~5 米外，用触摸屏 / 雷达互动（多点触摸，和鼠标点击一样）或手机扫码遥控来操作。\n\n"
        "## 2. 两种脚本\n\n"
        "1. **互动组件**（`kind = \"component\"`）：放在某个区域里的一个矩形框。它用 `draw(g)` 画自己，收到落在框里的触摸（`on_pointer` / `on_tap`）。"
        "坐标以框的左上角为原点，单位是画布像素；框的大小是 `self.w × self.h`（等于 `g.w × g.h`），用户可以在编辑器里拖动、缩放这个框，所以不要假设固定尺寸。\n"
        "2. **总控脚本**（`kind = \"director\"`）：负责整个项目的流程，例如「待机时循环第 1 段 → 有人触摸就播放第 2 段 → 播完回到待机」。"
        "它没有自己的框；`draw(g)` 画在整张画布的最上层；收到没有落在任何组件上的触摸（画布坐标）。\n\n"
        "## 3. 必须遵守的规则\n\n"
        "- 文件开头写 `uw.meta{ name = \"中文名称\", description = \"一句话说明\", kind = \"component\" }`。\n"
        "- 颜色、数量、文字、速度等可调的东西都用 `uw.param{ name = ..., type = ..., default = ..., label = \"中文标签\" }` 声明，代码里用 `P.名字` 读取，不要写死。\n"
        "- 只使用下面「接口速查」里的接口，以及 Lua 标准库 `string` `table` `math` `utf8` `coroutine`。**没有** `io` `os` `debug` `load` `dofile`：不能读写文件、不能联网、不能运行程序。\n"
        "- 每次回调都有时间限制（约 60 毫秒）和内存上限（64 MB）。不要写死循环和忙等；粒子、波纹等用数组保存并限制数量（例如最多 300 个），用完就删除。\n"
        "- 时间用 `uw.time`（连续时钟，视频循环时不会跳回 0）和 `update(dt)` 的 `dt`。延时和流程用 `uw.after` `uw.every` `uw.tween` `uw.run` + `uw.wait`。\n"
        "- 颜色写成 `\"#RRGGBB\"` 或 `\"#RRGGBBAA\"`（最后两位是不透明度）。\n"
        "- 文字默认字体 `\"Noto Sans SC\"`。字号单位是画布像素：墙高约 1080，标题 80~140，正文 36~56，说明文字不小于 28。\n"
        "- 观众离得远：可点击的按钮至少 160×160 像素；触摸后要立刻有看得见的反馈（发光、放大、涟漪）。\n"
        "- 没有人互动时也要有缓慢的待机动画，让观众知道「这里可以触摸」。\n"
        "- 片段号从 1 开始；`uw.video.jump(2, { fade = 0.6 })` 跳到第 2 段。\n"
        "- 画面要高级、克制：深色背景上用 1~2 种主色，大量留白，动画用缓动（`uw.ease.out`），不要闪烁和刺眼的纯色块。\n\n"
        "## 4. 接口速查\n\n");
    char *api = interact_api_markdown();
    /* drop the generated title + note (first two paragraphs) */
    const char *body = api ? strstr(api, "\n## ") : NULL;
    if (body) {
        for (const char *p = body + 1; *p; p++) {
            if (p[0] == '#' && p[1] == '#' && p[2] == ' ' && (p == body + 1 || p[-1] == '\n')) { uw_str_append(&s, "###"); p += 1; continue; }
            uw_str_appendn(&s, p, 1);
        }
    }
    uw_free(api);
    uw_str_append(&s,
        "\n## 5. 完整示例：触摸亮星\n\n"
        "```lua\n"
        "uw.meta{ name = \"触摸亮星\", description = \"手指划过的地方留下会慢慢熄灭的星光。\", kind = \"component\" }\n\n"
        "uw.param{ name = \"color\", type = \"color\", default = \"#7DD3FC\", label = \"星光颜色\" }\n"
        "uw.param{ name = \"size\", type = \"number\", default = 26, min = 8, max = 80, step = 1, label = \"星星大小\" }\n"
        "uw.param{ name = \"life\", type = \"number\", default = 2.0, min = 0.5, max = 6, step = 0.1, label = \"持续秒数\" }\n\n"
        "local stars = {}\n\n"
        "local function add(x, y)\n"
        "    stars[#stars + 1] = { x = x, y = y, t = uw.time, s = P.size * (0.6 + math.random() * 0.8) }\n"
        "    if #stars > 300 then table.remove(stars, 1) end\n"
        "end\n\n"
        "function init()\n"
        "    -- 没人时每隔几秒自己亮一颗，提示可以触摸\n"
        "    uw.every(2.5, function() add(math.random() * self.w, math.random() * self.h) end)\n"
        "end\n\n"
        "function on_pointer(e)\n"
        "    if e.phase == \"down\" or e.phase == \"move\" then add(e.x, e.y) end\n"
        "end\n\n"
        "function draw(g)\n"
        "    g.blend(\"add\")\n"
        "    for i = #stars, 1, -1 do\n"
        "        local st = stars[i]\n"
        "        local k = (uw.time - st.t) / P.life\n"
        "        if k >= 1 then\n"
        "            table.remove(stars, i)\n"
        "        else\n"
        "            g.alpha(1 - uw.ease.in_out(k))\n"
        "            g.glow(st.x - st.s, st.y - st.s, st.s * 2, st.s * 2, P.color, st.s, st.s)\n"
        "            g.circle(st.x, st.y, st.s * 0.25, \"#FFFFFF\")\n"
        "        end\n"
        "    end\n"
        "    g.alpha(1)\n"
        "    g.blend(\"normal\")\n"
        "end\n"
        "```\n\n"
        "## 6. 总控脚本的典型写法\n\n"
        "```lua\n"
        "uw.meta{ name = \"待机唤醒\", description = \"待机循环第 1 段；有人触摸就播放第 2 段，播完回到待机。\", kind = \"director\" }\n"
        "uw.param{ name = \"idle\", type = \"number\", default = 1, min = 1, max = 20, step = 1, label = \"待机片段号\" }\n"
        "uw.param{ name = \"show\", type = \"number\", default = 2, min = 1, max = 20, step = 1, label = \"正片片段号\" }\n\n"
        "local busy = false\n"
        "function init() uw.video.jump(P.idle, { hold = true }) end\n"
        "function on_tap(e)\n"
        "    if busy then return end\n"
        "    busy = true\n"
        "    uw.video.jump(P.show, { fade = 0.5, after = P.idle })   -- 播完自动回到待机片段并循环\n"
        "end\n"
        "function on_video(e)\n"
        "    if e.type == \"clip\" and e.clip == P.idle then busy = false end\n"
        "end\n"
        "```\n\n"
        "## 7. 交付前自检\n\n"
        "- 开头有 `uw.meta`，`kind` 正确；所有可调的值都用 `uw.param` 声明。\n"
        "- `draw(g)` 只负责画；数组有上限；没有死循环。\n"
        "- 没有使用 `io` `os` `load` 等不存在的东西。\n"
        "- 没人触摸时画面也在缓慢变化；触摸后立刻有反馈。\n"
        "- 用户会在 UltraWall 里点「粘贴为新脚本」导入你的代码，再用「互动预览」试用；命令行可用 `UltraWallCli.exe --script-check 文件.lua` 检查语法。\n\n"
        "## 8. 输出格式\n\n"
        "只输出**一个完整的 Lua 文件**，放在一个 ```lua 代码块里；不要省略任何部分，不要分成多个文件。代码注释用中文。\n");
    return s.ptr;
}
