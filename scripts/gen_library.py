"""
Generates the built-in preset library (all content is original, produced procedurally here):
  assets/library/backgrounds/*.jpg (+ thumbs)   background image library
  assets/library/decor/*.png (+ thumbs)         decorative elements with transparency
  assets/library/library.json                   catalogue (names, categories, palettes)
  assets/library/effects.json                   procedural effect presets (effect + params + colours)
  assets/library/motions.json                   animation presets (enter / loop / exit combos)
  assets/library/textstyles.json                art-text styles (font, gradient, stroke, glow ...)
Run:  python scripts/gen_library.py            (needs numpy + Pillow)
"""
import json, math, os, sys
import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, 'assets', 'library')
W, H = 1920, 1080


def hx(c):
    c = c.lstrip('#')
    return np.array([int(c[i:i + 2], 16) for i in (0, 2, 4)], dtype=np.float32) / 255.0


def noise(h, w, cells, seed, octaves=4):
    """fbm made from up-sampled random grids (fast with PIL bicubic)."""
    rng = np.random.default_rng(seed)
    acc = np.zeros((h, w), np.float32)
    amp, tot = 1.0, 0.0
    for o in range(octaves):
        gw = max(2, int(cells * (2 ** o)))
        gh = max(2, int(gw * h / w) + 1)
        g = (rng.random((gh, gw)) * 255).astype(np.uint8)
        im = Image.fromarray(g, 'L').resize((w, h), Image.BICUBIC)
        acc += np.asarray(im, np.float32) / 255.0 * amp
        tot += amp
        amp *= 0.5
    return acc / tot


def grid():
    y, x = np.mgrid[0:H, 0:W].astype(np.float32)
    return x / W, y / H


def palette(t, cols):
    t = np.clip(t, 0, 1) * (len(cols) - 1)
    i = np.minimum(t.astype(int), len(cols) - 2)
    f = (t - i)[..., None]
    c = np.array([hx(c) for c in cols])
    return c[i] * (1 - f) + c[i + 1] * f


def vgrad(top, bottom, h=H, w=W):
    t = np.linspace(0, 1, h, dtype=np.float32)[:, None, None]
    return (hx(top) * (1 - t) + hx(bottom) * t) * np.ones((1, w, 1), np.float32)


def vignette(img, k=0.55):
    x, y = grid()
    d = np.sqrt((x - 0.5) ** 2 * 1.2 + (y - 0.5) ** 2 * 1.6)
    return img * (1 - k * np.clip(d, 0, 1) ** 2)[..., None]


def screen(a, b):
    return 1 - (1 - a) * (1 - b)


def save_jpg(img, name):
    rng = np.random.default_rng(len(name))
    img = np.clip(img, 0, 1) * 255 + rng.uniform(-1.2, 1.2, img.shape)   # dither against banding
    im = Image.fromarray(np.clip(img, 0, 255).astype(np.uint8), 'RGB')
    p = os.path.join(OUT, 'backgrounds', name + '.jpg')
    im.save(p, quality=90, optimize=True, subsampling=0)
    im.resize((320, 180), Image.LANCZOS).save(os.path.join(OUT, 'backgrounds', 'thumbs', name + '.jpg'), quality=85)


# ------------------------------------------------------------------------------------------------ backgrounds
def bg_mesh(base, blobs, seed, grain=0.03):
    rng = np.random.default_rng(seed)
    x, y = grid()
    img = np.ones((H, W, 3), np.float32) * hx(base)
    for i, c in enumerate(blobs):
        cx, cy = rng.uniform(0.05, 0.95), rng.uniform(0.0, 1.0)
        sx, sy = rng.uniform(0.18, 0.45), rng.uniform(0.25, 0.6)
        a = rng.uniform(0, math.pi)
        dx, dy = (x - cx) * 1.78, (y - cy)
        u = dx * math.cos(a) + dy * math.sin(a)
        v = -dx * math.sin(a) + dy * math.cos(a)
        g = np.exp(-(u * u / (2 * sx * sx) + v * v / (2 * sy * sy)))[..., None]
        img = screen(img, hx(c) * g * 0.95)
    n = noise(H, W, 3, seed + 7, 3)
    img *= (0.92 + 0.16 * n)[..., None]
    img += (noise(H, W, 400, seed + 9, 1) - 0.5)[..., None] * grain
    return vignette(img, 0.35)


def bg_bokeh(top, bottom, cols, n, seed, size=(20, 120)):
    rng = np.random.default_rng(seed)
    img = vgrad(top, bottom)
    for depth, blur in ((0, 16), (1, 5)):
        layer = Image.new('RGB', (W, H), (0, 0, 0))
        dr = ImageDraw.Draw(layer)
        for _ in range(n // 2):
            r = rng.uniform(*size) * (0.6 if depth == 0 else 1.0)
            cx, cy = rng.uniform(-50, W + 50), rng.uniform(-50, H + 50)
            c = hx(cols[rng.integers(len(cols))]) * rng.uniform(0.10, 0.42) * (0.7 if depth == 0 else 1.0)
            col = tuple(int(v * 255) for v in c)
            dr.ellipse((cx - r, cy - r, cx + r, cy + r), fill=col)
            ring = tuple(int(min(255, v * 255 * 1.8)) for v in c)
            dr.ellipse((cx - r, cy - r, cx + r, cy + r), outline=ring, width=max(1, int(r * 0.06)))
        layer = layer.filter(ImageFilter.GaussianBlur(blur))
        img = screen(img, np.asarray(layer, np.float32) / 255.0)
    return vignette(img, 0.45)


def bg_rays(base, col, ox, oy, seed):
    rng = np.random.default_rng(seed)
    x, y = grid()
    dx, dy = (x - ox) * 1.78, y - oy
    ang = np.arctan2(dy, dx)
    dist = np.sqrt(dx * dx + dy * dy)
    rays = np.zeros_like(x)
    for k in range(7):
        f = rng.uniform(5, 23)
        rays += np.clip(np.cos(ang * f + rng.uniform(0, 6.28)), 0, 1) ** rng.uniform(6, 18) * rng.uniform(0.3, 1)
    rays = rays / 3 * np.exp(-dist * 1.1)
    glow = np.exp(-dist * dist * 9)
    img = np.ones((H, W, 3), np.float32) * hx(base)
    img = screen(img, hx(col) * (rays * 0.9 + glow * 0.8)[..., None])
    return vignette(img, 0.4)


def bg_grid(sky_top, sky_bottom, line, glow_col, seed):
    x, y = grid()
    hz = 0.56
    img = vgrad(sky_top, sky_bottom)
    below = y > hz
    z = 1.0 / np.maximum(y - hz, 1e-3)
    gx = np.abs(((x - 0.5) * z * 1.6) % 1.0 - 0.5)
    gz = np.abs((z * 0.35) % 1.0 - 0.5)
    lw = 0.035 * z ** 0.5
    lines = (np.exp(-(gx / np.maximum(lw * 0.05, 1e-3)) ** 2 * 0.02) + np.exp(-(gz / np.maximum(lw * 0.2, 1e-3)) ** 2 * 0.02))
    fade = np.clip((y - hz) * 3.0, 0, 1)
    lines = np.clip(lines, 0, 1) * fade * below
    img = screen(img, hx(line) * lines[..., None] * 0.9)
    gl = np.exp(-((y - hz) / 0.06) ** 2) * np.exp(-((x - 0.5) / 0.45) ** 2)
    img = screen(img, hx(glow_col) * gl[..., None])
    # sun / planet
    d = np.sqrt(((x - 0.5) * 1.78) ** 2 + ((y - (hz - 0.12)) * 1.0) ** 2)
    sun = np.clip(1 - d / 0.16, 0, 1) ** 0.4 * (y < hz)
    stripes = (np.sin(y * 260) > -0.2) | (y < hz - 0.2)
    img = screen(img, hx(glow_col) * (sun * stripes)[..., None] * 0.85)
    return vignette(img, 0.35)


def bg_silk(base, cols, seed, n=70, vert=0.5):
    rng = np.random.default_rng(seed)
    x = np.linspace(0, 1, W, dtype=np.float32)[None, :]
    y = np.linspace(0, 1, H, dtype=np.float32)[:, None]
    img = np.ones((H, W, 3), np.float32) * hx(base)
    acc = np.zeros((H, W, 3), np.float32)
    f1, f2, ph = rng.uniform(1.5, 3), rng.uniform(4, 7), rng.uniform(0, 6)
    for i in range(n):
        t = i / (n - 1)
        yi = vert + 0.18 * np.sin(x * f1 * 3.1416 + ph + t * 1.6) + 0.07 * np.sin(x * f2 * 3.1416 + t * 4) + (t - 0.5) * 0.22
        wdt = 0.0016 + 0.002 * (1 - abs(t - 0.5) * 2)
        g = np.exp(-((y - yi) ** 2) / (2 * wdt * wdt)) * (0.25 + 0.5 * np.sin(x * 3.1416) ** 2)
        c = palette(np.array(t), cols)
        acc += g[..., None] * c * 0.55
    glow = np.asarray(Image.fromarray((np.clip(acc, 0, 1) * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(14)), np.float32) / 255
    img = screen(img, np.clip(acc, 0, 1))
    img = screen(img, glow * 0.8)
    return vignette(img, 0.45)


def bg_ink(paper, ink, seed, sun=None, dark=False):
    rng = np.random.default_rng(seed)
    x, y = grid()
    img = np.ones((H, W, 3), np.float32) * hx(paper)
    tex = noise(H, W, 6, seed, 5)
    img *= (0.94 + 0.08 * tex)[..., None]
    if sun:
        d = np.sqrt(((x - sun[0]) * 1.78) ** 2 + (y - sun[1]) ** 2)
        m = np.clip((0.075 - d) / 0.004, 0, 1)[..., None]
        img = img * (1 - m) + hx(sun[2]) * m
    xs = np.linspace(0, 1, W)
    layers = 5
    for k in range(layers):
        far = 1 - k / (layers - 1)
        base = 0.42 + k * 0.11
        r = noise(1, W, 2 + k, seed + k * 13, 5)[0]
        ridge = base - (r - 0.5) * (0.42 - k * 0.04) - 0.08 * np.exp(-((xs - rng.uniform(0.2, 0.8)) / 0.12) ** 2)
        below = (y > ridge[None, :]).astype(np.float32)
        mist = np.clip((y - ridge[None, :]) / (0.18 + 0.1 * far), 0, 1)
        dens = (0.35 + 0.55 * (1 - far)) * (1 - 0.75 * mist) * below
        dens *= (0.85 + 0.3 * noise(H, W, 8, seed + 40 + k, 3))
        img = img * (1 - dens[..., None]) + hx(ink) * dens[..., None]
    return np.clip(img, 0, 1)


def bg_nebula(base, cols, seed):
    rng = np.random.default_rng(seed)
    x, y = grid()
    n1 = noise(H, W, 2, seed, 6)
    n2 = noise(H, W, 3, seed + 1, 6)
    t = np.clip((n1 - 0.35) * 2.2, 0, 1)
    neb = palette(n2, cols) * (t ** 1.6)[..., None]
    img = np.ones((H, W, 3), np.float32) * hx(base)
    img = screen(img, neb * 0.9)
    stars = np.zeros((H, W), np.float32)
    ys, xs = rng.integers(0, H, 2600), rng.integers(0, W, 2600)
    stars[ys, xs] = rng.random(2600) ** 6 * 1.4
    st = np.asarray(Image.fromarray((np.clip(stars, 0, 1) * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(0.8)), np.float32) / 255 * 2.5
    img = screen(img, np.clip(st, 0, 1)[..., None] * np.array([0.9, 0.95, 1.0]))
    for _ in range(14):
        cx, cy, r = rng.uniform(0, 1), rng.uniform(0, 1), rng.uniform(0.002, 0.006)
        d = np.sqrt(((x - cx) * 1.78) ** 2 + (y - cy) ** 2)
        img = screen(img, (np.exp(-(d / r) ** 2) + 0.15 * np.exp(-d / (r * 6)))[..., None] * np.array([1, 0.95, 0.9]))
    return vignette(img, 0.3)


def bg_lowpoly(cols, seed, cells=18, light=False):
    rng = np.random.default_rng(seed)
    im = Image.new('RGB', (W, H))
    dr = ImageDraw.Draw(im)
    nx, ny = cells, int(cells * H / W) + 2
    px = np.zeros((ny + 1, nx + 1, 2))
    for j in range(ny + 1):
        for i in range(nx + 1):
            jx = rng.uniform(-0.38, 0.38) if 0 < i < nx else 0
            jy = rng.uniform(-0.38, 0.38) if 0 < j < ny else 0
            px[j, i] = ((i + jx) * W / nx, (j + jy) * H / ny)
    for j in range(ny):
        for i in range(nx):
            a, b, c, d = px[j, i], px[j, i + 1], px[j + 1, i], px[j + 1, i + 1]
            for tri in ((a, b, c), (b, d, c)):
                cx = sum(p[0] for p in tri) / 3 / W
                cy = sum(p[1] for p in tri) / 3 / H
                t = np.array(np.clip(cx * 0.75 + cy * 0.35 + rng.uniform(-0.06, 0.06), 0, 1))
                col = palette(t, cols) * rng.uniform(0.86, 1.1)
                dr.polygon([tuple(p) for p in tri], fill=tuple(int(np.clip(v, 0, 1) * 255) for v in col))
    img = np.asarray(im, np.float32) / 255
    return vignette(img, 0.15 if light else 0.4)


def bg_hex(base, col, seed):
    y, x = np.mgrid[0:H, 0:W].astype(np.float32)
    s = 58.0
    q = (x * math.sqrt(3) / 3 - y / 3) / s
    r = (2 * y / 3) / s
    cx, cz = q, r
    cy = -cx - cz
    rx, ry, rz = np.round(cx), np.round(cy), np.round(cz)
    dx, dy, dz = np.abs(rx - cx), np.abs(ry - cy), np.abs(rz - cz)
    m1 = (dx > dy) & (dx > dz)
    m2 = (~m1) & (dy > dz)
    m3 = ~(m1 | m2)
    rx = np.where(m1, -ry - rz, rx)
    rz = np.where(m3, -rx - ry, rz)
    px = s * math.sqrt(3) * (rx + rz / 2)
    py = s * 1.5 * rz
    lx, ly = np.abs(x - px), np.abs(y - py)
    e = np.maximum(lx, lx * 0.5 + ly * math.sqrt(3) / 2) / (s * math.sqrt(3) / 2)
    border = np.exp(-((1 - e) / 0.05) ** 2)
    h = (np.sin(rx * 12.9898 + rz * 78.233) * 43758.5453) % 1.0
    fill = (h > 0.84) * 0.30 * (0.6 + 0.4 * np.sin(rx * 0.7 + rz)) * (1 - e * 0.6)
    xx, yy = x / W, y / H
    fall = np.exp(-(((xx - 0.72) * 1.78) ** 2 + (yy - 0.45) ** 2) * 2.2)
    img = np.ones((H, W, 3), np.float32) * hx(base)
    img = screen(img, hx(col) * ((border * 0.7 + fill) * (0.2 + 1.0 * fall))[..., None])
    return vignette(img, 0.45)


def bg_rings(base, col, col2, seed):
    rng = np.random.default_rng(seed)
    x, y = grid()
    cx, cy = 0.68, 0.5
    dx, dy = (x - cx) * 1.78, y - cy
    d = np.sqrt(dx * dx + dy * dy)
    a = (np.arctan2(dy, dx) + math.pi) / (2 * math.pi)
    img = np.ones((H, W, 3), np.float32) * hx(base)
    acc = np.zeros_like(x)
    for k in range(9):
        r0 = 0.08 + k * 0.045 + rng.uniform(-0.01, 0.01)
        wdt = rng.uniform(0.0012, 0.004)
        ring = np.exp(-((d - r0) / wdt) ** 2)
        segs = rng.integers(3, 40)
        dash = ((a * segs + rng.uniform(0, 1)) % 1.0) < rng.uniform(0.35, 0.95)
        arc = (a > rng.uniform(0, 0.3)) & (a < rng.uniform(0.6, 1.0)) if rng.random() < 0.5 else True
        acc += ring * dash * arc * rng.uniform(0.4, 1.0)
    ticks = np.exp(-((d - 0.47) / 0.012) ** 2) * (((a * 120) % 1.0) < 0.15)
    acc += ticks * 0.6
    glow = np.exp(-d * d * 18) * 0.35
    img = screen(img, hx(col) * acc[..., None] * 0.9 + hx(col2) * glow[..., None])
    return vignette(img, 0.4)


def bg_fluid(cols, seed, warp=4.0):
    n1 = noise(H, W, 2, seed, 5)
    n2 = noise(H, W, 2, seed + 3, 5)
    x, y = grid()
    # domain warp through a remap of the base noise
    u = np.clip(x + (n1 - 0.5) * warp * 0.25, 0, 0.999)
    v = np.clip(y + (n2 - 0.5) * warp * 0.25, 0, 0.999)
    n3 = noise(H, W, 3, seed + 5, 5)
    t = n3[(v * (H - 1)).astype(int), (u * (W - 1)).astype(int)]
    t = (t - t.min()) / (t.max() - t.min() + 1e-6)
    img = palette(t, cols)
    veins = np.exp(-((np.sin(t * 40) ) / 0.25) ** 2) * 0.12
    img = screen(img, veins[..., None])
    return vignette(img, 0.25)


def bg_minimal(top, bottom, accent, seed):
    x, y = grid()
    img = vgrad(top, bottom)
    for k in range(3):
        c = 0.25 + k * 0.22
        curve = 0.62 + 0.18 * np.sin(x * 3.2 + k * 1.3) - k * 0.08
        sh = np.clip((y - curve) * 5, 0, 1) * 0.13
        img = img * (1 - sh[..., None]) + hx(accent) * sh[..., None]
    img += (noise(H, W, 300, seed, 1) - 0.5)[..., None] * 0.015
    return img


BACKGROUNDS = [
    # id, name, category, generator
    ('mesh_ocean', '深海蓝', '渐变', lambda: bg_mesh('#050A1A', ['#1E4FD8', '#0EA5E9', '#312E81', '#0B3B8C', '#22D3EE'], 11)),
    ('mesh_aurora', '极光青紫', '渐变', lambda: bg_mesh('#06060F', ['#7C3AED', '#06B6D4', '#10B981', '#4F46E5', '#A855F7'], 21)),
    ('mesh_sunset', '日落橙粉', '渐变', lambda: bg_mesh('#1A0710', ['#F97316', '#EC4899', '#F43F5E', '#FDBA74', '#9333EA'], 31)),
    ('mesh_forest', '森林绿', '渐变', lambda: bg_mesh('#03110B', ['#059669', '#84CC16', '#065F46', '#14B8A6', '#A3E635'], 41)),
    ('mesh_royal', '皇家紫金', '渐变', lambda: bg_mesh('#0C0614', ['#6D28D9', '#F59E0B', '#4C1D95', '#FBBF24', '#7E22CE'], 51)),
    ('mesh_china', '中国红', '渐变', lambda: bg_mesh('#2A0306', ['#DC2626', '#F59E0B', '#991B1B', '#EF4444', '#FCD34D'], 61)),
    ('mesh_ice', '冰川白蓝', '渐变', lambda: bg_mesh('#DCE8F5', ['#93C5FD', '#E0F2FE', '#A5B4FC', '#BAE6FD', '#FFFFFF'], 71, 0.02)),
    ('mesh_sand', '暖沙米白', '渐变', lambda: bg_mesh('#EDE3D3', ['#FDE68A', '#FED7AA', '#E7E5E4', '#FCD9BD', '#FFFFFF'], 81, 0.02)),
    ('bokeh_gold', '金色光斑', '光斑', lambda: bg_bokeh('#1A1206', '#060403', ['#FBBF24', '#F59E0B', '#FDE68A', '#FB923C'], 160, 101)),
    ('bokeh_blue', '蓝色光斑', '光斑', lambda: bg_bokeh('#06112A', '#02040C', ['#60A5FA', '#22D3EE', '#818CF8', '#BFDBFE'], 160, 102)),
    ('bokeh_party', '缤纷光斑', '光斑', lambda: bg_bokeh('#14061C', '#05020A', ['#F472B6', '#60A5FA', '#FBBF24', '#34D399', '#A78BFA'], 180, 103)),
    ('bokeh_festive', '喜庆红金', '喜庆', lambda: bg_bokeh('#7F0A0F', '#2A0204', ['#FCD34D', '#F59E0B', '#FDE68A'], 150, 104)),
    ('rays_blue', '蓝色光束', '光效', lambda: bg_rays('#030814', '#3B82F6', 0.5, -0.08, 201)),
    ('rays_gold', '金色圣光', '光效', lambda: bg_rays('#0F0904', '#F59E0B', 0.5, -0.1, 202)),
    ('rays_stage', '舞台追光', '光效', lambda: bg_rays('#08040F', '#C084FC', 0.2, -0.15, 203)),
    ('grid_synth', '霓虹网格', '科技', lambda: bg_grid('#0B0420', '#2B0A3D', '#E879F9', '#F472B6', 301)),
    ('grid_cyan', '数字地平线', '科技', lambda: bg_grid('#02060F', '#06243A', '#22D3EE', '#38BDF8', 302)),
    ('hex_tech', '六边形科技', '科技', lambda: bg_hex('#030814', '#38BDF8', 303)),
    ('hex_gold', '金色蜂巢', '科技', lambda: bg_hex('#0B0703', '#F59E0B', 304)),
    ('rings_hud', '全息仪表', '科技', lambda: bg_rings('#020611', '#22D3EE', '#1D4ED8', 305)),
    ('rings_violet', '紫色环轨', '科技', lambda: bg_rings('#07030F', '#A78BFA', '#7C3AED', 306)),
    ('silk_blue', '流光丝带·蓝', '线条', lambda: bg_silk('#030614', ['#1D4ED8', '#22D3EE', '#A78BFA'], 401)),
    ('silk_gold', '流光丝带·金', '线条', lambda: bg_silk('#0A0603', ['#B45309', '#FBBF24', '#FDE68A'], 402)),
    ('silk_rainbow', '流光丝带·彩', '线条', lambda: bg_silk('#06040C', ['#EC4899', '#8B5CF6', '#06B6D4', '#10B981'], 403)),
    ('ink_mountain', '水墨山水', '国风', lambda: bg_ink('#F2EEE4', '#2B2B2B', 501, sun=(0.74, 0.28, '#C2302A'))),
    ('ink_blue', '青绿远山', '国风', lambda: bg_ink('#EEF2EC', '#1F4E4A', 502)),
    ('ink_night', '月夜远山', '国风', lambda: bg_ink('#0C1424', '#03060C', 503, sun=(0.25, 0.26, '#F3E6C4'))),
    ('nebula_blue', '星云·蓝紫', '星空', lambda: bg_nebula('#01020A', ['#1E3A8A', '#7C3AED', '#0EA5E9'], 601)),
    ('nebula_warm', '星云·暖橙', '星空', lambda: bg_nebula('#050203', ['#9A3412', '#DB2777', '#F59E0B'], 602)),
    ('lowpoly_blue', '晶体·蓝', '几何', lambda: bg_lowpoly(['#0B1F4D', '#1D4ED8', '#38BDF8', '#0F172A'], 701)),
    ('lowpoly_sunset', '晶体·暮色', '几何', lambda: bg_lowpoly(['#3B0764', '#BE185D', '#F97316', '#1E1B4B'], 702)),
    ('lowpoly_light', '晶体·浅灰', '几何', lambda: bg_lowpoly(['#F8FAFC', '#E2E8F0', '#CBD5E1', '#F1F5F9'], 703, light=True)),
    ('fluid_marble', '流金大理石', '流体', lambda: bg_fluid(['#0B0B0F', '#1F2937', '#B45309', '#FCD34D', '#111827'], 801)),
    ('fluid_ocean', '流体·海洋', '流体', lambda: bg_fluid(['#020617', '#1E3A8A', '#06B6D4', '#E0F2FE', '#0F172A'], 802)),
    ('fluid_candy', '流体·糖果', '流体', lambda: bg_fluid(['#FDF2F8', '#F9A8D4', '#C4B5FD', '#A5F3FC', '#FDF4FF'], 803)),
    ('minimal_white', '简约白', '简约', lambda: bg_minimal('#FAFAFA', '#E5E7EB', '#94A3B8', 901)),
    ('minimal_dark', '简约黑', '简约', lambda: bg_minimal('#18181B', '#09090B', '#3F3F46', 902)),
    ('minimal_navy', '简约藏青', '简约', lambda: bg_minimal('#0F1B33', '#070D1A', '#1E3A5F', 903)),
]


# ------------------------------------------------------------------------------------------------ decorations
def rgba_save(arr, name, thumb=256):
    arr = np.clip(arr, 0, 1)
    im = Image.fromarray((arr * 255).astype(np.uint8), 'RGBA')
    im.save(os.path.join(OUT, 'decor', name + '.png'), optimize=True)
    t = im.copy()
    t.thumbnail((thumb, thumb), Image.LANCZOS)
    t.save(os.path.join(OUT, 'decor', 'thumbs', name + '.png'))
    return im.size


def rgba_from(col, alpha):
    a = np.clip(alpha, 0, 1)
    c = np.ones(a.shape + (3,), np.float32) * hx(col)
    return np.concatenate([c, a[..., None]], -1)


def dec_orb(col, s=800):
    y, x = np.mgrid[0:s, 0:s].astype(np.float32) / s - 0.5
    d = np.sqrt(x * x + y * y)
    a = np.exp(-(d / 0.16) ** 2) * 0.9 + np.exp(-(d / 0.035) ** 2)
    rgb = np.ones((s, s, 3)) * hx(col)
    rgb = rgb * (1 - np.exp(-(d / 0.04) ** 2))[..., None] + np.exp(-(d / 0.04) ** 2)[..., None]
    return np.concatenate([rgb, np.clip(a, 0, 1)[..., None]], -1)


def dec_streak(col, w=1600, h=220):
    y, x = np.mgrid[0:h, 0:w].astype(np.float32)
    x, y = x / w - 0.5, y / h - 0.5
    a = np.exp(-(y / 0.035) ** 2) * np.exp(-(x / 0.28) ** 2) + np.exp(-(y / 0.008) ** 2) * np.exp(-(x / 0.45) ** 2)
    a += np.exp(-((x * 4) ** 2 + (y * 2.2) ** 2) / 0.02) * 0.8
    rgb = np.ones((h, w, 3)) * hx(col)
    core = np.exp(-(y / 0.01) ** 2)[..., None]
    rgb = rgb * (1 - core) + core
    return np.concatenate([rgb, np.clip(a, 0, 1)[..., None]], -1)


def dec_lines_img(w, h, draw_fn, col, glow=6):
    im = Image.new('L', (w, h), 0)
    dr = ImageDraw.Draw(im)
    draw_fn(dr, w, h)
    a = np.asarray(im, np.float32) / 255
    g = np.asarray(im.filter(ImageFilter.GaussianBlur(glow)), np.float32) / 255
    return rgba_from(col, np.clip(a + g * 0.9, 0, 1))


def draw_corners(dr, w, h):
    L, t, m = 120, 6, 10
    for (x, y, sx, sy) in ((m, m, 1, 1), (w - m, m, -1, 1), (m, h - m, 1, -1), (w - m, h - m, -1, -1)):
        dr.line([(x, y), (x + sx * L, y)], fill=255, width=t)
        dr.line([(x, y), (x, y + sy * L)], fill=255, width=t)
        dr.line([(x + sx * (L + 20), y), (x + sx * (L + 50), y)], fill=160, width=2)
    for i in range(12):
        xx = w // 2 - 132 + i * 24
        dr.rectangle([xx, m - 2, xx + 10, m + 3], fill=170)


def draw_divider(dr, w, h):
    cy = h // 2
    for i in range(w):
        f = 1 - abs(i - w / 2) / (w / 2)
        dr.point((i, cy), fill=int(255 * f ** 0.7))
        dr.point((i, cy + 1), fill=int(160 * f ** 0.7))
    dr.polygon([(w // 2, cy - 14), (w // 2 + 14, cy), (w // 2, cy + 14), (w // 2 - 14, cy)], fill=255)
    for k in (1, -1):
        dr.ellipse([w // 2 + k * 40 - 4, cy - 4, w // 2 + k * 40 + 4, cy + 4], fill=230)


def draw_ring(dr, w, h):
    cx, cy = w / 2, h / 2
    rng = np.random.default_rng(5)
    for k, r in enumerate((380, 340, 300, 230, 160)):
        a0 = rng.uniform(0, 360)
        segs = [(a0 + i * 30, a0 + i * 30 + rng.uniform(8, 26)) for i in range(12)] if k % 2 else [(0, 360)]
        for s0, s1 in segs:
            dr.arc([cx - r, cy - r, cx + r, cy + r], s0, s1, fill=255 if k % 2 == 0 else 200, width=4 if k == 0 else 3)
    for i in range(72):
        ang = math.radians(i * 5)
        r0, r1 = 400, 412 if i % 6 else 428
        dr.line([(cx + r0 * math.cos(ang), cy + r0 * math.sin(ang)), (cx + r1 * math.cos(ang), cy + r1 * math.sin(ang))], fill=200, width=2)


def dec_dots(col, w=900, h=560):
    y, x = np.mgrid[0:h, 0:w].astype(np.float32)
    p = 28
    d = np.sqrt((x % p - p / 2) ** 2 + (y % p - p / 2) ** 2)
    dot = np.clip(3.2 - d, 0, 1)
    fall = np.exp(-(((x / w - 0.5) * 1.6) ** 2 + ((y / h - 0.5) * 1.6) ** 2) * 2.5)
    return rgba_from(col, dot * fall)


def dec_brush(col, w=1500, h=380, seed=7):
    rng = np.random.default_rng(seed)
    y, x = np.mgrid[0:h, 0:w].astype(np.float32)
    xn, yn = x / w, y / h
    n = noise(h, w, 30, seed, 3)
    streak = noise(h, w, 2, seed + 1, 2)
    x1 = np.linspace(0, 1, w, dtype=np.float32)
    top = 0.18 + 0.06 * noise(1, w, 40, seed + 2, 3)[0] + 0.05 * np.sin(x1 * 3)
    bot = 0.84 - 0.06 * noise(1, w, 40, seed + 3, 3)[0] - 0.04 * np.cos(x1 * 2.5)
    body = (yn > top[None, :]) & (yn < bot[None, :])
    end = np.clip((xn - 0.02 - 0.05 * n) * 18, 0, 1) * np.clip((0.97 - xn - 0.08 * n) * 10, 0, 1)
    a = body * end * (0.78 + 0.22 * n) * (0.85 + 0.15 * (np.sin(yn * 90 + streak * 20) > -0.6))
    return rgba_from(col, a)


def dec_frame(w=1200, h=720):
    im = Image.new('RGBA', (w, h), (0, 0, 0, 0))
    dr = ImageDraw.Draw(im)
    gold = [(184, 134, 11), (253, 230, 138), (217, 119, 6)]
    for k, inset in enumerate((10, 26)):
        col = gold[k] + (255,)
        dr.rounded_rectangle([inset, inset, w - inset, h - inset], radius=28 - k * 8, outline=col, width=5 if k == 0 else 2)
    for (x, y) in ((40, 40), (w - 40, 40), (40, h - 40), (w - 40, h - 40)):
        dr.ellipse([x - 9, y - 9, x + 9, y + 9], fill=gold[1] + (255,))
    glow = im.filter(ImageFilter.GaussianBlur(6))
    out = Image.alpha_composite(glow, im)
    return np.asarray(out, np.float32) / 255


def dec_glass(w=1000, h=600):
    y, x = np.mgrid[0:h, 0:w].astype(np.float32)
    r = 36
    dx = np.maximum(np.abs(x - w / 2) - (w / 2 - r), 0)
    dy = np.maximum(np.abs(y - h / 2) - (h / 2 - r), 0)
    d = np.sqrt(dx * dx + dy * dy) - r
    inside = np.clip(-d, 0, 1)
    border = np.clip(1.6 - np.abs(d + 1.5), 0, 1)
    hl = np.exp(-(y / h) * 6) * 0.08
    a = inside * (0.10 + hl) + border * 0.45
    return rgba_from('#FFFFFF', a)


def dec_particles(col, w=1400, h=800, seed=9):
    rng = np.random.default_rng(seed)
    im = Image.new('L', (w, h), 0)
    dr = ImageDraw.Draw(im)
    for _ in range(260):
        x, y = rng.uniform(0, w), rng.normal(h / 2, h / 5)
        r = rng.uniform(1, 4.5) if rng.random() < 0.9 else rng.uniform(6, 10)
        dr.ellipse([x - r, y - r, x + r, y + r], fill=int(rng.uniform(120, 255)))
    a = np.asarray(im, np.float32) / 255
    g = np.asarray(im.filter(ImageFilter.GaussianBlur(5)), np.float32) / 255
    return rgba_from(col, np.clip(a + g * 1.4, 0, 1))


def dec_logo(w=512):
    im = Image.new('RGBA', (w, w), (0, 0, 0, 0))
    grad = Image.new('RGBA', (w, w))
    gp = grad.load()
    for yy in range(w):
        for xx in range(0, w, 1):
            t = (xx + yy) / (2 * w)
            c = hx('#2563EB') * (1 - t) + hx('#06B6D4') * t
            gp[xx, yy] = tuple(int(v * 255) for v in c) + (255,)
    mask = Image.new('L', (w, w), 0)
    ImageDraw.Draw(mask).rounded_rectangle([16, 16, w - 16, w - 16], radius=110, fill=255)
    im.paste(grad, (0, 0), mask)
    dr = ImageDraw.Draw(im)
    try:
        f = ImageFont.truetype(os.path.join(ROOT, 'assets', 'fonts', 'Inter-Bold.ttf'), 124)
    except OSError:
        f = ImageFont.load_default()
    dr.text((w / 2, w / 2), 'LOGO', font=f, fill=(255, 255, 255, 255), anchor='mm')
    return np.asarray(im, np.float32) / 255


def dec_seal(w=420):
    im = Image.new('RGBA', (w, w), (0, 0, 0, 0))
    dr = ImageDraw.Draw(im)
    red = (190, 30, 36, 255)
    dr.rounded_rectangle([12, 12, w - 12, w - 12], radius=26, fill=red)
    dr.rounded_rectangle([36, 36, w - 36, w - 36], radius=14, outline=(250, 235, 220, 255), width=8)
    try:
        f = ImageFont.truetype(os.path.join(ROOT, 'assets', 'fonts', 'NotoSansSC-Black.otf'), 120)
        dr.text((w / 2, w / 2 - 6), '匠心\n致远', font=f, fill=(250, 235, 220, 255), anchor='mm', align='center', spacing=-6)
    except OSError:
        pass
    a = np.asarray(im, np.float32) / 255
    n = noise(w, w, 40, 3, 2)
    a[..., 3] *= np.clip(0.75 + n * 0.5, 0, 1)   # worn stamp texture
    return a


def dec_waves(col, w=1600, h=500):
    def draw(dr, w, h):
        for k in range(14):
            pts = [(x, h / 2 + math.sin(x / w * 6.28 * 1.5 + k * 0.35) * (60 + k * 7) + (k - 7) * 6) for x in range(0, w + 1, 8)]
            dr.line(pts, fill=int(120 + 9 * k), width=2)
    return dec_lines_img(w, h, draw, col, glow=4)


def dec_chevrons(col, w=900, h=260):
    def draw(dr, w, h):
        for i in range(6):
            x = 60 + i * 130
            a = int(255 * (0.35 + 0.65 * (i / 5)))
            dr.line([(x, 40), (x + 70, h / 2), (x, h - 40)], fill=a, width=14, joint='curve')
    return dec_lines_img(w, h, draw, col, glow=5)


DECOR = [
    ('orb_blue', '光晕·蓝', '光效', lambda: dec_orb('#3B82F6')),
    ('orb_gold', '光晕·金', '光效', lambda: dec_orb('#F59E0B')),
    ('orb_violet', '光晕·紫', '光效', lambda: dec_orb('#A855F7')),
    ('streak_cyan', '镜头光线·青', '光效', lambda: dec_streak('#22D3EE')),
    ('streak_gold', '镜头光线·金', '光效', lambda: dec_streak('#FBBF24')),
    ('particles_white', '星点粒子', '光效', lambda: dec_particles('#E0F2FE')),
    ('particles_gold', '金色粒子', '光效', lambda: dec_particles('#FCD34D', seed=12)),
    ('hud_corners', '科技角框', '科技', lambda: dec_lines_img(1200, 760, draw_corners, '#22D3EE')),
    ('ring_hud', '全息圆环', '科技', lambda: dec_lines_img(900, 900, draw_ring, '#38BDF8', glow=5)),
    ('dot_panel', '点阵面板', '科技', lambda: dec_dots('#60A5FA')),
    ('chevrons', '箭头引导', '科技', lambda: dec_chevrons('#22D3EE')),
    ('divider_gold', '分隔线·金', '装饰线', lambda: dec_lines_img(1400, 80, draw_divider, '#FBBF24', glow=3)),
    ('divider_white', '分隔线·白', '装饰线', lambda: dec_lines_img(1400, 80, draw_divider, '#FFFFFF', glow=3)),
    ('waves_cyan', '波纹线条', '装饰线', lambda: dec_waves('#22D3EE')),
    ('frame_gold', '金色边框', '边框', dec_frame),
    ('glass_card', '玻璃卡片', '边框', dec_glass),
    ('brush_red', '毛笔笔触·红', '国风', lambda: dec_brush('#B91C1C')),
    ('brush_ink', '毛笔笔触·墨', '国风', lambda: dec_brush('#111111', seed=8)),
    ('seal_red', '印章', '国风', dec_seal),
    ('logo_placeholder', 'Logo 占位', '通用', dec_logo),
]


# ------------------------------------------------------------------------------------------------ presets
def fx(id, name, cat, effect, params, colors, blend='screen', note=''):
    return dict(id=id, name=name, category=cat, effect=effect, fx=params + [0] * (8 - len(params)), colors=colors, blend=blend, note=note)


EFFECTS = [
    fx('flow_ocean', '流光渐变·深海', '渐变流动', 'flow_gradient', [0.6, 0.5, 0.5, 0.6], ['#1E4FD8', '#0EA5E9', '#312E81', '#060B1A'], 'normal'),
    fx('flow_sunset', '流光渐变·落日', '渐变流动', 'flow_gradient', [0.5, 0.6, 0.5, 0.7], ['#F97316', '#EC4899', '#7C3AED', '#14060F'], 'normal'),
    fx('flow_forest', '流光渐变·森林', '渐变流动', 'flow_gradient', [0.4, 0.5, 0.6, 0.6], ['#059669', '#84CC16', '#0E7490', '#03110B'], 'normal'),
    fx('flow_royal', '流光渐变·紫金', '渐变流动', 'flow_gradient', [0.5, 0.5, 0.5, 0.65], ['#7C3AED', '#F59E0B', '#4C1D95', '#0C0614'], 'normal'),
    fx('flow_china', '流光渐变·中国红', '渐变流动', 'flow_gradient', [0.45, 0.5, 0.5, 0.7], ['#DC2626', '#F59E0B', '#7F1D1D', '#1F0204'], 'normal'),
    fx('flow_mint', '流光渐变·薄荷', '渐变流动', 'flow_gradient', [0.5, 0.4, 0.6, 0.5], ['#5EEAD4', '#A5F3FC', '#C4B5FD', '#0B1B24'], 'normal'),
    fx('particles_stars', '星光粒子', '粒子', 'particles', [0.6, 0.8, 0.4, 0.8], ['#E0F2FE', '#93C5FD', '#FFFFFF', '#02040C']),
    fx('particles_gold', '金色光点', '粒子', 'particles', [0.5, 0.7, 0.6, 0.9], ['#FCD34D', '#F59E0B', '#FDE68A', '#0A0603']),
    fx('particles_bokeh', '梦幻光斑', '粒子', 'particles', [0.35, 0.4, 1.2, 0.7], ['#F472B6', '#60A5FA', '#A78BFA', '#08040F']),
    fx('particles_snow', '飘雪', '粒子', 'particles', [0.8, 1.2, 0.3, 0.9], ['#FFFFFF', '#E0F2FE', '#F8FAFC', '#0B1220']),
    fx('particles_fire', '火花', '粒子', 'particles', [1.2, 0.9, 0.35, 1.0], ['#F97316', '#FBBF24', '#EF4444', '#0A0402']),
    fx('particles_dense', '密集星尘', '粒子', 'particles', [0.4, 1.8, 0.2, 0.7], ['#A5F3FC', '#C4B5FD', '#FFFFFF', '#020617']),
    fx('sweep_blue', '科技扫光·蓝', '光效', 'light_sweep', [0.7, 0.6, 0.4, 0.8], ['#3B82F6', '#22D3EE', '#1E40AF', '#030814']),
    fx('sweep_gold', '奢华扫光·金', '光效', 'light_sweep', [0.5, 0.5, 0.5, 0.8], ['#FBBF24', '#FDE68A', '#B45309', '#0A0603']),
    fx('sweep_stage', '舞台光束', '光效', 'light_sweep', [0.9, 0.9, 0.25, 1.0], ['#C084FC', '#F472B6', '#60A5FA', '#06030C']),
    fx('sweep_soft', '柔光流动', '光效', 'light_sweep', [0.3, 0.3, 0.9, 0.5], ['#BAE6FD', '#E0E7FF', '#FDE68A', '#0F172A']),
    fx('aurora_classic', '极光·青紫', '极光波纹', 'aurora', [0.6, 0.6, 0.5, 0.9], ['#2B6CFF', '#00D1C1', '#8A5CFF', '#070B18']),
    fx('aurora_green', '极光·北境', '极光波纹', 'aurora', [0.5, 0.5, 0.6, 1.0], ['#10B981', '#A3E635', '#06B6D4', '#020B0A']),
    fx('aurora_pink', '极光·樱粉', '极光波纹', 'aurora', [0.5, 0.7, 0.5, 0.9], ['#F472B6', '#FB7185', '#C084FC', '#12040C']),
    fx('aurora_gold', '极光·鎏金', '极光波纹', 'aurora', [0.4, 0.5, 0.6, 0.9], ['#F59E0B', '#FDE68A', '#EA580C', '#0C0603']),
    fx('aurora_calm', '静谧波纹', '极光波纹', 'aurora', [0.25, 0.35, 0.8, 0.6], ['#60A5FA', '#93C5FD', '#A5B4FC', '#0B1120']),
    fx('dots_cyan', '数字点阵·青', '点阵', 'dot_grid', [0.6, 0.8, 0.5, 0.9], ['#22D3EE', '#38BDF8', '#0EA5E9', '#020611']),
    fx('dots_matrix', '矩阵波动', '点阵', 'dot_grid', [0.9, 1.4, 0.4, 1.0], ['#4ADE80', '#22C55E', '#86EFAC', '#020A04']),
    fx('dots_gold', '金色点阵', '点阵', 'dot_grid', [0.5, 0.9, 0.6, 0.8], ['#FBBF24', '#F59E0B', '#FDE68A', '#0A0603']),
    fx('dots_mono', '极简点阵', '点阵', 'dot_grid', [0.3, 0.6, 0.4, 0.5], ['#E5E7EB', '#9CA3AF', '#FFFFFF', '#111111']),
    # ---- more procedural effects (parameters: speed, density, size, intensity)
    fx('stars_warp_blue', '星际穿越·蓝', '星空', 'starfield', [0.8, 0.7, 0.5, 0.9], ['#93C5FD', '#E0F2FE', '#FFFFFF', '#020617']),
    fx('stars_warp_gold', '星际穿越·金', '星空', 'starfield', [0.6, 0.6, 0.5, 0.9], ['#FDE68A', '#FBBF24', '#FFFFFF', '#0A0603']),
    fx('plexus_tech', '粒子连线·科技蓝', '连线', 'plexus', [0.5, 0.8, 0.5, 0.8], ['#38BDF8', '#22D3EE', '#E0F2FE', '#030814']),
    fx('plexus_green', '粒子连线·数据绿', '连线', 'plexus', [0.5, 0.9, 0.4, 0.8], ['#4ADE80', '#86EFAC', '#ECFDF5', '#02100A']),
    fx('ribbons_violet', '流光丝带·蓝紫', '丝带', 'waves', [0.5, 0.6, 0.6, 0.9], ['#6366F1', '#A78BFA', '#22D3EE', '#07051A']),
    fx('ribbons_fire', '流光丝带·金红', '丝带', 'waves', [0.5, 0.6, 0.6, 0.9], ['#F59E0B', '#EF4444', '#FDE68A', '#140503']),
    fx('smoke_indigo', '烟雾云海·靛蓝', '烟雾', 'smoke', [0.3, 0.6, 0.8, 0.8], ['#1E3A8A', '#3B82F6', '#93C5FD', '#020617']),
    fx('smoke_warm', '烟雾云海·暖金', '烟雾', 'smoke', [0.3, 0.6, 0.8, 0.8], ['#92400E', '#F59E0B', '#FDE68A', '#0C0603']),
    fx('rays_gold', '圣光光束·金', '光束', 'rays', [0.35, 0.7, 0.6, 0.9], ['#FDE68A', '#F59E0B', '#FFFFFF', '#0A0603']),
    fx('rays_ice', '圣光光束·冰蓝', '光束', 'rays', [0.35, 0.7, 0.6, 0.9], ['#BAE6FD', '#60A5FA', '#FFFFFF', '#030814']),
    fx('grid_cyan', '科技网格·青', '网格', 'grid', [0.5, 0.6, 0.5, 0.9], ['#22D3EE', '#38BDF8', '#0EA5E9', '#020611']),
    fx('grid_violet', '科技网格·紫', '网格', 'grid', [0.5, 0.6, 0.5, 0.9], ['#A855F7', '#E879F9', '#6366F1', '#07030F']),
    fx('ripple_sea', '水波涟漪·海蓝', '水波', 'ripple', [0.5, 0.6, 0.6, 0.9], ['#38BDF8', '#7DD3FC', '#E0F2FE', '#06223A']),
    fx('ripple_sakura', '水波涟漪·樱粉', '水波', 'ripple', [0.45, 0.6, 0.6, 0.8], ['#F9A8D4', '#FBCFE8', '#FFFFFF', '#1A0814']),
    fx('hex_cyan', '六边形脉冲·青', '蜂巢', 'hexgrid', [0.6, 0.6, 0.5, 0.9], ['#22D3EE', '#67E8F9', '#0EA5E9', '#020B10']),
    fx('hex_amber', '六边形脉冲·琥珀', '蜂巢', 'hexgrid', [0.6, 0.6, 0.5, 0.9], ['#F59E0B', '#FCD34D', '#EA580C', '#0C0603']),
    fx('confetti_party', '彩纸庆典', '庆典', 'confetti', [0.8, 0.8, 0.5, 1.0], ['#F472B6', '#60A5FA', '#FBBF24', '#0B0615']),
    fx('confetti_gold', '金色花瓣', '庆典', 'confetti', [0.6, 0.7, 0.5, 0.9], ['#FDE68A', '#F59E0B', '#FCA5A5', '#140805']),
    fx('stream_green', '数据流·绿', '数据流', 'datastream', [0.8, 0.8, 0.4, 0.9], ['#4ADE80', '#22C55E', '#BBF7D0', '#020A04']),
    fx('stream_blue', '数据流·蓝', '数据流', 'datastream', [0.8, 0.8, 0.4, 0.9], ['#60A5FA', '#38BDF8', '#DBEAFE', '#020611']),
]


def mo(id, name, desc, enter='fade', in_dur=0.8, loop='none', speed=1.0, amount=0.5, exit_='none', out_dur=0.6, icon='sparkles'):
    return dict(id=id, name=name, desc=desc, anim_in=enter, in_dur=in_dur, loop=loop, loop_speed=speed, loop_amount=amount, anim_out=exit_, out_dur=out_dur, icon=icon)


MOTIONS = [
    mo('elegant_rise', '优雅浮现', '轻柔上滑淡入，之后缓慢漂浮', 'slide_up', 1.2, 'float', 0.5, 0.3, icon='arrow_up'),
    mo('fade_breathe', '淡入呼吸', '淡入后轻微缩放呼吸，适合 Logo', 'fade', 1.0, 'breathe', 0.6, 0.35, icon='heart_pulse'),
    mo('tech_shine', '科技扫光', '模糊入场 + 周期扫光，适合标题', 'blur', 1.0, 'shine', 0.8, 0.6, icon='zap'),
    mo('typewriter', '逐字打出', '文字逐字出现，像打字机', 'typewriter', 2.2, 'none', icon='keyboard'),
    mo('zoom_pop', '放大登场', '从小放大出现，干脆有力', 'zoom', 0.7, 'none', icon='maximize'),
    mo('slide_left', '左侧滑入', '从左侧滑入并停留', 'slide_left', 1.0, 'none', icon='arrow_right'),
    mo('slide_right', '右侧滑入', '从右侧滑入并停留', 'slide_right', 1.0, 'none', icon='arrow_left'),
    mo('drop_in', '从上落下', '自上而下落入', 'slide_down', 1.0, 'none', icon='arrow_down'),
    mo('marquee', '跑马灯', '在框内持续横向滚动，适合长标语', 'fade', 0.6, 'marquee', 0.6, 0.5, icon='move_horizontal'),
    mo('pulse_glow', '明暗脉动', '持续明暗变化，吸引注意', 'fade', 0.8, 'pulse', 0.8, 0.5, icon='activity'),
    mo('gentle_sway', '轻摇', '左右轻微摇摆，活泼', 'fade', 0.8, 'sway', 0.6, 0.4, icon='waves'),
    mo('slow_spin', '缓慢旋转', '持续旋转，适合光环、圆形装饰', 'fade', 1.0, 'rotate', 0.15, 0.5, icon='rotate_cw'),
    mo('float_only', '持续漂浮', '无入场，持续上下漂浮', 'none', 0.0, 'float', 0.5, 0.45, icon='cloud'),
    mo('cinematic', '电影感', '长时间模糊淡入，沉稳大气', 'blur', 2.0, 'none', icon='clapperboard'),
    mo('in_out', '入场 + 出场', '淡入上滑入场，结束前淡出', 'slide_up', 1.0, 'none', exit_='fade', out_dur=0.8, icon='arrow_up_down'),
    mo('rise_shine', '上滑 + 扫光', '上滑入场，之后周期扫光，适合主标题', 'slide_up', 1.1, 'shine', 0.7, 0.6, icon='zap'),
    mo('zoom_breathe', '放大 + 呼吸', '缓缓放大出现，之后轻微呼吸', 'zoom', 1.2, 'breathe', 0.5, 0.3, icon='heart_pulse'),
    mo('blur_float', '模糊淡入 + 漂浮', '模糊淡入，持续轻轻漂浮，沉稳大气', 'blur', 1.6, 'float', 0.4, 0.35, icon='cloud'),
    mo('left_sway', '左滑入 + 轻摇', '从左侧滑入，停留后轻摇', 'slide_left', 1.0, 'sway', 0.5, 0.3, icon='waves'),
    mo('pop_pulse', '弹出 + 脉动', '快速放大弹出，之后明暗脉动，吸引注意', 'zoom', 0.6, 'pulse', 0.9, 0.5, icon='activity'),
    mo('type_shine', '打字机 + 扫光', '逐字打出，完成后扫光', 'typewriter', 2.0, 'shine', 0.6, 0.5, icon='keyboard'),
    mo('still', '静止（清除动画）', '去掉所有动画', 'none', 0.0, 'none', icon='circle_slash'),
]


def ts(id, name, cat, font, weight, color, sample='欢迎莅临', gradient=None, stroke=0, stroke_color='#00000000', shadow=0,
       shadow_color='#00000000', dx=0, dy=0, spacing=0, size=120, loop=None, english=False):
    d = dict(id=id, name=name, category=cat, sample=sample, font=font, weight=weight, color=color, size=size,
             letter_spacing=spacing, stroke=stroke, stroke_color=stroke_color, shadow=shadow, shadow_color=shadow_color,
             shadow_dx=dx, shadow_dy=dy)
    if gradient:
        d['gradient'] = True
        d['color2'] = gradient
    if loop:
        d['loop'] = loop
    return d


TEXTSTYLES = [
    ts('gold_luxe', '鎏金大字', '金属质感', 'Noto Sans SC', 900, '#FFF3C4', gradient='#C8902E', shadow=18, shadow_color='#00000099', dy=6, spacing=6, loop='shine'),
    ts('silver_tech', '科技银', '金属质感', 'Noto Sans SC', 800, '#FFFFFF', gradient='#9AA7B8', shadow=10, shadow_color='#00000080', dy=4, spacing=8),
    ts('rose_gold', '玫瑰金', '金属质感', 'Noto Sans SC', 700, '#FFE4E1', gradient='#D8A28F', shadow=12, shadow_color='#00000070', dy=4, spacing=6),
    ts('neon_cyan', '霓虹青光', '霓虹发光', 'Noto Sans SC', 700, '#E0FFFF', shadow=28, shadow_color='#22D3EEE6', spacing=4, loop='pulse'),
    ts('neon_pink', '霓虹粉光', '霓虹发光', 'Noto Sans SC', 700, '#FFE4F3', shadow=28, shadow_color='#F472B6E6', spacing=4, loop='pulse'),
    ts('neon_violet', '霓虹紫光', '霓虹发光', 'Noto Sans SC', 700, '#F3E8FF', shadow=30, shadow_color='#A855F7E6', spacing=4),
    ts('china_red', '中国红·金边', '国风', 'Noto Sans SC', 900, '#E8262D', gradient='#A3121A', stroke=5, stroke_color='#FCD34D', shadow=14, shadow_color='#00000080', dy=5),
    ts('brush_ink', '毛笔书法', '国风', 'Ma Shan Zheng', 400, '#1A1A1A', shadow=6, shadow_color='#00000033', dy=2, sample='厚德载物'),
    ts('brush_gold', '金色书法', '国风', 'Ma Shan Zheng', 400, '#FDE68A', gradient='#D49A2A', shadow=14, shadow_color='#00000099', dy=4, sample='宁静致远'),
    ts('xingshu', '行书飘逸', '国风', 'Zhi Mang Xing', 400, '#F5F0E6', shadow=10, shadow_color='#00000088', dy=3, sample='山高水长'),
    ts('song_elegant', '典雅宋体', '国风', 'ZCOOL XiaoWei', 400, '#F7F3EA', spacing=14, shadow=8, shadow_color='#00000066', dy=3, sample='匠心传承'),
    ts('display_bold', '黄油粗黑', '创意标题', 'ZCOOL QingKe HuangYou', 400, '#FFFFFF', gradient='#FFD166', stroke=6, stroke_color='#1E1B4B', shadow=0),
    ts('pop_outline', '描边白字', '创意标题', 'Noto Sans SC', 900, '#FFFFFF', stroke=8, stroke_color='#1D4ED8', shadow=16, shadow_color='#1E3A8AAA', dy=8),
    ts('sunset_grad', '落日渐变', '渐变', 'Noto Sans SC', 900, '#FDBA74', gradient='#EC4899', shadow=14, shadow_color='#00000080', dy=5),
    ts('ocean_grad', '海洋渐变', '渐变', 'Noto Sans SC', 900, '#A5F3FC', gradient='#2563EB', shadow=14, shadow_color='#00000080', dy=5),
    ts('aurora_grad', '极光渐变', '渐变', 'Noto Sans SC', 800, '#86EFAC', gradient='#8B5CF6', shadow=14, shadow_color='#00000080', dy=5),
    ts('ice_white', '冰晶白', '简约', 'Noto Sans SC', 700, '#FFFFFF', gradient='#BFDBFE', shadow=10, shadow_color='#1E3A8A99', dy=3, spacing=10),
    ts('thin_wide', '极简细体', '简约', 'Noto Sans SC', 300, '#FFFFFFE6', spacing=24, sample='简约 · 设计'),
    ts('dark_on_light', '深色正文', '简约', 'Noto Sans SC', 700, '#111827', spacing=4, sample='欢迎参观'),
    ts('en_cinema', 'CINEMA 电影标题', '英文', 'Cinzel', 700, '#F5E7C6', gradient='#C9A35B', spacing=18, shadow=12, shadow_color='#00000099', dy=4, sample='GRAND OPENING', english=True),
    ts('en_bebas', 'BEBAS 海报体', '英文', 'Bebas Neue', 400, '#FFFFFF', spacing=12, shadow=10, shadow_color='#00000080', dy=4, sample='INNOVATION 2026', english=True),
    ts('en_scifi', 'SCI-FI 未来感', '英文', 'Orbitron', 800, '#E0FFFF', shadow=24, shadow_color='#22D3EECC', spacing=10, sample='FUTURE TECH', english=True),
    ts('en_serif', 'Elegant 衬线', '英文', 'Playfair Display', 700, '#FFFFFF', spacing=4, shadow=10, shadow_color='#00000080', dy=3, sample='Welcome', english=True),
    ts('subtitle_caps', 'WELCOME 副标题', '英文', 'Inter', 500, '#FFFFFFB3', spacing=16, size=44, sample='WELCOME TO THE EXHIBITION HALL', english=True),
    ts('holo_blue', '全息蓝紫', '渐变', 'Noto Sans SC', 800, '#A5F3FC', gradient='#A78BFA', shadow=26, shadow_color='#6366F1CC', spacing=6, loop='shine'),
    ts('ember_fire', '烈焰渐变', '渐变', 'Noto Sans SC', 900, '#FEF08A', gradient='#EF4444', shadow=18, shadow_color='#7F1D1D99', dy=5, spacing=4),
    ts('emerald_grad', '翡翠渐变', '渐变', 'Noto Sans SC', 800, '#D1FAE5', gradient='#10B981', shadow=14, shadow_color='#06402B99', dy=4, spacing=6),
    ts('candy_pop', '糖果描边', '创意标题', 'ZCOOL QingKe HuangYou', 400, '#FFFFFF', gradient='#FBCFE8', stroke=7, stroke_color='#DB2777', shadow=14, shadow_color='#83184399', dy=7),
    ts('en_orbitron_gold', 'ORBITRON 金', '英文', 'Orbitron', 800, '#FEF3C7', gradient='#F59E0B', shadow=20, shadow_color='#B4530999', spacing=10, sample='NEW ERA', english=True),
    ts('en_cinzel_white', 'CINZEL 白金', '英文', 'Cinzel', 600, '#FFFFFF', gradient='#E5E7EB', spacing=20, shadow=10, shadow_color='#00000080', dy=3, sample='GRAND GALA', english=True),
]


def main():
    only = sys.argv[1] if len(sys.argv) > 1 else None
    for d in ('backgrounds', 'backgrounds/thumbs', 'decor', 'decor/thumbs'):
        os.makedirs(os.path.join(OUT, d), exist_ok=True)
    lib = dict(version=1, backgrounds=[], decor=[])
    for id, name, cat, gen in BACKGROUNDS:
        fn = 'bg_' + id
        if not only or only == 'bg' or fn in only.split(','):
            print('background', fn, flush=True)
            save_jpg(gen(), fn)
        lib['backgrounds'].append(dict(id=fn, name=name, category=cat, file='backgrounds/%s.jpg' % fn, thumb='backgrounds/thumbs/%s.jpg' % fn))
    for id, name, cat, gen in DECOR:
        fn = 'dec_' + id
        p = os.path.join(OUT, 'decor', fn + '.png')
        if not only or only in ('decor', fn) or not os.path.exists(p):
            print('decor', fn, flush=True)
            size = rgba_save(gen(), fn)
        else:
            size = Image.open(p).size
        lib['decor'].append(dict(id=fn, name=name, category=cat, file='decor/%s.png' % fn, thumb='decor/thumbs/%s.png' % fn, w=size[0], h=size[1]))
    with open(os.path.join(OUT, 'library.json'), 'w', encoding='utf-8') as f:
        json.dump(lib, f, ensure_ascii=False, indent=1)
    with open(os.path.join(OUT, 'effects.json'), 'w', encoding='utf-8') as f:
        json.dump(dict(version=1, effects=EFFECTS), f, ensure_ascii=False, indent=1)
    with open(os.path.join(OUT, 'motions.json'), 'w', encoding='utf-8') as f:
        json.dump(dict(version=1, motions=MOTIONS), f, ensure_ascii=False, indent=1)
    with open(os.path.join(OUT, 'textstyles.json'), 'w', encoding='utf-8') as f:
        json.dump(dict(version=1, styles=TEXTSTYLES), f, ensure_ascii=False, indent=1)
    print('library: %d backgrounds, %d decor, %d effects, %d motions, %d text styles' %
          (len(lib['backgrounds']), len(lib['decor']), len(EFFECTS), len(MOTIONS), len(TEXTSTYLES)))


if __name__ == '__main__':
    main()
