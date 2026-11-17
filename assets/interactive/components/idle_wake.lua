-- 总控脚本「待机唤醒」：没人时循环播放待机片段，并在中墙上提示「触摸屏幕」；
-- 有人触摸就淡入正片，正片播完自动回到待机；正片播放中如果长时间没人操作，也会回到待机。
-- 手机遥控页面上会出现「开始播放」「回到待机」两个按钮。
uw.meta{
    name = "待机唤醒",
    description = "待机时循环一段视频并提示触摸；有人触摸就播放正片，播完或无人操作超时后自动回到待机。",
    kind = "director",
}

uw.param{ name = "idle", type = "number", default = 1, min = 1, max = 50, step = 1, label = "待机片段号" }
uw.param{ name = "show", type = "number", default = 2, min = 1, max = 50, step = 1, label = "正片片段号" }
uw.param{ name = "timeout", type = "number", default = 90, min = 0, max = 1800, step = 5, label = "无人操作多少秒回到待机", hint = "0 = 正片播完才回到待机" }
uw.param{ name = "fade", type = "number", default = 0.8, min = 0, max = 3, step = 0.1, label = "淡出淡入秒数" }
uw.param{ name = "any", type = "bool", default = true, label = "触摸任何地方都能唤醒", hint = "关闭后只有点在没有互动组件的地方才唤醒" }
uw.param{ name = "hint_on", type = "bool", default = true, label = "待机时显示提示" }
uw.param{ name = "hint", type = "text", default = "触摸屏幕 · 开始体验", label = "提示文字" }
uw.param{ name = "color", type = "color", default = "#FFFFFF", label = "提示颜色" }

local state = "idle"
local last = 0
local hint_a = 0          -- 提示的不透明度（淡入淡出）

local function idle_clip() return math.floor(P.idle) end
local function show_clip() return math.floor(P.show) end

local function to_idle()
    state = "idle"
    uw.video.jump(idle_clip(), { fade = P.fade, hold = true })
end

local function wake()
    if state ~= "idle" then return end
    state = "show"
    last = uw.time
    uw.video.jump(show_clip(), { fade = P.fade, after = idle_clip() })      -- 播完自动回到待机片段并循环
    uw.emit("wake")
end

function init()
    uw.video.jump(idle_clip(), { hold = true })
    uw.on("touch", function(e)
        last = uw.time
        if P.any then wake() end
    end)
    uw.remote.button{ id = "wake", label = "开始播放", group = "流程" }
    uw.remote.button{ id = "idle", label = "回到待机", group = "流程" }
end

function on_tap(e) wake() end

function on_event(name)
    if name == "wake" and state == "idle" then wake()
    elseif name == "idle" then to_idle() end
end

function on_video(e)
    if e.type == "clip" and e.clip == idle_clip() then state = "idle" end
end

function update(dt)
    if state == "show" and P.timeout > 0 and uw.time - last > P.timeout then to_idle() end
    local target = (state == "idle" and P.hint_on and P.hint ~= "") and 1 or 0
    hint_a = hint_a + (target - hint_a) * math.min(1, dt * 3)
end

function draw(g)
    if hint_a < 0.01 then return end
    local r = uw.region("center")
    if not r then return end
    local size = math.max(36, math.min(r.h * 0.055, 72))
    local cx, y = r.x + r.w / 2, r.y + r.h * 0.84
    local pulse = 0.82 + 0.18 * math.sin(uw.time * 2.0)
    local tw = g.measure(P.hint, { size = size, weight = 600 })
    g.alpha(hint_a)
    g.glow(cx - tw / 2 - size * 1.6, y - size * 0.95, tw + size * 3.2, size * 1.9, "#00000088", size, size * 0.95)
    g.rect(cx - tw / 2 - size * 1.6, y - size * 0.95, tw + size * 3.2, size * 1.9, "#000000B0", size * 0.95)
    -- 手指提示：左侧一个呼吸的小圆环
    local u = (uw.time * 0.7) % 1
    local fx = cx - tw / 2 - size * 0.7
    g.alpha(hint_a * (1 - u))
    g.ring(fx, y, size * (0.2 + 0.4 * u), P.color, 2)
    g.alpha(hint_a)
    g.circle(fx, y, size * 0.16, P.color)
    g.alpha(hint_a * pulse)
    g.text(P.hint, cx + size * 0.25, y, { size = size, color = P.color, align = "center", valign = "middle", weight = 600, spacing = size * 0.05 })
    g.alpha(1)
end
