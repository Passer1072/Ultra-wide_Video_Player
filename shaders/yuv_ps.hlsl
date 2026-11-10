#include "common.hlsli"
Texture2D<float>  tY  : register(t0);
Texture2D<float2> tUV : register(t1);
// g_color.a = opacity, g_p0.xy = feather width (fraction of quad) for x/y edges.
// g_p0.z = 1 -> input is already RGB in tY slot? (unused, reserved)
float4 main(VSOut i) : SV_Target {
    float  y = tY.Sample(s0, i.uv);
    float2 c = tUV.Sample(s0, i.uv);
    float4 v = float4(y, c, 1);
    float3 rgb = saturate(float3(dot(g_yuv_r, v), dot(g_yuv_g, v), dot(g_yuv_b, v)));
    float a = g_color.a;
    if (g_p0.x > 0) a *= smoothstep(0, g_p0.x, i.local.x) * smoothstep(0, g_p0.x, 1 - i.local.x);
    if (g_p0.y > 0) a *= smoothstep(0, g_p0.y, i.local.y) * smoothstep(0, g_p0.y, 1 - i.local.y);
    return float4(rgb * a, a);
}
