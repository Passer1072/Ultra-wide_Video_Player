-- 时钟与倒计时：显示当前时间，或者距离某个时刻的倒计时 / 从某个时刻开始的正计时。数字变化时轻轻滑入。
uw.meta{
    name = "时钟与倒计时",
    description = "大号时钟、日期，或距离活动开始的倒计时（天 / 时 / 分 / 秒），数字变化时滑入。",
    kind = "component",
    size = { 1400, 520 },
}

uw.param{ name = "mode", type = "choice", default = "倒计时", options = { "时钟", "日期与时钟", "倒计时", "正计时" }, label = "显示" }
uw.param{ name = "target", type = "text", default = "2026-12-31 20:00", label = "目标时刻", hint = "倒计时 / 正计时用，格式 2026-12-31 20:00" }
uw.param{ name = "title", type = "text", default = "距离年度盛典开幕", label = "标题" }
uw.param{ name = "done", type = "text", default = "盛典进行中", label = "倒计时结束后显示" }
uw.param{ name = "color", type = "color", default = "#FFFFFF", label = "数字颜色" }
uw.param{ name = "accent", type = "color", default = "#FBBF24", label = "强调色" }
uw.param{ name = "font", type = "choice", default = "标题", options = { "标题", "科技", "简洁" }, label = "数字字体" }

local function A(hex, a) return tostring(hex):sub(1, 7) .. string.format("%02X", math.floor(uw.clamp(a, 0, 1) * 255 + 0.5)) end
local FONTS = { ["科技"] = "Orbitron", ["简洁"] = "Inter", ["标题"] = "Bebas Neue" }   -- 标题 = Bebas Neue，窄而有力，最适合大号数字
local WEEK = { "星期一", "星期二", "星期三", "星期四", "星期五", "星期六", "星期日" }

-- 公历日期 -> 从 1970-01-01 起的天数（沙箱里没有 os.time，自己算）
local function days_from_civil(y, m, d)
    y = (m <= 2) and (y - 1) or y
    local era = math.floor(y / 400)
    local yoe = y - era * 400
    local mp = (m + 9) % 12
    local doy = math.floor((153 * mp + 2) / 5) + d - 1
    local doe = yoe * 365 + math.floor(yoe / 4) - math.floor(yoe / 100) + doy
    return era * 146097 + doe - 719468
end

local function seconds_of(y, mo, d, h, mi, s)
    return days_from_civil(y, mo, d) * 86400 + (h or 0) * 3600 + (mi or 0) * 60 + (s or 0)
end

local target_s = nil
local digits = {}          -- 位置 -> { v = 当前字符, old = 上一个, t = 变化时间 }

function init()
    local y, mo, d, h, mi, s = tostring(P.target):match("(%d+)%D+(%d+)%D+(%d+)%D*(%d*)%D*(%d*)%D*(%d*)")
    if y then
        target_s = seconds_of(tonumber(y), tonumber(mo), tonumber(d), tonumber(h) or 0, tonumber(mi) or 0, tonumber(s) or 0)
    else
        uw.warn("目标时刻格式不对：" .. tostring(P.target) .. "（例：2026-12-31 20:00）")
    end
end

local function now_s()
    local c = uw.clock()
    return seconds_of(c.year, c.month, c.day, c.hour, c.min, c.sec), c
end

-- 一串字符，每个位置单独记录变化，变化时旧字符上滑淡出、新字符从下面滑入
local function draw_roll(g, key, text, x, y, size, color, align)
    g.clip(-100000, y - size * 0.6, 200000, size * 1.2)     -- 滑动的数字不越出这一行
    local font = FONTS[P.font] or "Orbitron"
    local opts = { size = size, font = font, weight = 700, color = color }
    local total = g.measure(text, opts)
    local cx = align == "center" and x - total / 2 or x
    local i = 0
    for ch in text:gmatch(utf8.charpattern) do
        i = i + 1
        local k = key .. i
        local d = digits[k]
        if not d then d = { v = ch, old = ch, t = -10 }; digits[k] = d end
        if d.v ~= ch then d.old, d.v, d.t = d.v, ch, uw.time end
        local cw = g.measure(ch, opts)
        local u = uw.clamp((uw.time - d.t) / 0.45, 0, 1)
        local e = uw.ease.out(u)
        if u < 1 then
            g.alpha(1 - e)
            g.text(d.old, cx, y - size * 0.45 * e, { size = size, font = font, weight = 700, color = color, valign = "middle" })
            g.alpha(e)
            g.text(ch, cx, y + size * 0.45 * (1 - e), { size = size, font = font, weight = 700, color = color, valign = "middle" })
            g.alpha(1)
        else
            g.text(ch, cx, y, { size = size, font = font, weight = 700, color = color, valign = "middle" })
        end
        cx = cx + cw
    end
    g.unclip()
end

local function blocks(g, w, h, values, labels, top)
    local n = #values
    local gap = w * 0.025
    local bw = math.min((w - gap * (n - 1)) / n, (h - top) * 0.95)
    local bh = math.min(h - top, bw * 0.95)
    local x0 = (w - (bw * n + gap * (n - 1))) / 2
    local y0 = top + (h - top - bh) / 2
    for i = 1, n do
        local x = x0 + (i - 1) * (bw + gap)
        g.gradient(x, y0, bw, bh, "#FFFFFF14", "#FFFFFF05", "v", bw * 0.08)
        g.border(x, y0, bw, bh, A(P.accent, 0.35), 2, bw * 0.08)
        draw_roll(g, "b" .. i, values[i], x + bw / 2, y0 + bh * 0.44, bh * 0.46, P.color, "center")
        g.text(labels[i], x + bw / 2, y0 + bh * 0.83, { size = bh * 0.11, color = A(P.accent, 0.9), align = "center", valign = "middle", weight = 600 })
    end
end

function draw(g)
    local w, h = self.w or 1400, self.h or 520
    local now, c = now_s()
    local top = 0
    if P.title ~= "" and (P.mode == "倒计时" or P.mode == "正计时") then
        top = h * 0.22
        g.text(P.title, w / 2, top * 0.5, { size = top * 0.48, color = "#FFFFFFDD", align = "center", valign = "middle", weight = 600 })
        g.rect(w / 2 - 40, top * 0.92, 80, 4, P.accent, 2)
    end
    if P.mode == "时钟" or P.mode == "日期与时钟" then
        local date_h = P.mode == "日期与时钟" and h * 0.2 or 0
        local size = math.min((h - date_h) * 0.62, w * 0.17)
        local hm = string.format("%02d:%02d", c.hour, c.min)
        local opts = { size = size, font = FONTS[P.font] or "Orbitron", weight = 700 }
        local sw = g.measure(hm, opts)
        local ss = string.format("%02d", c.sec)
        local small = size * 0.42
        local sw2 = g.measure(ss, { size = small, font = opts.font, weight = 700 })
        local x = w / 2 - (sw + sw2 + size * 0.15) / 2
        local cy = (h - date_h) / 2 + date_h * 0.1
        draw_roll(g, "hm", hm, x, cy, size, P.color, "left")
        draw_roll(g, "ss", ss, x + sw + size * 0.15, cy + size * 0.18, small, P.accent, "left")
        if date_h > 0 then
            local text = string.format("%d年%d月%d日  %s", c.year, c.month, c.day, WEEK[c.wday] or "")
            g.text(text, w / 2, h - date_h * 0.7, { size = date_h * 0.42, color = A(P.color, 0.75), align = "center", valign = "middle", weight = 500 })
        end
        return
    end
    if not target_s then
        g.text("目标时刻格式不对", w / 2, h / 2, { size = 40, color = "#F87171", align = "center", valign = "middle" })
        return
    end
    local diff = (P.mode == "倒计时") and (target_s - now) or (now - target_s)
    if diff < 0 then
        if P.mode == "倒计时" then
            local pulse = 0.75 + 0.25 * math.sin(uw.time * 2.4)
            g.alpha(pulse)
            g.text(P.done, w / 2, top + (h - top) / 2, { size = math.min((h - top) * 0.4, w * 0.09), color = P.accent, align = "center", valign = "middle", weight = 800 })
            g.alpha(1)
            return
        end
        diff = 0
    end
    local d = math.floor(diff / 86400)
    local hh = math.floor(diff % 86400 / 3600)
    local mm = math.floor(diff % 3600 / 60)
    local s = math.floor(diff % 60)
    blocks(g, w, h, { tostring(d), string.format("%02d", hh), string.format("%02d", mm), string.format("%02d", s) }, { "天", "时", "分", "秒" }, top)
end
