-- 数字滚动：像里程表一样从 0 滚到目标数字，适合展示企业数据（营收、员工数、专利数……）。
-- 进入画面时滚一次，之后每隔一段时间重播；观众点一下也会重播。最多 3 组数字。
uw.meta{
    name = "数字滚动",
    description = "企业数据像里程表一样滚动到目标值；点一下重播。最多 3 组数字。",
    kind = "component",
    size = { 1200, 600 },
}

uw.param{ name = "count", type = "number", default = 3, min = 1, max = 3, step = 1, label = "几组数字" }
uw.param{ name = "value1", type = "number", default = 2860, label = "数字 1" }
uw.param{ name = "unit1", type = "text", default = "+", label = "单位 1" }
uw.param{ name = "label1", type = "text", default = "合作伙伴", label = "说明 1" }
uw.param{ name = "value2", type = "number", default = 158, label = "数字 2" }
uw.param{ name = "unit2", type = "text", default = "项", label = "单位 2" }
uw.param{ name = "label2", type = "text", default = "核心专利", label = "说明 2" }
uw.param{ name = "value3", type = "number", default = 98.6, label = "数字 3" }
uw.param{ name = "unit3", type = "text", default = "%", label = "单位 3" }
uw.param{ name = "label3", type = "text", default = "客户满意度", label = "说明 3" }
uw.param{ name = "duration", type = "number", default = 2.4, min = 0.5, max = 8, step = 0.1, label = "滚动秒数" }
uw.param{ name = "replay", type = "number", default = 20, min = 0, max = 300, step = 1, label = "每隔几秒重播", hint = "0 = 只在点击时重播" }
uw.param{ name = "color", type = "color", default = "#FFFFFF", label = "数字颜色" }
uw.param{ name = "accent", type = "color", default = "#38BDF8", label = "强调色" }
uw.param{ name = "font", type = "choice", default = "标题", options = { "标题", "科技", "简洁" }, label = "数字字体" }

local function A(hex, a) return tostring(hex):sub(1, 7) .. string.format("%02X", math.floor(uw.clamp(a, 0, 1) * 255 + 0.5)) end
local FONTS = { ["科技"] = "Orbitron", ["简洁"] = "Inter", ["标题"] = "Bebas Neue" }
local t0 = 0

local function decimals(v)
    local s = tostring(v)
    local f = s:match("%.(%d+)$")
    return f and math.min(#f, 2) or 0
end

function init()
    t0 = uw.time
    if P.replay > 0 then uw.every(P.replay, function() t0 = uw.time end) end
end

function on_tap(e) t0 = uw.time end

-- 里程表：每一位数字独立滚动，低位转得快、高位转得慢。位数按最终数值排好，数字在固定的位置上滚动
local function odometer(g, cur, final, dec, x, y, size, color)
    local font = FONTS[P.font] or "Bebas Neue"
    local opts = { size = size, font = font, weight = 700 }
    local scale = 10 ^ dec
    local whole = math.floor(math.abs(final) * scale + 0.5)
    local n = (cur == final) and whole or math.abs(cur) * scale     -- 以最小位为单位的数值
    local ndig = math.max(#tostring(whole), dec + 1)
    local cells = {}
    for p = ndig - 1, 0, -1 do
        cells[#cells + 1] = { p = p }
        if p == dec and dec > 0 then cells[#cells + 1] = { sep = ".", p = -1 }
        elseif p > dec and (p - dec) % 3 == 0 then cells[#cells + 1] = { sep = ",", p = p } end
    end
    local dw = g.measure("0", opts) * 1.02
    local lh = size * 1.4                                -- 滚动的行距（也是每一位的可见窗口）
    local cx = x
    for _, c in ipairs(cells) do
        local hidden = c.p > dec and n < 10 ^ c.p            -- 前导零不显示（位置保留）
        if c.sep then
            local sw = g.measure(c.sep, opts)
            if not hidden then g.text(c.sep, cx, y, { size = size, font = font, weight = 700, color = color, valign = "middle" }) end
            cx = cx + sw
        else
            if not hidden then
                local unit = 10 ^ c.p
                local d0 = math.floor(n / unit) % 10
                local low = n % unit                          -- 低位部分
                local f
                if c.p > 0 then f = uw.clamp(low - (unit - 1), 0, 1)       -- 只在低位从 9 进位的那一下转动
                else f = uw.clamp((low - 0.5) / 0.5, 0, 1) end              -- 个位：每个数字停一下再滑走
                g.clip(cx - 2, y - size * 0.55, dw + 4, size * 1.1)
                g.text(tostring(d0 % 10), cx + dw / 2, y - lh * f, { size = size, font = font, weight = 700, color = color, valign = "middle", align = "center" })
                if f > 0 then
                    g.text(tostring((d0 + 1) % 10), cx + dw / 2, y + lh * (1 - f), { size = size, font = font, weight = 700, color = color, valign = "middle", align = "center" })
                end
                g.unclip()
            end
            cx = cx + dw
        end
    end
    return cx - x
end

function draw(g)
    local w, h = self.w or 1200, self.h or 600
    local n = math.floor(uw.clamp(P.count, 1, 3))
    local horizontal = w > h * 1.3
    for i = 1, n do
        local value = tonumber(P["value" .. i]) or 0
        local unit, label = P["unit" .. i] or "", P["label" .. i] or ""
        local cx, cy, cw, ch
        if horizontal then
            cw, ch = w / n, h
            cx, cy = (i - 0.5) * cw, h / 2
        else
            cw, ch = w, h / n
            cx, cy = w / 2, (i - 0.5) * ch
        end
        local size = math.min(ch * 0.46, cw * 0.28)
        local dec = decimals(value)
        -- 依次入场：每组晚 0.15 秒
        local ui = uw.clamp((uw.time - t0 - (i - 1) * 0.15) / P.duration, 0, 1)
        local ei = 1 - (1 - ui) ^ 3
        local unit_size = size * 0.42
        local font = FONTS[P.font] or "Bebas Neue"
        local num_w = (#tostring(math.floor(math.abs(value)))) * g.measure("0", { size = size, font = font, weight = 700 }) * 1.02
                      + (dec > 0 and (dec * g.measure("0", { size = size, font = font, weight = 700 }) * 1.02 + g.measure(".", { size = size, font = font, weight = 700 })) or 0)
                      + math.floor((#tostring(math.floor(math.abs(value))) - 1) / 3) * g.measure(",", { size = size, font = font, weight = 700 })
        local unit_w = unit ~= "" and g.measure(unit, { size = unit_size, weight = 700 }) + size * 0.06 or 0
        local x = cx - (num_w + unit_w) / 2
        local y = cy - size * 0.22
        g.alpha(uw.clamp(ui * 3, 0, 1))
        local tw = odometer(g, value * ei, value, dec, x, y, size, P.color)
        if unit ~= "" then
            g.text(unit, x + tw + size * 0.06, y - size * 0.18, { size = unit_size, color = P.accent, weight = 700, valign = "middle" })
        end
        if label ~= "" then
            g.text(label, cx, y + size * 0.8, { size = math.max(22, size * 0.2), color = A(P.color, 0.75), align = "center", valign = "middle", weight = 500 })
        end
        -- 下方一条随数字增长的细线
        local lw = math.min(cw * 0.5, 260) * ei
        g.rect(cx - lw / 2, y + size * 1.04, lw, 3, P.accent, 1.5)
        g.alpha(1)
        -- 分隔线
        if i < n then
            if horizontal then g.rect(i * cw - 1, h * 0.25, 2, h * 0.5, "#FFFFFF1F", 1)
            else g.rect(w * 0.25, i * ch - 1, w * 0.5, 2, "#FFFFFF1F", 1) end
        end
    end
end
