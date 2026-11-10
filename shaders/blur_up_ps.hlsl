#include "common.hlsli"
Texture2D tSrc : register(t0);
// Dual-Kawase upsample. g_texel.xy = 1/destination size, g_p0.x = offset scale.
float4 main(VSOut i) : SV_Target {
    float2 hp = g_texel.xy * 0.5 * g_p0.x;
    float4 s = tSrc.Sample(s0, i.uv + float2(-hp.x * 2.0, 0.0));
    s += tSrc.Sample(s0, i.uv + float2(-hp.x, hp.y)) * 2.0;
    s += tSrc.Sample(s0, i.uv + float2(0.0, hp.y * 2.0));
    s += tSrc.Sample(s0, i.uv + float2(hp.x, hp.y)) * 2.0;
    s += tSrc.Sample(s0, i.uv + float2(hp.x * 2.0, 0.0));
    s += tSrc.Sample(s0, i.uv + float2(hp.x, -hp.y)) * 2.0;
    s += tSrc.Sample(s0, i.uv + float2(0.0, -hp.y * 2.0));
    s += tSrc.Sample(s0, i.uv + float2(-hp.x, -hp.y)) * 2.0;
    return s / 12.0;
}
