#include "common.hlsli"
Texture2D tBlur : register(t0);
// Grade the blurred background.
// g_p0 = (brightness, saturation, vignette strength, aspect of quad w/h)
// g_p1 = (unused, opacity, 0, 0)
// g_color = tint (rgb, amount in a)
float4 main(VSOut i) : SV_Target {
    float3 c = tBlur.Sample(s0, i.uv).rgb;
    float l = luma709(c);
    c = lerp(l.xxx, c, g_p0.y);
    c *= g_p0.x;
    float2 d = (i.local - 0.5) * float2(g_p0.w, 1.0);
    float r = length(d) / max(length(float2(g_p0.w, 1.0) * 0.5), 1e-4);
    c *= 1.0 - g_p0.z * smoothstep(0.35, 1.0, r);
    c = lerp(c, g_color.rgb, g_color.a);
    float op = g_p1.y;
    return float4(max(c, 0) * op, op);
}
