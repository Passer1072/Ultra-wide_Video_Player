-- 图片轮播：几张图片自动轮换，观众可以左右滑动或点一下切换。切换方式有淡入淡出、滑动、缓慢推近三种。
uw.meta{
    name = "图片轮播",
    description = "几张图片自动轮换；左右滑动或轻点切换，操作后暂停一会儿再继续自动播放。",
    kind = "component",
    size = { 1200, 800 },
}

uw.param{ name = "image1", type = "image", default = "lib:backgrounds/bg_fluid_ocean.jpg", label = "图片 1" }
uw.param{ name = "image2", type = "image", default = "lib:backgrounds/bg_bokeh_blue.jpg", label = "图片 2" }
uw.param{ name = "image3", type = "image", default = "lib:backgrounds/bg_ink_mountain.jpg", label = "图片 3" }
uw.param{ name = "image4", type = "image", default = "", label = "图片 4" }
uw.param{ name = "image5", type = "image", default = "", label = "图片 5" }
uw.param{ name = "image6", type = "image", default = "", label = "图片 6" }
uw.param{ name = "interval", type = "number", default = 5, min = 1.5, max = 30, step = 0.5, label = "每张停留秒数" }
uw.param{ name = "transition", type = "choice", default = "淡入淡出", options = { "淡入淡出", "滑动", "缓慢推近" }, label = "切换方式" }
uw.param{ name = "fit", type = "choice", default = "铺满", options = { "铺满", "完整显示" }, label = "图片适应" }
uw.param{ name = "radius", type = "number", default = 24, min = 0, max = 200, step = 2, label = "圆角", hint = "缓慢推近时四角为直角" }
uw.param{ name = "dots", type = "bool", default = true, label = "显示页码圆点" }
uw.param{ name = "color", type = "color", default = "#FFFFFF", label = "圆点颜色" }

local imgs = {}
local cur, prev = 1, 1
local t_switch = -100        -- 上一次切换的时间
local dir = 1                -- 滑动方向
local resume_at = 0          -- 有人操作后，到这个时间再继续自动播放
local down = nil             -- { x, y, t, id }
local DUR = 0.9

function init()
    imgs = {}
    for i = 1, 6 do
        local v = P["image" .. i]
        if v and v ~= "" then imgs[#imgs + 1] = v end
    end
    t_switch = uw.time - DUR
end

local function go(delta)
    if #imgs < 2 then return end
    prev = cur
    cur = (cur - 1 + delta) % #imgs + 1
    dir = delta >= 0 and 1 or -1
    t_switch = uw.time
end

function on_pointer(e)
    if e.phase == "down" then
        down = { x = e.x, y = e.y, t = uw.time, id = e.id }
    elseif e.phase == "up" and down and e.id == down.id then
        local dx = e.x - down.x
        if math.abs(dx) > math.max(60, (self.w or 1200) * 0.06) then go(dx < 0 and 1 or -1)
        elseif uw.time - down.t < 0.6 then go(1) end
        resume_at = uw.time + 10
        down = nil
    end
end

function update(dt)
    if #imgs > 1 and uw.time >= resume_at and uw.time - t_switch > P.interval + DUR then go(1) end
end

local function draw_img(g, name, x, y, w, h, alpha, zoom)
    local fit = P.fit == "完整显示" and "contain" or "cover"
    local z = zoom or 1
    if z <= 1.0001 then g.image(name, x, y, w, h, alpha, fit, P.radius) return end
    local zw, zh = w * z, h * z                     -- 推近时画得比框大，由裁剪框住（四角为直角）
    g.image(name, x - (zw - w) / 2, y - (zh - h) / 2, zw, zh, alpha, fit, 0)
end

function draw(g)
    local w, h = self.w or 1200, self.h or 800
    local r = P.radius
    g.rect(0, 0, w, h, "#0B1220", r)
    if #imgs == 0 then
        g.text("在参数里选择图片", w / 2, h / 2, { size = math.min(48, h * 0.08), color = "#FFFFFF88", align = "center", valign = "middle" })
        return
    end
    local k = uw.clamp((uw.time - t_switch) / DUR, 0, 1)
    local e = uw.ease.in_out(k)
    g.clip(0, 0, w, h)
    if P.transition == "滑动" and k < 1 then
        draw_img(g, imgs[prev], -dir * w * e, 0, w, h, 1)
        draw_img(g, imgs[cur], dir * w * (1 - e), 0, w, h, 1)
    else
        -- 缓慢推近：每张图在停留期间放大 6%
        local function zoom(t0)
            if P.transition ~= "缓慢推近" then return 1 end
            return 1 + 0.06 * uw.clamp((uw.time - t0) / (P.interval + DUR * 2), 0, 1)
        end
        if k < 1 then draw_img(g, imgs[prev], 0, 0, w, h, 1, zoom(t_switch - P.interval - DUR)) end
        draw_img(g, imgs[cur], 0, 0, w, h, e, zoom(t_switch))
    end
    g.unclip()
    -- 页码圆点
    if P.dots and #imgs > 1 then
        local d = math.max(10, math.min(18, h * 0.018))
        local gap = d * 1.4
        local total = (#imgs - 1) * (d + gap) + d * 3
        local x = w / 2 - total / 2
        local y = h - d * 3
        g.rect(x - d, y - d, total + d * 2, d * 2.6, "#00000055", d * 1.3)
        for i = 1, #imgs do
            local on = i == cur
            local dw = on and d * 3 or d
            g.rect(x, y - d / 2 + d * 0.3, dw, d, on and P.color or (P.color:sub(1, 7) .. "66"), d / 2)
            x = x + dw + gap
        end
    end
end
