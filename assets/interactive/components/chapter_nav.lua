-- 章节导航：按播放列表自动生成章节按钮，点哪个就跳到哪一段；正在播放的章节高亮，并显示这一段的播放进度。
-- 竖长的框排成一列，横宽的框排成一行。
uw.meta{
    name = "章节导航",
    description = "按播放列表自动生成章节按钮，点哪个就跳到哪一段；正在播放的章节高亮。",
    kind = "component",
    size = { 640, 900 },
}

uw.param{ name = "heading", type = "text", default = "章节导航", label = "标题" }
uw.param{ name = "titles", type = "text", default = "", label = "章节名称", hint = "用 | 分隔，例如 公司简介|发展历程|核心产品；留空用视频文件名" }
uw.param{ name = "first", type = "number", default = 1, min = 1, max = 50, step = 1, label = "从第几段开始" }
uw.param{ name = "count", type = "number", default = 0, min = 0, max = 12, step = 1, label = "最多几个", hint = "0 = 列出全部片段" }
uw.param{ name = "loop", type = "bool", default = false, label = "循环播放所选章节" }
uw.param{ name = "fade", type = "number", default = 0.4, min = 0, max = 3, step = 0.1, label = "淡出淡入秒数" }
uw.param{ name = "numbers", type = "bool", default = true, label = "显示序号" }
uw.param{ name = "color", type = "color", default = "#38BDF8", label = "强调色" }

local function A(hex, a) return tostring(hex):sub(1, 7) .. string.format("%02X", math.floor(uw.clamp(a, 0, 1) * 255 + 0.5)) end

local items = {}          -- { clip, title }
local hl = { pos = 0 }    -- 高亮条位置（按序号插值）
local press_i, press_id = nil, nil
local clip_t0, clip_seen = 0, 0
local flash_i, flash_t = 0, -10

local function split(s)
    local out = {}
    for part in (tostring(s or "") .. "|"):gmatch("(.-)|") do
        part = part:gsub("^%s+", ""):gsub("%s+$", "")
        out[#out + 1] = part
    end
    return out
end

local function clean_name(n)
    n = tostring(n or "")
    n = n:gsub("%.[%w]+$", "")          -- 去掉扩展名
    n = n:gsub("[_%-]+", " ")
    return n
end

local function rebuild()
    items = {}
    local names = split(P.titles)
    local total = uw.video.clips or 0
    local first = math.max(1, math.floor(P.first))
    local last = total
    if P.count > 0 then last = math.min(total, first + math.floor(P.count) - 1) end
    for c = first, last do
        local title = names[c - first + 1]
        if not title or title == "" then title = clean_name(uw.video.clip_name(c)) end
        if title == "" then title = "第 " .. c .. " 段" end
        items[#items + 1] = { clip = c, title = title }
    end
end

local function layout()
    local w, h = self.w or 640, self.h or 900
    local vertical = h >= w * 0.8
    local n = math.max(#items, 1)
    local head = (P.heading ~= "") and math.min(h * 0.12, 110) or 0
    local cells = {}
    if vertical then
        local gap = math.min(18, h * 0.015)
        local ch = math.min((h - head - gap * (n - 1)) / n, 150)
        local block = head + ch * n + gap * (n - 1)
        local top = (h - block) / 2                    -- 标题和列表作为一个整体垂直居中
        for i = 1, n do cells[i] = { x = 0, y = top + head + (i - 1) * (ch + gap), w = w, h = ch } end
        head = top + head
    else
        local gap = math.min(18, w * 0.012)
        local cw = (w - gap * (n - 1)) / n
        local ch = math.min(h - head, 220)
        for i = 1, n do cells[i] = { x = (i - 1) * (cw + gap), y = head + (h - head - ch) / 2, w = cw, h = ch } end
    end
    return cells, vertical, head
end

local function hit(x, y)
    local cells = layout()
    for i, c in ipairs(cells) do
        if items[i] and x >= c.x and x <= c.x + c.w and y >= c.y and y <= c.y + c.h then return i end
    end
end

local function current_index()
    for i, it in ipairs(items) do if it.clip == uw.video.clip then return i end end
end

function init()
    rebuild()
    hl.pos = current_index() or 1
end

function on_pointer(e)
    if e.phase == "down" then
        press_i, press_id = hit(e.x, e.y), e.id
    elseif e.phase == "up" and e.id == press_id then
        local i = hit(e.x, e.y)
        if i and i == press_i then
            flash_i, flash_t = i, uw.time
            uw.video.jump(items[i].clip, { fade = P.fade, hold = P.loop })
        end
        press_i, press_id = nil, nil
    elseif e.phase == "cancel" then
        press_i, press_id = nil, nil
    end
end

function on_video(e)
    if e.type == "clip" then clip_t0 = uw.time end
end

function update(dt)
    if #items ~= math.max(0, math.min(uw.video.clips, P.count > 0 and math.floor(P.count) or 999) - math.floor(P.first) + 1) then rebuild() end
    local cur = current_index()
    if cur then hl.pos = hl.pos + (cur - hl.pos) * math.min(1, dt * 10) end
    if uw.video.clip ~= clip_seen then clip_seen, clip_t0 = uw.video.clip, uw.time end
end

local function fit_text(g, s, maxw, size, opts)
    local w = g.measure(s, { size = size, weight = opts.weight })
    if w <= maxw then return size end
    return math.max(size * maxw / w, size * 0.6)
end

function draw(g)
    local cells, vertical, head = layout()
    local w = self.w or 640
    if P.heading ~= "" and head > 0 then
        local hs = math.min(head * 0.42, 52)
        local hy = vertical and (cells[1] and cells[1].y or head) - hs * 1.6 or head * 0.45
        g.text(P.heading, vertical and 8 or w / 2, hy, { size = hs, color = "#FFFFFF", weight = 700,
                                                        align = vertical and "left" or "center", valign = "middle" })
        g.rect(vertical and 10 or w / 2 - 30, hy + hs * 0.75, 60, 4, P.color, 2)
    end
    if #items == 0 then
        g.text("播放列表为空", w / 2, (self.h or 900) / 2, { size = 36, color = "#FFFFFF88", align = "center", valign = "middle" })
        return
    end
    local cur = current_index()
    -- 滑动的高亮底
    if cur then
        local i0 = math.max(1, math.min(#cells, math.floor(hl.pos)))
        local i1 = math.min(#cells, i0 + 1)
        local f = hl.pos - i0
        local a, b = cells[i0], cells[i1]
        local x, y = a.x + (b.x - a.x) * f, a.y + (b.y - a.y) * f
        g.glow(x, y, a.w, a.h, A(P.color, 0.35), 40, 18)
        g.gradient(x, y, a.w, a.h, A(P.color, 0.32), A(P.color, 0.12), vertical and "h" or "v", 18)
    end
    for i, c in ipairs(cells) do
        local it = items[i]
        if not it then break end
        local on = (i == cur)
        local s = (press_i == i) and 0.97 or 1
        g.push()
        g.translate(c.x + c.w / 2, c.y + c.h / 2)
        g.scale(s, s)
        g.translate(-(c.x + c.w / 2), -(c.y + c.h / 2))
        if not on then g.rect(c.x, c.y, c.w, c.h, "#FFFFFF0D", 18) end
        g.border(c.x, c.y, c.w, c.h, on and P.color or "#FFFFFF26", on and 3 or 1.5, 18)
        local pad = math.min(c.h * 0.32, 36)
        local tx = c.x + pad
        local fs = math.min(c.h * 0.30, 52)
        if P.numbers then
            local num = string.format("%02d", i)
            g.text(num, tx, c.y + c.h / 2, { size = fs * 1.25, color = on and P.color or "#FFFFFF66", font = "Bebas Neue", weight = 700, valign = "middle" })
            tx = tx + g.measure(num, { size = fs * 1.25, font = "Bebas Neue", weight = 700 }) + pad * 0.7
        end
        local maxw = c.x + c.w - pad - tx
        local tf = fit_text(g, it.title, maxw, fs, { weight = on and 700 or 500 })
        g.text(it.title, tx, c.y + c.h / 2, { size = tf, color = on and "#FFFFFF" or "#FFFFFFCC", weight = on and 700 or 500, valign = "middle" })
        -- 正在播放：底部一条流动的光
        if on then
            local u = ((uw.time - clip_t0) * 0.25) % 1
            g.clip(c.x + 12, c.y + c.h - 10, c.w - 24, 6)
            g.gradient(c.x + 12 + (c.w - 24) * (u - 0.3), c.y + c.h - 9, (c.w - 24) * 0.3, 3, A(P.color, 0), P.color, "h", 2)
            g.unclip()
        end
        -- 点击的闪光
        if flash_i == i and uw.time - flash_t < 0.5 then
            g.alpha(1 - (uw.time - flash_t) / 0.5)
            g.rect(c.x, c.y, c.w, c.h, A(P.color, 0.4), 18)
            g.alpha(1)
        end
        g.pop()
    end
end
