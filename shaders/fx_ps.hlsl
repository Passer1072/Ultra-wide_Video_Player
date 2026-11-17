#include "common.hlsli"
// Procedural wall effects. Stateless: everything is a function of time.
// g_p0 = (mode, time, speed, density)   g_p1 = (size, intensity, width_px, height_px)
// g_color, g_color2, g_p2, g_p3 = palette colours (rgba)   g_yuv_r.x = opacity
// g_yuv_g = (offset x, offset y, quad w, quad h) when the quad drawn is not the effect's own rectangle (joined regions:
// the effect keeps the coordinates of its rectangle g_p1.zw while a larger / shifted quad is drawn); zero otherwise
float hash21(float2 p) { p = frac(p * float2(123.34, 456.21)); p += dot(p, p + 45.32); return frac(p.x * p.y); }
float2 hash22(float2 p) { float n = hash21(p); return float2(n, hash21(p + n + 17.17)); }
float noise(float2 p) {
    float2 i = floor(p), f = frac(p);
    float2 u = f * f * (3 - 2 * f);
    return lerp(lerp(hash21(i), hash21(i + float2(1, 0)), u.x), lerp(hash21(i + float2(0, 1)), hash21(i + float2(1, 1)), u.x), u.y);
}
float fbm(float2 p) { float a = 0.5, s = 0; for (int i = 0; i < 5; i++) { s += a * noise(p); p = p * 2.03 + 11.7; a *= 0.5; } return s; }

float seg_dist(float2 p, float2 a, float2 b) { float2 pa = p - a, ba = b - a; float h = saturate(dot(pa, ba) / max(dot(ba, ba), 1e-6)); return length(pa - ba * h); }
float2 rot2(float2 p, float a) { float c = cos(a), s = sin(a); return float2(c * p.x - s * p.y, s * p.x + c * p.y); }
float2 fmod2(float2 a, float2 b) { return a - b * floor(a / b); }
float hexd(float2 p) { p = abs(p); return max(dot(p, normalize(float2(1, 1.7320508))), p.x); }

float3 palette(float t) {
    t = frac(t);
    float3 c0 = g_color.rgb, c1 = g_color2.rgb, c2 = g_p2.rgb;
    if (t < 0.333) return lerp(c0, c1, smoothstep(0, 1, t * 3));
    if (t < 0.666) return lerp(c1, c2, smoothstep(0, 1, (t - 0.333) * 3));
    return lerp(c2, c0, smoothstep(0, 1, (t - 0.666) * 3));
}

float4 main(VSOut i) : SV_Target {
    int mode = (int)(g_p0.x + 0.5);
    float time = g_p0.y * g_p0.z;
    float density = g_p0.w, size = g_p1.x, inten = g_p1.y;
    float2 px = g_yuv_g.z > 0.5 ? i.local * g_yuv_g.zw + g_yuv_g.xy : i.local * g_p1.zw;   // pixel position inside the rect
    float2 q = px / 1080.0;                      // height-normalised coords
    float3 base = g_p3.rgb;                      // background colour
    float3 col = base;
    float alpha = 1;

    if (mode == 0) {            // flowing mesh gradient
        float2 p = q * (0.8 + density);
        float2 w = float2(fbm(p + time * 0.05), fbm(p + 5.2 - time * 0.04));
        float n = fbm(p + 2.5 * w + time * 0.03);
        col = palette(n * 1.2 + time * 0.02);
        col = lerp(base, col, saturate(0.35 + inten * 0.6));
    } else if (mode == 1) {     // bokeh particles drifting up
        float cell = lerp(0.22, 0.06, saturate(density * 0.5));
        float3 acc = 0;
        [unroll] for (int layer = 0; layer < 3; layer++) {
            float sc = cell * (1.0 + layer * 0.7);
            float2 pp = q / sc + float2(layer * 7.3, time * (0.15 + 0.08 * layer) / sc * 0.2);
            float2 ip = floor(pp);
            [unroll] for (int y = -1; y <= 1; y++) [unroll] for (int x = -1; x <= 1; x++) {
                float2 c = ip + float2(x, y);
                float2 h = hash22(c + layer * 31.0);
                float2 pos = c + 0.5 + (h - 0.5) * 0.8 + float2(sin(time * 0.6 + h.x * 6.28) * 0.15, 0);
                float r = (0.08 + 0.25 * h.y) * (0.4 + size) / (1.0 + layer * 0.4);
                float d = length(pp - pos);
                float tw = 0.6 + 0.4 * sin(time * (1.0 + h.x * 2) + h.y * 6.28);
                float glow = smoothstep(r, r * 0.25, d) * tw;
                acc += palette(h.x + layer * 0.21) * glow * (1.0 - layer * 0.25);
            }
        }
        col = base + acc * inten * 1.2;
    } else if (mode == 2) {     // moving light bands
        float a = q.x * 0.9 - q.y * 0.45;
        float t = time * 0.25;
        float3 acc = 0;
        [unroll] for (int k = 0; k < 4; k++) {
            float ph = frac(a * (0.6 + density * 0.4) - t * (0.5 + k * 0.13) + k * 0.27);
            float band = smoothstep(0.0, 0.5, ph) * smoothstep(1.0, 0.5, ph);
            band = pow(band, lerp(30.0, 4.0, saturate(size)));
            acc += palette(k * 0.27 + 0.1) * band;
        }
        col = base + acc * inten * 1.4;
    } else if (mode == 3) {     // aurora ribbons
        float3 acc = 0;
        [unroll] for (int k = 0; k < 5; k++) {
            float fk = k;
            float y0 = 0.25 + fk * 0.12 + 0.08 * sin(q.x * (1.5 + density) + time * (0.3 + 0.05 * fk) + fk);
            y0 += 0.05 * fbm(float2(q.x * 2.0 + fk, time * 0.1));
            float d = abs(q.y - y0);
            float w = 0.02 + 0.06 * size;
            float g = exp(-d * d / (w * w)) + 0.35 * exp(-d / (w * 4));
            acc += palette(fk * 0.19 + q.x * 0.1 + time * 0.01) * g * (0.5 + 0.5 * sin(q.x * 3 + time * 0.5 + fk));
        }
        col = base + acc * inten * 0.8;
    } else if (mode == 4) {     // dot matrix wave
        float pitch = lerp(48.0, 14.0, saturate(density * 0.5));
        float2 g = px / pitch;
        float2 c = floor(g) + 0.5;
        float2 cp = c * pitch / 1080.0;
        float wave = 0.5 + 0.5 * sin(cp.x * 6.0 - time * 1.5 + sin(cp.y * 4.0 + time * 0.7) * 2.0);
        float r = (0.12 + 0.25 * wave * (0.5 + size)) ;
        float d = length(g - c);
        float dot_ = smoothstep(r, r - 0.06, d);
        col = base + palette(cp.x * 0.3 + time * 0.03) * dot_ * (0.25 + 0.75 * wave) * inten * 1.3;
    } else if (mode == 6) {     // starfield warp: streaks flying out of the centre
        float2 uv = (px - 0.5 * g_p1.zw) / 1080.0;
        float a = atan2(uv.y, uv.x);
        float3 acc = 0;
        [unroll] for (int l = 0; l < 3; l++) {
            float sectors = lerp(70.0, 260.0, saturate(density * 0.5)) * (1.0 + l * 0.37);
            float s0 = floor((a / 6.2831853 + 0.5) * sectors + l * 0.31);
            float h = hash21(float2(s0, 1.7 + l)), h2 = hash21(float2(s0, 9.1 + l));
            float rr = frac(h2 + time * (0.10 + 0.25 * h));
            float sr = rr * rr * 1.6;
            float ang = ((s0 + 0.5 - l * 0.31) / sectors - 0.5) * 6.2831853;
            float2 dir = float2(cos(ang), sin(ang));
            float len = 0.01 + sr * 0.12 * (0.4 + size);
            float d = seg_dist(uv, dir * (sr - len), dir * sr);
            float w = 0.0009 + 0.0022 * sr;
            acc += palette(h + l * 0.2) * exp(-d * d / (w * w)) * smoothstep(0.02, 0.25, sr);
        }
        float core = exp(-dot(uv, uv) * 30.0) * 0.25;
        col = base + (acc * 1.3 + palette(0.1) * core) * inten;
    } else if (mode == 7) {     // plexus: drifting nodes joined by lines
        float cs = lerp(0.24, 0.09, saturate(density * 0.5));
        float2 g = q / cs;
        float2 ip = floor(g);
        float3 acc = 0;
        [unroll] for (int y = -1; y <= 1; y++) [unroll] for (int x = -1; x <= 1; x++) {
            float2 c = ip + float2(x, y);
            float2 hc = hash22(c);
            float2 pc = c + 0.5 + 0.38 * float2(sin(time * (0.35 + hc.x * 0.5) + hc.y * 6.28), cos(time * (0.3 + hc.y * 0.5) + hc.x * 6.28));
            float dn = length(g - pc);
            acc += palette(hc.x) * smoothstep(0.09 * (0.6 + size), 0.0, dn) * 1.4;
            [unroll] for (int k = 0; k < 3; k++) {
                float2 o = k == 0 ? float2(1, 0) : (k == 1 ? float2(0, 1) : float2(1, 1));
                float2 c2 = c + o;
                float2 h2 = hash22(c2);
                float2 p2 = c2 + 0.5 + 0.38 * float2(sin(time * (0.35 + h2.x * 0.5) + h2.y * 6.28), cos(time * (0.3 + h2.y * 0.5) + h2.x * 6.28));
                float L = length(p2 - pc);
                float dl = seg_dist(g, pc, p2);
                float wl = 0.012 + 0.01 * size;
                acc += palette((hc.x + h2.x) * 0.5) * exp(-dl * dl / (wl * wl)) * saturate(1.5 - L * 0.9) * 0.55;
            }
        }
        col = base + acc * inten;
    } else if (mode == 8) {     // flowing silk lines
        float3 acc = 0;
        float amp = 0.16 + 0.1 * saturate(size);
        [loop] for (int k = 0; k < 28; k++) {
            float f = k / 27.0;
            float y0 = 0.5 + amp * sin(q.x * (1.1 + density * 0.6) + time * 0.35 + f * 2.4)
                     + 0.06 * sin(q.x * 3.3 - time * 0.27 + f * 5.0) + (f - 0.5) * (0.22 + 0.35 * saturate(size));
            float d = q.y - y0;
            float w = 0.0026;
            float g = exp(-d * d / (w * w)) + 0.18 * exp(-d * d / (w * w * 40.0));
            acc += palette(f * 0.8 + q.x * 0.04 + time * 0.01) * g * (0.35 + 0.65 * pow(sin(q.x * 1.3 + f * 3.0 + time * 0.2) * 0.5 + 0.5, 2));
        }
        col = base + acc * inten * 0.6;
    } else if (mode == 9) {     // smoke / fog drifting
        float2 p = q * (1.0 + density * 1.2);
        float n1 = fbm(p + float2(time * 0.035, time * 0.012));
        float n2 = fbm(p * 1.8 + n1 * 2.2 - float2(time * 0.025, -time * 0.01));
        float f = smoothstep(0.30 - 0.15 * size, 0.85, n2);
        col = lerp(base, palette(n1 * 0.8 + time * 0.008), saturate(f * (0.4 + inten * 0.7)));
    } else if (mode == 10) {    // light rays from above with floating dust
        float cx = 0.5 * g_p1.z / 1080.0;
        float2 d = q - float2(cx, -0.25);
        float ang = atan2(d.x, d.y), r = length(d);
        float rays = 0;
        [unroll] for (int k = 0; k < 5; k++)
            rays += pow(saturate(0.5 + 0.5 * sin(ang * (7.0 + k * 4.7) * (0.6 + density * 0.6) + time * (0.15 + 0.06 * k) + k * 1.7)), 5.0 + (1.0 - saturate(size)) * 12.0) * (0.7 - k * 0.1);
        rays *= exp(-r * (0.9 - 0.3 * saturate(size)));
        float2 dp = q * 60.0 + float2(0, time * 3.0);
        float2 dc = floor(dp);
        float dust = step(0.985, hash21(dc)) * smoothstep(0.35, 0.0, length(frac(dp) - 0.5)) * exp(-r * 0.6);
        col = base + palette(0.15 + ang * 0.05) * (rays * 1.3 + dust * 0.8) * inten + palette(0.0) * exp(-r * r * 6.0) * 0.4 * inten;
    } else if (mode == 11) {    // tech horizon grid moving towards the viewer
        float hz = 0.52;
        float cx = 0.5 * g_p1.z / 1080.0;
        float3 acc = palette(0.0) * exp(-pow((q.y - hz) / (0.05 + 0.05 * size), 2.0)) * 0.9;
        if (q.y > hz) {
            float z = 1.0 / (q.y - hz + 0.001);
            float u = (q.x - cx) * z * (0.35 + density * 0.3);
            float v = z * 0.25 + time * 0.8;
            float fu = fwidth(u), fv = fwidth(v);
            float lu = 1.0 - smoothstep(fu * 0.5, fu * 1.8, abs(frac(u + 0.5) - 0.5));
            float lv = 1.0 - smoothstep(fv * 0.5, fv * 1.8, abs(frac(v + 0.5) - 0.5));
            float fade = saturate((q.y - hz) * 3.0);
            acc += palette(0.33 + q.x * 0.03) * max(lu, lv) * fade;
        } else {
            acc += palette(0.66) * 0.12 * (1.0 - q.y / hz);
        }
        col = base + acc * inten;
    } else if (mode == 12) {    // water ripples spreading from random points
        float cs = lerp(0.6, 0.22, saturate(density * 0.5));
        float2 g = q / cs;
        float2 ip = floor(g);
        float3 acc = 0;
        [unroll] for (int y = -1; y <= 1; y++) [unroll] for (int x = -1; x <= 1; x++) {
            float2 c = ip + float2(x, y);
            float2 h = hash22(c);
            float ph = frac(time * (0.12 + h.x * 0.12) + h.y);
            float2 ctr = c + 0.5 + (h - 0.5) * 0.6;
            float d = length(g - ctr);
            float rr = ph * (1.2 + size);
            float ring = exp(-pow((d - rr) / (0.03 + 0.03 * size), 2.0)) * (1.0 - ph) * (1.0 - ph);
            acc += palette(h.x + ph * 0.2) * ring;
        }
        col = base + acc * inten * 1.2;
    } else if (mode == 13) {    // hexagon grid with travelling pulses
        float hs = lerp(70.0, 26.0, saturate(density * 0.5)) / 1080.0;
        float2 p = q / hs;
        float2 rr = float2(1.0, 1.7320508), hh = rr * 0.5;
        float2 a = fmod2(p, rr) - hh, b = fmod2(p - hh, rr) - hh;
        float2 gv = dot(a, a) < dot(b, b) ? a : b;
        // snap the cell centre to the integer lattice: p - gv wobbles by float rounding inside a cell and the
        // hash turns that into streaks
        float2 id = round((p - gv) / hh);
        float2 cpos = id * hh;
        float e = 0.5 - hexd(gv);
        float hline = smoothstep(0.035 + 0.03 * size, 0.0, e);
        float hid = hash21(id);
        float pulse = pow(0.5 + 0.5 * sin(length(cpos) * 0.35 - time * 1.6 + hid * 2.0), 6.0);
        float fill = pulse * step(0.55, hid) * smoothstep(0.0, 0.15, e);
        col = base + palette(hid * 0.5 + length(cpos) * 0.01) * (hline * (0.25 + 0.75 * pulse) + fill * 0.6) * inten;
    } else if (mode == 14) {    // confetti / petals falling and fluttering
        float3 c2 = base;
        [unroll] for (int l = 0; l < 3; l++) {
            float cs = lerp(0.18, 0.07, saturate(density * 0.5)) * (1.0 + l * 0.45);
            float2 pp = q / cs + float2(l * 3.1, -time * (0.25 + 0.08 * l) / cs * 0.2);
            float2 ip = floor(pp);
            [unroll] for (int y = -1; y <= 1; y++) [unroll] for (int x = -1; x <= 1; x++) {
                float2 c = ip + float2(x, y);
                float2 h = hash22(c + l * 17.0);
                if (h.x < 0.35) continue;
                float2 pos = c + 0.5 + (h - 0.5) * 0.7 + float2(sin(time * (0.8 + h.y) + h.x * 6.28) * 0.18, 0);
                float2 lp = rot2(pp - pos, time * (0.6 + h.y * 1.6) + h.x * 6.28);
                lp.x /= max(abs(cos(time * (1.5 + h.x * 2.0) + h.y * 6.28)), 0.15);
                float2 hb = float2(0.16, 0.07) * (0.5 + size) / (1.0 + l * 0.3);
                float2 dd = abs(lp) - hb;
                float sd = length(max(dd, 0.0)) + min(max(dd.x, dd.y), 0.0);
                float m = smoothstep(0.03, 0.0, sd) * (1.0 - l * 0.2);
                c2 = lerp(c2, palette(h.y * 3.0) * (0.75 + 0.25 * h.x), m * saturate(inten));
            }
        }
        col = c2;
    } else if (mode == 15) {    // data stream: falling code-like columns
        float cols = lerp(36.0, 120.0, saturate(density * 0.5));
        float cx = floor(q.x * cols);
        float h = hash21(float2(cx, 3.3));
        float sp = 0.25 + h * 0.8;
        float yy = frac(q.y * 0.6 - time * sp * 0.35 + h * 7.0);
        float trail = pow(yy, 3.0 + 9.0 * (1.0 - saturate(size)));
        float cw = abs(frac(q.x * cols) - 0.5);
        float colm = smoothstep(0.42, 0.25, cw);
        float cell = floor(q.y * cols * 0.9);
        float bits = step(0.35, hash21(float2(cx, cell + floor(time * (3.0 + h * 6.0)))));
        float head = smoothstep(0.985, 1.0, yy);
        col = base + palette(h * 0.6 + 0.2) * (trail * bits * 0.9 + head * 1.4) * colm * inten;
    }
    float op = g_yuv_r.x;
    return float4(max(col, 0) * op, op);
}
