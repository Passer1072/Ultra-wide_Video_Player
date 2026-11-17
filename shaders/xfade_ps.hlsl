#include "common.hlsli"
// Whole-screen transitions: the complete canvas of the outgoing clip (with its scene) to the complete canvas of the
// incoming one. Stateless: everything is a function of the progress.
// g_p0 = (mode, progress 0..1, canvas aspect w/h, 0)   g_p1 = (left corner u, right corner u, 0, 0)
Texture2D tA : register(t0);     // outgoing
Texture2D tB : register(t1);     // incoming
float3 A(float2 uv) { return tA.Sample(s0, uv).rgb; }
float3 B(float2 uv) { return tB.Sample(s0, uv).rgb; }
float hash21(float2 p) { p = frac(p * float2(123.34, 456.21)); p += dot(p, p + 45.32); return frac(p.x * p.y); }
float noise(float2 p) {
    float2 i = floor(p), f = frac(p);
    float2 u = f * f * (3 - 2 * f);
    return lerp(lerp(hash21(i), hash21(i + float2(1, 0)), u.x), lerp(hash21(i + float2(0, 1)), hash21(i + float2(1, 1)), u.x), u.y);
}
float ease(float x) { x = saturate(x); return x * x * (3 - 2 * x); }

float4 main(VSOut i) : SV_Target {
    int mode = (int)(g_p0.x + 0.5);
    float p = saturate(g_p0.y);            // progress, linear in time
    float e = ease(p);                     // the same, eased
    float aspect = g_p0.z;                 // canvas width / height (about 7)
    float2 uv = i.uv;
    float2 q = float2(uv.x * aspect, uv.y);   // square units: 1 = the canvas height
    float2 walls = g_p1.xy;                // u of the two wall corners
    float3 col = lerp(A(uv), B(uv), e);

    if (mode == 0) {            // dissolve: plain cross-fade of everything
        col = lerp(A(uv), B(uv), e);
    } else if (mode == 1) {     // wipe to the right with a soft edge
        float w = 0.06;
        col = lerp(A(uv), B(uv), smoothstep(0, w, e * (1 + w) - uv.x));
    } else if (mode == 2) {     // wipe to the left
        float w = 0.06;
        col = lerp(A(uv), B(uv), smoothstep(0, w, e * (1 + w) - (1 - uv.x)));
    } else if (mode == 3) {     // push: the new picture pushes the old one out to the left
        float x = uv.x + e;
        col = x < 1 ? A(float2(x, uv.y)) : B(float2(x - 1, uv.y));
    } else if (mode == 4) {     // push to the right
        float x = uv.x - e;
        col = x >= 0 ? A(float2(x, uv.y)) : B(float2(x + 1, uv.y));
    } else if (mode == 5) {     // zoom: the old picture grows and fades, the new one settles from slightly larger
        float2 c = float2(0.5, 0.5);
        float3 a = A(c + (uv - c) / (1 + 0.25 * e));
        float3 b = B(c + (uv - c) / (1.12 - 0.12 * e));
        col = lerp(a, b, ease(p * 1.2 - 0.1));
    } else if (mode == 6) {     // through white
        float t = p < 0.5 ? ease(p * 2) : ease((1 - p) * 2);
        col = lerp(p < 0.5 ? A(uv) : B(uv), float3(1, 1, 1), t);
    } else if (mode == 7) {     // through black
        float t = p < 0.5 ? ease(p * 2) : ease((1 - p) * 2);
        col = lerp(p < 0.5 ? A(uv) : B(uv), float3(0, 0, 0), t);
    } else if (mode == 8) {     // blinds: vertical slats open one after the other
        float n = 28.0;
        float f = frac(uv.x * n), k = floor(uv.x * n) / n;
        float t = saturate(e * 1.6 - k * 0.6);
        col = f < t ? B(uv) : A(uv);
    } else if (mode == 9) {     // ripple: a wave runs out from the middle and takes the new picture with it
        float2 d = q - float2(aspect * 0.5, 0.5);
        float r = length(d), front = e * (aspect * 0.5 + 0.6);
        float wave = sin((r - front) * 18.0) * exp(-abs(r - front) * 5.0) * 0.02 * (1 - e);
        float2 off = normalize(d + 1e-5) * wave;
        off.x /= aspect;
        col = lerp(A(uv + off), B(uv + off), smoothstep(0.08, -0.08, r - front));
    } else if (mode == 10) {    // pixelate: both pictures break into blocks in the middle of the change
        float k = 1 - abs(p * 2 - 1);
        float cells = lerp(1080.0, 18.0, ease(k));
        float2 g = float2(cells * aspect, cells);
        float2 u2 = k > 0.02 ? (floor(uv * g) + 0.5) / g : uv;
        col = lerp(A(u2), B(u2), ease(p));
    } else if (mode == 11) {    // light sweep: a bright band crosses the walls and leaves the new picture behind
        float x = e * 1.3 - 0.15;
        float band = exp(-pow((uv.x - x) * 9.0, 2.0));
        col = lerp(A(uv), B(uv), smoothstep(0.02, -0.02, uv.x - x));
        col += float3(0.9, 0.95, 1.0) * band * 0.85 * sin(p * 3.14159);
    } else if (mode == 12) {    // wall by wall: left wall, centre wall, right wall change one after the other
        float wall = uv.x < walls.x ? 0.0 : uv.x < walls.y ? 1.0 : 2.0;
        float t = ease(saturate(p * 2.0 - wall * 0.5));
        float y = uv.y + t;
        col = y < 1 ? A(float2(uv.x, y)) : B(float2(uv.x, y - 1));
    } else if (mode == 13) {    // noise dissolve: the new picture grows through the old one in patches
        float n = noise(q * 6.0) * 0.7 + noise(q * 23.0) * 0.3;
        col = lerp(A(uv), B(uv), smoothstep(-0.08, 0.08, e * 1.2 - 0.1 - n));
    }
    return float4(max(col, 0), 1);
}
