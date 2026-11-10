#include "common.hlsli"
// Procedural wall effects. Stateless: everything is a function of time.
// g_p0 = (mode, time, speed, density)   g_p1 = (size, intensity, width_px, height_px)
// g_color, g_color2, g_p2, g_p3 = palette colours (rgba)   g_yuv_r.x = opacity
float hash21(float2 p) { p = frac(p * float2(123.34, 456.21)); p += dot(p, p + 45.32); return frac(p.x * p.y); }
float2 hash22(float2 p) { float n = hash21(p); return float2(n, hash21(p + n + 17.17)); }
float noise(float2 p) {
    float2 i = floor(p), f = frac(p);
    float2 u = f * f * (3 - 2 * f);
    return lerp(lerp(hash21(i), hash21(i + float2(1, 0)), u.x), lerp(hash21(i + float2(0, 1)), hash21(i + float2(1, 1)), u.x), u.y);
}
float fbm(float2 p) { float a = 0.5, s = 0; for (int i = 0; i < 5; i++) { s += a * noise(p); p = p * 2.03 + 11.7; a *= 0.5; } return s; }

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
    float2 px = i.local * g_p1.zw;              // pixel position inside the rect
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
    }
    float op = g_yuv_r.x;
    return float4(max(col, 0) * op, op);
}
