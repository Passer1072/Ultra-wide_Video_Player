-- 粒子跟随：手指划过的地方拖出一串发光粒子，慢慢飘散。没人触摸时，一颗光点自己缓缓游走，提示观众这里可以触摸。
uw.meta{
    name = "粒子跟随",
    description = "手指在区域里划动时拖出发光的粒子流；没人触摸时，一颗光点自己缓缓游走。",
    kind = "component",
}

uw.param{ name = "color1", type = "color", default = "#7DD3FC", label = "起始颜色" }
uw.param{ name = "color2", type = "color", default = "#A78BFA", label = "消散颜色" }
uw.param{ name = "amount", type = "number", default = 90, min = 10, max = 300, step = 5, label = "每秒粒子数" }
uw.param{ name = "size", type = "number", default = 22, min = 4, max = 80, step = 1, label = "粒子大小" }
uw.param{ name = "life", type = "number", default = 1.8, min = 0.3, max = 6, step = 0.1, label = "持续秒数" }
uw.param{ name = "drift", type = "choice", default = "上飘", options = { "上飘", "下落", "四散" }, label = "飘散方向" }
uw.param{ name = "idle", type = "bool", default = true, label = "没人时自动游走" }

local MAX = 700
local parts = {}
local fingers = {}            -- 手指编号 -> { x, y, acc }
local last_touch = -100
local c1, c2                  -- 解析后的颜色 {r, g, b}

local function rgb(hex)
    hex = tostring(hex or "#FFFFFF"):gsub("#", "")
    return {
        (tonumber(hex:sub(1, 2), 16) or 255) / 255,
        (tonumber(hex:sub(3, 4), 16) or 255) / 255,
        (tonumber(hex:sub(5, 6), 16) or 255) / 255,
    }
end

local function spawn(x, y, speed)
    if #parts >= MAX then table.remove(parts, 1) end
    local vx, vy
    local s = (speed or 1)
    if P.drift == "下落" then
        vx, vy = (math.random() - 0.5) * 70, 30 + math.random() * 90
    elseif P.drift == "四散" then
        local a = math.random() * math.pi * 2
        local v = 40 + math.random() * 120
        vx, vy = math.cos(a) * v, math.sin(a) * v
    else
        vx, vy = (math.random() - 0.5) * 70, -(30 + math.random() * 90)
    end
    parts[#parts + 1] = {
        x = x + (math.random() - 0.5) * P.size, y = y + (math.random() - 0.5) * P.size,
        vx = vx * s, vy = vy * s, t = uw.time, life = P.life * (0.6 + math.random() * 0.6),
        size = P.size * (0.5 + math.random()), phase = math.random() * 6.28,
    }
end

-- 沿着手指移动的路径均匀地撒粒子
local function emit_along(f, x, y, rate, dt)
    f.acc = (f.acc or 0) + rate * dt
    local n = math.floor(f.acc)
    f.acc = f.acc - n
    for i = 1, n do
        local k = i / n
        spawn(f.x + (x - f.x) * k, f.y + (y - f.y) * k)
    end
    f.x, f.y = x, y
end

function init()
    c1, c2 = rgb(P.color1), rgb(P.color2)
end

function on_pointer(e)
    if e.phase == "down" then
        fingers[e.id] = { x = e.x, y = e.y, acc = 0, nx = e.x, ny = e.y }
        for i = 1, 12 do spawn(e.x, e.y, 1.6) end          -- 按下的瞬间先爆开一小团
    elseif e.phase == "move" and fingers[e.id] then
        fingers[e.id].nx, fingers[e.id].ny = e.x, e.y
    elseif e.phase == "up" or e.phase == "cancel" then
        fingers[e.id] = nil
    end
    last_touch = uw.time
end

local comet = { x = nil, y = nil, acc = 0 }

function update(dt)
    local w, h = self.w or 1920, self.h or 1080
    for _, f in pairs(fingers) do emit_along(f, f.nx, f.ny, P.amount, dt) end
    -- 没人触摸：光点沿着一条柔和的曲线游走
    if P.idle and uw.time - last_touch > 6 then
        local t = uw.time
        local x = w * (0.5 + 0.38 * math.sin(t * 0.31))
        local y = h * (0.5 + 0.30 * math.sin(t * 0.47 + 1.3))
        if not comet.x then comet.x, comet.y = x, y end
        emit_along(comet, x, y, P.amount * 0.35, dt)
    else
        comet.x = nil
    end
    -- 运动与淘汰
    local keep = {}
    for _, p in ipairs(parts) do
        local age = uw.time - p.t
        if age < p.life then
            p.vx = p.vx * (1 - 0.9 * dt)
            p.vy = p.vy * (1 - 0.6 * dt)
            p.x = p.x + (p.vx + math.sin(age * 3 + p.phase) * 18) * dt
            p.y = p.y + p.vy * dt
            keep[#keep + 1] = p
        end
    end
    parts = keep
end

function draw(g)
    if not c1 then return end
    g.blend("add")
    for _, p in ipairs(parts) do
        local k = (uw.time - p.t) / p.life
        local a = (1 - k) ^ 1.6
        local r = c1[1] + (c2[1] - c1[1]) * k
        local gg = c1[2] + (c2[2] - c1[2]) * k
        local b = c1[3] + (c2[3] - c1[3]) * k
        local s = p.size * (1 - 0.55 * k)
        g.glow(p.x - s, p.y - s, s * 2, s * 2, uw.rgba(r, gg, b, 0.85 * a), s * 1.4, s)
        g.circle(p.x, p.y, s * 0.34, uw.rgba(0.65 + r * 0.35, 0.65 + gg * 0.35, 0.65 + b * 0.35, a))
    end
    g.blend("normal")
end
