-- 点击涟漪：点哪里，哪里就泛起一圈圈光环。适合放在左右墙或中墙两侧区域，给观众"一碰就有回应"的感觉。
uw.meta{
    name = "点击涟漪",
    description = "触摸或点击时，从手指的位置扩散出发光的圆环。",
    kind = "component",
    size = { 1920, 1080 },
}

uw.param{ name = "color", type = "color", default = "#22D3EE", label = "颜色" }
uw.param{ name = "radius", type = "number", default = 320, min = 60, max = 1200, step = 10, label = "最大半径" }
uw.param{ name = "life", type = "number", default = 1.4, min = 0.3, max = 5, step = 0.1, label = "持续秒数" }
uw.param{ name = "rings", type = "number", default = 3, min = 1, max = 6, step = 1, label = "每次几圈" }
uw.param{ name = "idle", type = "bool", default = true, label = "没人时自动泛起" }

local waves = {}

local function spawn(x, y)
    for k = 1, math.floor(P.rings) do
        waves[#waves + 1] = { x = x, y = y, t = uw.time + (k - 1) * 0.18 }
    end
    if #waves > 120 then table.remove(waves, 1) end
end

local last_touch = -100

function init()
    -- 没人互动时偶尔自己泛起一圈，让观众知道这里可以触摸
    uw.every(3.5, function()
        if P.idle and uw.time - last_touch > 8 then
            spawn(math.random() * self.w, math.random() * self.h)
        end
    end)
end

function on_pointer(e)
    if e.phase == "down" or (e.phase == "move" and math.random() < 0.15) then
        spawn(e.x, e.y)
        last_touch = uw.time
    end
end

function draw(g)
    g.blend("add")
    for i = #waves, 1, -1 do
        local w = waves[i]
        local k = (uw.time - w.t) / P.life
        if k >= 1 then
            table.remove(waves, i)
        elseif k >= 0 then
            local r = P.radius * uw.ease.out(k)
            g.alpha((1 - k) * 0.9)
            g.ring(w.x, w.y, r, P.color, 6 * (1 - k) + 2)
            g.alpha((1 - k) * 0.25)
            g.circle(w.x, w.y, r * 0.35, P.color)
        end
    end
end
