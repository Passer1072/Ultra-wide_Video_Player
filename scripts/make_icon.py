"""Generate res/app.ico (and a 512px PNG) for UltraWall Studio using only the standard library.

Design: dark rounded tile, three "walls" in perspective (left/right slanted, center wide),
center wall carries the accent gradient (ice blue -> cyan), side walls a dimmer tint.
"""
import math, struct, zlib, sys, os

def lerp(a, b, t): return a + (b - a) * t

def sd_round_box(px, py, cx, cy, hw, hh, r):
    qx = abs(px - cx) - hw + r
    qy = abs(py - cy) - hh + r
    ox, oy = max(qx, 0.0), max(qy, 0.0)
    return math.hypot(ox, oy) + min(max(qx, qy), 0.0) - r

def sd_quad(px, py, pts):
    # signed distance to convex polygon (approx: max of edge half-planes)
    d = -1e9
    n = len(pts)
    for i in range(n):
        x0, y0 = pts[i]; x1, y1 = pts[(i + 1) % n]
        ex, ey = x1 - x0, y1 - y0
        l = math.hypot(ex, ey)
        nx, ny = ey / l, -ex / l
        d = max(d, (px - x0) * nx + (py - y0) * ny)
    return d

def cover(d, aa):
    return min(max(0.5 - d / aa, 0.0), 1.0)

def render(size):
    S = size
    ss = 4 if S <= 64 else 2
    buf = bytearray(S * S * 4)
    aa = 1.0
    # geometry in a 0..1 unit square
    left = [(0.17, 0.33), (0.31, 0.38), (0.31, 0.62), (0.17, 0.67)]
    right = [(0.69, 0.38), (0.83, 0.33), (0.83, 0.67), (0.69, 0.62)]
    center = [(0.335, 0.38), (0.665, 0.38), (0.665, 0.62), (0.335, 0.62)]
    for y in range(S):
        for x in range(S):
            acc = [0.0, 0.0, 0.0, 0.0]
            for sy in range(ss):
                for sx in range(ss):
                    u = (x + (sx + 0.5) / ss) / S
                    v = (y + (sy + 0.5) / ss) / S
                    px = u * S; py = v * S
                    # tile
                    d = sd_round_box(px, py, S / 2, S / 2, S * 0.46, S * 0.46, S * 0.2)
                    a_tile = cover(d, aa)
                    if a_tile <= 0: continue
                    # background gradient (deep navy -> ink)
                    r = lerp(0.07, 0.03, v); g = lerp(0.10, 0.05, v); b = lerp(0.18, 0.09, v)
                    # subtle top highlight
                    r += 0.05 * (1 - v) ** 3; g += 0.06 * (1 - v) ** 3; b += 0.09 * (1 - v) ** 3
                    # walls
                    for poly, kind in ((left, 0), (right, 0), (center, 1)):
                        pp = [(qx * S, qy * S) for qx, qy in poly]
                        dd = sd_quad(px, py, pp)
                        cov = cover(dd, aa * 0.9)
                        if cov <= 0: continue
                        if kind == 1:
                            t = (u - 0.335) / 0.33
                            cr, cg, cb = lerp(0.36, 0.20, t), lerp(0.62, 0.90, t), lerp(1.00, 0.95, t)
                        else:
                            cr, cg, cb = 0.24, 0.38, 0.62
                        r = lerp(r, cr, cov); g = lerp(g, cg, cov); b = lerp(b, cb, cov)
                    # floor glow under the center wall
                    glow = math.exp(-(((u - 0.5) / 0.22) ** 2 + ((v - 0.70) / 0.05) ** 2))
                    r += 0.10 * glow; g += 0.25 * glow; b += 0.32 * glow
                    acc[0] += min(r, 1) * a_tile; acc[1] += min(g, 1) * a_tile; acc[2] += min(b, 1) * a_tile; acc[3] += a_tile
            n = ss * ss
            a = acc[3] / n
            i = (y * S + x) * 4
            if a > 0:
                buf[i] = int(round(acc[0] / n / a * 255)); buf[i + 1] = int(round(acc[1] / n / a * 255))
                buf[i + 2] = int(round(acc[2] / n / a * 255)); buf[i + 3] = int(round(a * 255))
    return bytes(buf)

def png(size, rgba):
    raw = b''.join(b'\x00' + rgba[y * size * 4:(y + 1) * size * 4] for y in range(size))
    def chunk(t, d): return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
    return b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', size, size, 8, 6, 0, 0, 0)) + \
        chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b'')

def main(out_dir):
    sizes = [16, 20, 24, 32, 40, 48, 64, 128, 256]
    images = [png(s, render(s)) for s in sizes]
    hdr = struct.pack('<HHH', 0, 1, len(sizes))
    off = 6 + 16 * len(sizes)
    entries = b''
    for s, data in zip(sizes, images):
        entries += struct.pack('<BBBBHHII', s % 256, s % 256, 0, 0, 1, 32, len(data), off)
        off += len(data)
    with open(os.path.join(out_dir, 'app.ico'), 'wb') as f:
        f.write(hdr + entries + b''.join(images))
    with open(os.path.join(out_dir, 'app_256.png'), 'wb') as f:
        f.write(images[-1])
    print('icon written')

if __name__ == '__main__':
    main(sys.argv[1] if len(sys.argv) > 1 else '.')
