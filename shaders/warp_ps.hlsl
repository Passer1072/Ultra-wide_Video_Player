#include "common.hlsli"
Texture2D tCanvas : register(t0);
// Canvas -> output with corner correction: around each true wall corner the picture is scaled vertically about the
// eye level (most at the corner, nothing at the end of the range), so a level line meets the corner without a kink.
// g_p0.x = dither amplitude in LSB, g_p0.y = eye level (v, 0..1)
// g_p1 = left corner  (u, range towards the centre wall, range towards the side wall, amplitude), u in canvas uv
// g_p2 = right corner (same)
float bump(float u, float4 c, float inward) {
    float d = u - c.x;
    float r = d * inward > 0 ? c.y : c.z;
    float t = abs(d) / max(r, 1e-6);
    return t < 1 ? c.w * (1 - t) * (1 - t) : 0;
}

float4 main(VSOut i) : SV_Target {
    float s = max(1 + bump(i.uv.x, g_p1, 1) + bump(i.uv.x, g_p2, -1), 0.25);
    float v = g_p0.y + (i.uv.y - g_p0.y) / s;
    float3 c = tCanvas.Sample(s0, float2(i.uv.x, v)).rgb;
    float n = ign(i.pos.xy) - 0.5;
    c += n * g_p0.x / 255.0;
    return float4(saturate(c), 1);
}
