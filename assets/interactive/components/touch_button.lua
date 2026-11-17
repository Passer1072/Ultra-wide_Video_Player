-- 触摸按钮：一个大号按钮，点一下就执行在参数里选好的动作——跳到某段视频、下一段、播放/暂停、发出事件、显示/隐藏图层。
-- 不用写代码；也会出现在手机遥控页面上。
uw.meta{
    name = "触摸按钮",
    description = "大号触摸按钮：点一下跳到某段视频、下一段、暂停、发事件或显示/隐藏图层，在参数里选择即可。",
    kind = "component",
    size = { 420, 420 },
}

uw.param{ name = "label", type = "text", default = "点击观看", label = "按钮文字" }
uw.param{ name = "sub", type = "text", default = "TOUCH TO PLAY", label = "小字" }
uw.param{ name = "action", type = "choice", default = "跳到片段", label = "点击后",
          options = { "跳到片段", "下一段", "播放/暂停", "发出事件", "显示/隐藏图层" } }
uw.param{ name = "clip", type = "number", default = 2, min = 1, max = 50, step = 1, label = "片段号" }
uw.param{ name = "loop", type = "bool", default = false, label = "跳过去后循环这一段" }
uw.param{ name = "back", type = "number", default = 0, min = 0, max = 50, step = 1, label = "播完回到片段", hint = "0 = 播完后按播放列表继续" }
uw.param{ name = "fade", type = "number", default = 0.5, min = 0, max = 3, step = 0.1, label = "淡出淡入秒数" }
uw.param{ name = "event", type = "text", default = "button", label = "事件名" }
uw.param{ name = "layer", type = "layer", default = "", label = "要显示/隐藏的图层" }
uw.param{ name = "shape", type = "choice", default = "圆形", options = { "圆形", "圆角矩形" }, label = "形状" }
uw.param{ name = "icon", type = "choice", default = "播放", options = { "播放", "箭头", "无" }, label = "图标" }
uw.param{ name = "color", type = "color", default = "#38BDF8", label = "主色" }
uw.param{ name = "remote", type = "bool", default = true, label = "手机遥控上也显示" }

-- 颜色加不透明度："#RRGGBB" + 0..1
local function A(hex, a) return tostring(hex):sub(1, 7) .. string.format("%02X", math.floor(uw.clamp(a, 0, 1) * 255 + 0.5)) end

local press = 0            -- 按下的动画 0..1
local pressed = false
local flash = -10          -- 上次触发的时间
local hover_id = nil

local function geom()
    local w, h = self.w or 420, self.h or 420
    if P.shape == "圆形" then
        local r = math.min(w, h) * 0.40
        return { cx = w / 2, cy = h / 2, r = r, x = w / 2 - r, y = h / 2 - r, w = r * 2, h = r * 2, rad = r }
    end
    local bw, bh = w * 0.86, math.min(h * 0.62, w * 0.5)
    return { cx = w / 2, cy = h / 2, x = (w - bw) / 2, y = (h - bh) / 2, w = bw, h = bh, rad = math.min(bh * 0.28, 48) }
end

local function inside(x, y)
    local b = geom()
    if P.shape == "圆形" then return uw.dist(x, y, b.cx, b.cy) <= b.r * 1.08 end
    return x >= b.x - 10 and x <= b.x + b.w + 10 and y >= b.y - 10 and y <= b.y + b.h + 10
end

local function fire()
    flash = uw.time
    local a = P.action
    if a == "跳到片段" then
        local back = math.floor(P.back)
        uw.video.jump(math.floor(P.clip), { fade = P.fade, hold = P.loop, after = (not P.loop and back > 0) and back or nil })
    elseif a == "下一段" then
        uw.video.next()
    elseif a == "播放/暂停" then
        uw.video.toggle()
    elseif a == "发出事件" then
        uw.emit(P.event, { from = self.id })
    elseif a == "显示/隐藏图层" then
        local L = uw.layer(P.layer)
        if L then L:toggle() else uw.warn("找不到图层：" .. tostring(P.layer)) end
    end
end

function init()
    if P.remote and P.label ~= "" then
        uw.remote.button{ id = "btn_" .. tostring(self.id), label = P.label, group = "按钮" }
    end
end

function on_event(name)
    if name == "btn_" .. tostring(self.id) then fire() end
end

function on_pointer(e)
    if e.phase == "down" and inside(e.x, e.y) then
        pressed, hover_id = true, e.id
    elseif (e.phase == "up" or e.phase == "cancel") and e.id == hover_id then
        if pressed and e.phase == "up" and inside(e.x, e.y) then fire() end
        pressed, hover_id = false, nil
    end
end

function update(dt)
    local target = pressed and 1 or 0
    press = press + (target - press) * math.min(1, dt * 18)
end

local function active()
    return P.action == "跳到片段" and uw.video.clip == math.floor(P.clip)
end

local function draw_icon(g, cx, cy, s, col)
    if P.icon == "播放" then
        local x0, y0 = cx - s * 0.32, cy - s * 0.42
        g.line(x0, y0, x0, cy + s * 0.42, col, s * 0.12)
        g.line(x0, y0, cx + s * 0.42, cy, col, s * 0.12)
        g.line(x0, cy + s * 0.42, cx + s * 0.42, cy, col, s * 0.12)
    elseif P.icon == "箭头" then
        g.line(cx - s * 0.18, cy - s * 0.4, cx + s * 0.22, cy, col, s * 0.12)
        g.line(cx - s * 0.18, cy + s * 0.4, cx + s * 0.22, cy, col, s * 0.12)
    end
end

function draw(g)
    local b = geom()
    local t = uw.time
    local k = 1 - 0.06 * press
    local since = t - flash
    g.push()
    g.translate(b.cx, b.cy)
    g.scale(k, k)
    g.translate(-b.cx, -b.cy)
    -- 呼吸的光环：提示可以点
    for i = 0, 1 do
        local u = ((t * 0.42 + i * 0.5) % 1)
        g.alpha((1 - u) * 0.45)
        if P.shape == "圆形" then
            g.ring(b.cx, b.cy, b.r * (1 + u * 0.35), P.color, 3)
        else
            local e = u * 40
            g.border(b.x - e, b.y - e, b.w + e * 2, b.h + e * 2, P.color, 3, b.rad + e)
        end
    end
    g.alpha(1)
    -- 底与发光
    g.glow(b.x, b.y, b.w, b.h, A(P.color, active() and 0.67 or 0.4), 60, b.rad)
    g.gradient(b.x, b.y, b.w, b.h, "#0F172AEE", "#020617F2", "v", b.rad)
    g.border(b.x, b.y, b.w, b.h, P.color, active() and 5 or 3, b.rad)
    -- 触发后的闪光
    if since < 0.6 then
        local u = since / 0.6
        g.alpha(1 - u)
        g.blend("add")
        g.rect(b.x, b.y, b.w, b.h, A(P.color, 0.33), b.rad)
        if P.shape == "圆形" then g.ring(b.cx, b.cy, b.r * (1 + u * 0.6), P.color, 6 * (1 - u) + 1) end
        g.blend("normal")
        g.alpha(1)
    end
    -- 图标与文字
    local s = math.min(b.w, b.h)
    local has_icon = P.icon ~= "无"
    local ty = b.cy
    if has_icon then
        draw_icon(g, b.cx, b.cy - s * 0.12, s * 0.26, "#FFFFFF")
        ty = b.cy + s * 0.2
    end
    local fs = math.max(24, math.min(s * 0.13, 64))
    if P.label ~= "" then
        g.text(P.label, b.cx, ty, { size = fs, color = "#FFFFFF", align = "center", valign = "middle", weight = 700 })
    end
    if P.sub ~= "" then
        g.text(P.sub, b.cx, ty + fs * 0.95, { size = fs * 0.42, color = P.color, align = "center", valign = "middle",
                                             font = "Inter", weight = 600, spacing = fs * 0.06 })
    end
    g.pop()
end
