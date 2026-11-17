-- UltraWall Studio · interactive runtime prelude.
-- Part of the application (embedded at build time), not user code. Runs once per project inside the sandbox and
-- builds the `uw` API on top of the native functions N. Everything a script does through `uw` lands here or in C.
local N = ...
local G = _ENV                        -- sandbox globals, shared by every script through their __index

local uw = { api = 1, version = N.version, time = 0, dt = 0, frame = 0, state = {} }
uw.canvas = { w = N.canvas_w, h = N.canvas_h }
G.uw = uw

local function cur() return N.current() end

-- ------------------------------------------------------------------ a stop (time-out / memory) cannot be swallowed
local raw_pcall, raw_xpcall, raw_resume = pcall, xpcall, coroutine.resume
local function pass(ok, ...)
    if N.aborting() then error((select(1, ...)), 0) end
    return ok, ...
end
G.pcall = function(f, ...) return pass(raw_pcall(f, ...)) end
G.xpcall = function(f, h, ...) return pass(raw_xpcall(f, h, ...)) end
coroutine.resume = function(co, ...) return pass(raw_resume(co, ...)) end

-- ------------------------------------------------------------------ output
local function joined(...)
    local n, t = select('#', ...), {}
    for i = 1, n do t[i] = tostring((select(i, ...))) end
    return table.concat(t, '  ')
end
G.print = function(...) N.log(0, joined(...)) end
function uw.log(...) N.log(0, joined(...)) end
function uw.warn(...) N.log(1, joined(...)) end

-- ------------------------------------------------------------------ timers, coroutines
local timers, tweens, waiters, handlers = {}, {}, {}, {}
local Handle = {}
Handle.__index = Handle
function Handle:cancel() self.dead = true end

local function add_timer(t)
    t.owner = t.owner or cur()
    timers[#timers + 1] = t
    return setmetatable(t, Handle)
end

function uw.after(sec, fn)
    if type(fn) ~= 'function' then error('用法：uw.after(秒数, function() ... end)', 2) end
    return add_timer { at = uw.time + (tonumber(sec) or 0), fn = fn }
end

function uw.every(sec, fn)
    if type(fn) ~= 'function' then error('用法：uw.every(秒数, function() ... end)', 2) end
    local p = math.max(tonumber(sec) or 0, 0.01)
    return add_timer { at = uw.time + p, period = p, fn = fn }
end

local function resume(owner, co, ...)
    local ok, what, arg = N.invoke(owner, function(...)
        local r1, r2, r3 = raw_resume(co, ...)
        if not r1 then error(r2, 0) end
        return r2, r3
    end, ...)
    if not ok or coroutine.status(co) == 'dead' then return end
    if what == 'wait' then add_timer { owner = owner, at = uw.time + (tonumber(arg) or 0), co = co }
    elseif what == 'event' then waiters[#waiters + 1] = { owner = owner, name = arg, co = co }
    else add_timer { owner = owner, at = uw.time, co = co } end           -- plain yield: next frame
end

function uw.run(fn, ...)
    if type(fn) ~= 'function' then error('用法：uw.run(function() ... end)', 2) end
    local co = coroutine.create(fn)
    resume(cur(), co, ...)
    return co
end

function uw.wait(sec)
    if not coroutine.isyieldable() then error('uw.wait 只能在 uw.run(function() ... end) 里面使用', 2) end
    return coroutine.yield('wait', tonumber(sec) or 0)
end

function uw.wait_event(name)
    if not coroutine.isyieldable() then error('uw.wait_event 只能在 uw.run(function() ... end) 里面使用', 2) end
    return coroutine.yield('event', tostring(name))
end

-- ------------------------------------------------------------------ tweens
local ease = {}
ease.linear = function(t) return t end
ease['in'] = function(t) return t * t end
ease.out = function(t) return 1 - (1 - t) * (1 - t) end
ease.in_out = function(t) if t < 0.5 then return 2 * t * t end return 1 - (-2 * t + 2) ^ 2 / 2 end
ease.back = function(t) local c1 = 1.70158; local c3 = c1 + 1; return 1 + c3 * (t - 1) ^ 3 + c1 * (t - 1) ^ 2 end
ease.elastic = function(t)
    if t == 0 or t == 1 then return t end
    return 2 ^ (-10 * t) * math.sin((t * 10 - 0.75) * (2 * math.pi) / 3) + 1
end
ease.bounce = function(t)
    local n1, d1 = 7.5625, 2.75
    if t < 1 / d1 then return n1 * t * t
    elseif t < 2 / d1 then t = t - 1.5 / d1; return n1 * t * t + 0.75
    elseif t < 2.5 / d1 then t = t - 2.25 / d1; return n1 * t * t + 0.9375
    else t = t - 2.625 / d1; return n1 * t * t + 0.984375 end
end
uw.ease = ease

function uw.tween(obj, to, dur, how, done)
    if type(obj) ~= 'table' or type(to) ~= 'table' then error('用法：uw.tween(对象, { 属性 = 目标值 }, 秒数, 缓动, 完成后函数)', 2) end
    local from = {}
    for k in pairs(to) do from[k] = tonumber(obj[k]) or 0 end
    local fn = type(how) == 'function' and how or ease[how or 'out'] or ease.out
    local tw = setmetatable({ owner = cur(), obj = obj, from = from, to = to, t0 = uw.time,
                              dur = math.max(tonumber(dur) or 0.3, 0.0001), ease = fn, done = done }, Handle)
    tweens[#tweens + 1] = tw
    return tw
end

-- ------------------------------------------------------------------ events
function uw.on(name, fn)
    if type(fn) ~= 'function' then error('用法：uw.on("事件名", function(数据) ... end)', 2) end
    name = tostring(name)
    local list = handlers[name] or {}
    handlers[name] = list
    local h = setmetatable({ owner = cur(), fn = fn }, Handle)
    list[#list + 1] = h
    return h
end

function uw.emit(name, data) N.emit(tostring(name), data) end

local function dispatch(name, data)
    local list = handlers[name]
    if list then
        for _, h in ipairs(list) do
            if not h.dead and N.alive(h.owner) then N.invoke(h.owner, h.fn, data) end
        end
    end
    local ws = waiters
    waiters = {}
    for _, w in ipairs(ws) do
        if w.name == name and N.alive(w.owner) then resume(w.owner, w.co, data)
        elseif N.alive(w.owner) then waiters[#waiters + 1] = w end
    end
end

-- ------------------------------------------------------------------ parameters and metadata
function uw.param(spec)
    if type(spec) ~= 'table' or type(spec.name) ~= 'string' then
        error('用法：uw.param{ name = "参数名", type = "number", default = 1, label = "显示名称" }', 2)
    end
    local env = cur()
    local list = rawget(env, '__params')
    list[#list + 1] = spec
    local P = rawget(env, 'P')
    if P[spec.name] == nil then P[spec.name] = spec.default end
    return P[spec.name]
end

function uw.meta(m)
    if type(m) ~= 'table' then error('用法：uw.meta{ name = "组件名", description = "说明" }', 2) end
    rawset(cur(), '__meta', m)
end

-- ------------------------------------------------------------------ layers
local LayerMethods = {}
local LayerMT = {
    __index = function(self, k)
        local m = LayerMethods[k]
        if m then return m end
        return N.layer_get(rawget(self, '__id'), k)
    end,
    __newindex = function(self, k, v) N.layer_set(rawget(self, '__id'), k, v) end,
    __tostring = function(self) return 'layer(' .. rawget(self, '__id') .. ')' end,
}
function LayerMethods.show(self) N.layer_set(rawget(self, '__id'), 'visible', true) end
function LayerMethods.hide(self) N.layer_set(rawget(self, '__id'), 'visible', false) end
function LayerMethods.toggle(self) local id = rawget(self, '__id'); N.layer_set(id, 'visible', not N.layer_get(id, 'visible')) end
function LayerMethods.animate(self, props, dur, how, done) return uw.tween(self, props, dur, how, done) end
function LayerMethods.exists(self) return N.layer_find(rawget(self, '__id')) ~= nil end

function uw.layer(name)
    local id = N.layer_find(name)
    if not id then return nil end
    return setmetatable({ __id = id }, LayerMT)
end

function uw.layers(region)
    local out = {}
    for _, id in ipairs(N.layer_list(region)) do out[#out + 1] = setmetatable({ __id = id }, LayerMT) end
    return out
end

-- ------------------------------------------------------------------ video
local video = { time = 0, duration = 0, clip = 0, clips = 0, playing = false, loops = 0, hold = 0 }
uw.video = video

function video.play() N.video('play') end
function video.pause() N.video('pause') end
function video.toggle() N.video('toggle') end
function video.seek(t) N.video('seek', tonumber(t) or 0) end
function video.next() N.video('next') end
function video.prev() N.video('prev') end
function video.release() N.video('release') end
function video.volume(v) N.video('volume', tonumber(v) or 1) end
function video.mute(on) N.video('mute', (on == nil or on) and 1 or 0) end
function video.hold(clip) return N.video('hold', clip or video.clip) end
function video.jump(clip, opts)
    opts = opts or {}
    return N.video('jump', clip, tonumber(opts.fade) or 0, opts.hold and 1 or 0, opts.after)
end
function video.clip_name(n) return N.clip_name(n or video.clip) end

local function set_video(t, d, clip, clips, playing, loops, hold)
    video.time, video.duration, video.clip, video.clips = t, d, clip, clips
    video.playing, video.loops, video.hold = playing, loops, hold
end

local function video_event(e)
    dispatch('video', e)
end

-- ------------------------------------------------------------------ sound, data, remote, helpers
function uw.sound(name, volume) N.sound(tostring(name), tonumber(volume) or 1) end

uw.store = {}
function uw.store.get(k, def) local v = N.store_get(tostring(k)); if v == nil then return def end return v end
function uw.store.set(k, v) N.store_set(tostring(k), v) end

uw.remote = {}
function uw.remote.button(t)
    if type(t) ~= 'table' or not (t.id or t.label) then error('用法：uw.remote.button{ id = "事件名", label = "按钮文字" }', 2) end
    N.remote_button(tostring(t.id or t.label), tostring(t.label or t.id), tostring(t.group or ''))
end

function uw.clock() return N.clock() end
function uw.region(name)
    local x, y, w, h = N.region(name)
    if not x then return nil end
    return { x = x, y = y, w = w, h = h }
end
function uw.image_size(name) return N.image_size(tostring(name)) end
function uw.text_width(s, size, font, weight) return N.text_width(tostring(s), tonumber(size) or 48, font, weight) end
function uw.clamp(x, a, b) return math.max(a, math.min(b, x)) end
function uw.lerp(a, b, t) return a + (b - a) * t end
function uw.dist(x1, y1, x2, y2) return math.sqrt((x2 - x1) ^ 2 + (y2 - y1) ^ 2) end
function uw.rgba(r, g, b, a)
    local function c(v) return math.floor(math.max(0, math.min(1, v or 1)) * 255 + 0.5) end
    return string.format('#%02X%02X%02X%02X', c(r), c(g), c(b), c(a))
end
function uw.hsv(h, s, v, a)
    h = (h % 360) / 60
    local i = math.floor(h)
    local f = h - i
    local p, q, t = v * (1 - s), v * (1 - s * f), v * (1 - s * (1 - f))
    local r, g, b
    if i == 0 then r, g, b = v, t, p elseif i == 1 then r, g, b = q, v, p elseif i == 2 then r, g, b = p, v, t
    elseif i == 3 then r, g, b = p, q, v elseif i == 4 then r, g, b = t, p, v else r, g, b = v, p, q end
    return uw.rgba(r, g, b, a)
end
uw.random = math.random

G.require = function(name) return N.require(tostring(name)) end

-- ------------------------------------------------------------------ per frame (called by the runtime)
local function step_tweens(now)
    local keep = {}
    local list = tweens
    tweens = keep
    for _, tw in ipairs(list) do
        if not tw.dead and N.alive(tw.owner) then
            local u = math.min(1, math.max(0, (now - tw.t0) / tw.dur))
            local e = tw.ease(u)
            N.invoke(tw.owner, function()
                for k, v in pairs(tw.to) do tw.obj[k] = tw.from[k] + (v - tw.from[k]) * e end
            end)
            if u >= 1 then
                if tw.done then N.invoke(tw.owner, tw.done) end
            else
                keep[#keep + 1] = tw          -- tweens started by the callbacks above were appended here too
            end
        end
    end
end

local function tick(t, dt)
    uw.time, uw.dt, uw.frame = t, dt, uw.frame + 1
    local due, keep = {}, {}
    for _, tm in ipairs(timers) do
        if not tm.dead and N.alive(tm.owner) then
            if tm.at <= t then
                due[#due + 1] = tm
                if tm.period then keep[#keep + 1] = tm end
            else
                keep[#keep + 1] = tm
            end
        end
    end
    timers = keep
    for _, tm in ipairs(due) do
        if not tm.dead and N.alive(tm.owner) then
            if tm.co then resume(tm.owner, tm.co)
            else
                if tm.period then
                    tm.at = tm.at + tm.period
                    if tm.at < t then tm.at = t + tm.period end
                end
                N.invoke(tm.owner, tm.fn)
            end
        end
    end
    step_tweens(t)
end

local function drop(owner)
    local function filter(list) local out = {} for _, x in ipairs(list) do if x.owner ~= owner then out[#out + 1] = x end end return out end
    timers, tweens, waiters = filter(timers), filter(tweens), filter(waiters)
    for name, list in pairs(handlers) do handlers[name] = filter(list) end
end

return { tick = tick, dispatch = dispatch, drop = drop, set_video = set_video, video_event = video_event }
