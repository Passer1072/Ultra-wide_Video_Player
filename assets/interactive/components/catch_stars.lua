-- 小游戏「接星星」：星星从上方落下，观众用手指去点（或划过）它们得分。一局 30 秒，记录本机最高分。
-- 没人玩时显示「触摸开始」和缓缓飘落的星星；结束后显示得分，过几秒自动回到待机。支持多人同时玩（多点触摸）。
uw.meta{
    name = "接星星",
    description = "轻量互动小游戏：触摸开始，30 秒内点中落下的星星得分，金色大星 3 分；记录最高分。",
    kind = "component",
    size = { 1920, 1080 },
}

uw.param{ name = "title", type = "text", default = "接 星 星", label = "游戏名" }
uw.param{ name = "hint", type = "text", default = "触摸屏幕 开始游戏", label = "待机提示" }
uw.param{ name = "seconds", type = "number", default = 30, min = 10, max = 120, step = 5, label = "每局秒数" }
uw.param{ name = "level", type = "choice", default = "普通", options = { "轻松", "普通", "挑战" }, label = "难度" }
uw.param{ name = "color", type = "color", default = "#7DD3FC", label = "星星颜色" }
uw.param{ name = "gold", type = "color", default = "#FCD34D", label = "金星颜色" }
uw.param{ name = "sound", type = "sound", default = "", label = "得分音效" }

local function A(hex, a) return tostring(hex):sub(1, 7) .. string.format("%02X", math.floor(uw.clamp(a, 0, 1) * 255 + 0.5)) end
local LEVEL = { ["轻松"] = { rate = 1.4, speed = 170 }, ["普通"] = { rate = 2.2, speed = 240 }, ["挑战"] = { rate = 3.2, speed = 330 } }

local state = "attract"       -- attract 待机 / count 倒数 / play 游戏中 / over 结束
local t_state = 0
local stars, bursts, pops = {}, {}, {}
local score, best = 0, 0
local spawn_acc = 0
local key = "catch_stars_best"

local function set_state(s) state, t_state = s, uw.time end

local function W() return self.w or 1920 end
local function H() return self.h or 1080 end

local function new_star(y)
    local big = state == "play" and math.random() < 0.12
    local lv = LEVEL[P.level] or LEVEL["普通"]
    local r = big and 58 or (30 + math.random() * 16)
    stars[#stars + 1] = {
        x = r + math.random() * (W() - r * 2), y = y or -r, r = r, big = big,
        vy = lv.speed * (0.7 + math.random() * 0.6) * (state == "play" and 1 or 0.35),
        sway = math.random() * 6.28, rot = math.random() * 90, spin = (math.random() - 0.5) * 60,
    }
end

local function burst(x, y, color, n)
    for i = 1, n do
        local a = math.random() * 6.28
        local v = 120 + math.random() * 320
        bursts[#bursts + 1] = { x = x, y = y, vx = math.cos(a) * v, vy = math.sin(a) * v, t = uw.time, c = color }
    end
    while #bursts > 400 do table.remove(bursts, 1) end
end

local function try_catch(x, y)
    for i = #stars, 1, -1 do
        local s = stars[i]
        if uw.dist(x, y, s.x, s.y) < s.r * 1.7 then
            local pts = s.big and 3 or 1
            score = score + pts
            burst(s.x, s.y, s.big and P.gold or P.color, s.big and 26 or 14)
            pops[#pops + 1] = { x = s.x, y = s.y, t = uw.time, text = "+" .. pts, c = s.big and P.gold or P.color }
            if P.sound ~= "" then uw.sound(P.sound, 0.8) end
            table.remove(stars, i)
            return true
        end
    end
    return false
end

function init()
    best = uw.store.get(key, 0) or 0
    set_state("attract")
    for i = 1, 6 do new_star(math.random() * H()) end
end

function on_pointer(e)
    if e.phase ~= "down" and e.phase ~= "move" then return end
    if state == "attract" and e.phase == "down" then
        stars = {}
        score = 0
        set_state("count")
    elseif state == "play" then
        try_catch(e.x, e.y)
    elseif state == "over" and e.phase == "down" and uw.time - t_state > 2.5 then
        stars, score = {}, 0
        set_state("count")
    end
end

function update(dt)
    local lv = LEVEL[P.level] or LEVEL["普通"]
    if state == "count" and uw.time - t_state >= 3 then set_state("play") end
    if state == "play" then
        local prog = (uw.time - t_state) / P.seconds
        spawn_acc = spawn_acc + dt * lv.rate * (1 + prog * 0.8)       -- 越到后面星星越多
        while spawn_acc >= 1 do spawn_acc = spawn_acc - 1; new_star() end
        if prog >= 1 then
            if score > best then best = score; uw.store.set(key, best) end
            set_state("over")
        end
    elseif state == "attract" then
        spawn_acc = spawn_acc + dt * 0.7
        while spawn_acc >= 1 do spawn_acc = spawn_acc - 1; new_star() end
    elseif state == "over" and uw.time - t_state > 8 then
        set_state("attract")
    end
    local keep = {}
    for _, s in ipairs(stars) do
        s.y = s.y + s.vy * dt
        s.x = s.x + math.sin(uw.time * 1.3 + s.sway) * 24 * dt
        s.rot = s.rot + s.spin * dt
        if s.y < H() + s.r * 2 then keep[#keep + 1] = s end
    end
    stars = keep
    local kb = {}
    for _, b in ipairs(bursts) do
        if uw.time - b.t < 0.8 then
            b.x, b.y = b.x + b.vx * dt, b.y + b.vy * dt
            b.vx, b.vy = b.vx * (1 - 2.5 * dt), b.vy * (1 - 2.5 * dt) + 200 * dt
            kb[#kb + 1] = b
        end
    end
    bursts = kb
end

local function draw_star(g, s)
    local c = s.big and P.gold or P.color
    local tw = 0.75 + 0.25 * math.sin(uw.time * 5 + s.sway)
    g.glow(s.x - s.r, s.y - s.r, s.r * 2, s.r * 2, A(c, 0.55 * tw), s.r * 0.9, s.r)
    g.push()
    g.translate(s.x, s.y)
    g.rotate(s.rot)
    local l = s.r * 1.25
    g.line(-l, 0, l, 0, A(c, 0.9), s.r * 0.14)
    g.line(0, -l, 0, l, A(c, 0.9), s.r * 0.14)
    g.rotate(45)
    g.line(-l * 0.5, 0, l * 0.5, 0, A(c, 0.7), s.r * 0.1)
    g.line(0, -l * 0.5, 0, l * 0.5, A(c, 0.7), s.r * 0.1)
    g.pop()
    g.circle(s.x, s.y, s.r * 0.32, "#FFFFFF")
end

function draw(g)
    local w, h = W(), H()
    local big = math.min(w, h)
    g.blend("add")
    for _, s in ipairs(stars) do draw_star(g, s) end
    for _, b in ipairs(bursts) do
        local k = (uw.time - b.t) / 0.8
        g.circle(b.x, b.y, 7 * (1 - k) + 1, A(b.c, 1 - k))
    end
    g.blend("normal")
    for i = #pops, 1, -1 do
        local p = pops[i]
        local k = (uw.time - p.t) / 0.9
        if k >= 1 then table.remove(pops, i)
        else
            g.alpha(1 - k)
            g.text(p.text, p.x, p.y - 80 * uw.ease.out(k), { size = 56, color = p.c, align = "center", valign = "middle", font = "Bebas Neue", weight = 700 })
            g.alpha(1)
        end
    end
    local cx, cy = w / 2, h / 2
    if state == "attract" then
        local pulse = 0.6 + 0.4 * math.sin(uw.time * 2.2)
        g.text(P.title, cx, cy - big * 0.08, { size = big * 0.11, color = "#FFFFFF", align = "center", valign = "middle", weight = 800, spacing = big * 0.01 })
        g.alpha(pulse)
        g.text(P.hint, cx, cy + big * 0.07, { size = big * 0.045, color = P.color, align = "center", valign = "middle", weight = 600 })
        g.alpha(1)
        if best > 0 then
            g.text("最高分 " .. best, cx, cy + big * 0.16, { size = big * 0.032, color = "#FFFFFF99", align = "center", valign = "middle" })
        end
        -- 手指提示：一个缓缓扩散的圆环
        local u = (uw.time * 0.6) % 1
        g.alpha(1 - u)
        g.ring(cx, cy + big * 0.28, 20 + 60 * u, P.color, 3)
        g.alpha(1)
        g.circle(cx, cy + big * 0.28, 14, "#FFFFFFCC")
    elseif state == "count" then
        local left = 3 - math.floor(uw.time - t_state)
        local k = (uw.time - t_state) % 1
        g.alpha(1 - k * 0.6)
        g.text(tostring(math.max(left, 1)), cx, cy, { size = big * (0.3 - 0.08 * k), color = "#FFFFFF", align = "center", valign = "middle", font = "Bebas Neue", weight = 700 })
        g.alpha(1)
        g.text("准备！点中落下的星星", cx, cy + big * 0.22, { size = big * 0.04, color = "#FFFFFFAA", align = "center", valign = "middle" })
    elseif state == "play" then
        local left = math.max(0, P.seconds - (uw.time - t_state))
        g.text(tostring(score), 48, 40, { size = big * 0.09, color = "#FFFFFF", font = "Bebas Neue", weight = 700 })
        g.text("得分", 52, 40 + big * 0.095, { size = big * 0.026, color = "#FFFFFF99" })
        local bw = w * 0.3
        g.rect(w - bw - 48, 56, bw, 10, "#FFFFFF22", 5)
        g.rect(w - bw - 48, 56, bw * left / P.seconds, 10, left < 5 and "#F87171" or P.color, 5)
        g.text(string.format("%d 秒", math.ceil(left)), w - 48, 92, { size = big * 0.03, color = "#FFFFFFCC", align = "right" })
    elseif state == "over" then
        local k = uw.ease.back(uw.clamp((uw.time - t_state) / 0.6, 0, 1))
        g.push()
        g.translate(cx, cy)
        g.scale(k, k)
        g.text("本局得分", 0, -big * 0.17, { size = big * 0.045, color = "#FFFFFFAA", align = "center", valign = "middle" })
        g.text(tostring(score), 0, 0, { size = big * 0.22, color = P.gold, align = "center", valign = "middle", font = "Bebas Neue", weight = 700 })
        g.text(score >= best and score > 0 and "新纪录！" or ("最高分 " .. best), 0, big * 0.16, { size = big * 0.045, color = "#FFFFFF", align = "center", valign = "middle", weight = 700 })
        g.pop()
    end
end
