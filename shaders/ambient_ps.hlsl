#include "common.hlsli"
Texture2D tBlur : register(t0);
// Ambient light: extends the centre wall's blurred edge colour into a side wall.
// g_p0 = (edge_u, falloff_dir (+1: fades towards +x, -1 towards -x), strength, reach_fraction)
// g_p1 = (brightness, saturation, vignette, centre wall aspect w/h)
float4 main(VSOut i) : SV_Target {
    float edge_u = g_p0.x;
    float3 c = 0;
    [unroll] for (int k = -2; k <= 2; k++) c += tBlur.Sample(s0, float2(edge_u, saturate(i.local.y + k * 0.03))).rgb;
    c *= 0.2;
    float l = luma709(c);
    c = lerp(l.xxx, c, g_p1.y) * g_p1.x;
    // match the centre fill's vignette at its outer edge so the corner has no brightness step
    float aspect = max(g_p1.w, 0.01);
    float2 d = float2(0.5 * aspect, i.local.y - 0.5);
    float r = length(d) / max(length(float2(aspect, 1.0) * 0.5), 1e-4);
    c *= 1.0 - g_p1.z * smoothstep(0.35, 1.0, r);
    float x = g_p0.y > 0 ? i.local.x : 1.0 - i.local.x;   // 0 at the corner
    float reach = max(g_p0.w, 0.01);
    float f = saturate(1.0 - x / reach);
    f = f * f * f * (f * (f * 6 - 15) + 10);               // smootherstep: soft, no visible band edge
    float a = f * g_p0.z;
    return float4(c * a, a);
}
