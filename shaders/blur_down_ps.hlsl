#include "common.hlsli"
Texture2D tSrc : register(t0);
// Dual-Kawase downsample. g_texel.xy = 1/destination size, g_p0.x = offset scale.
float4 main(VSOut i) : SV_Target {
    float2 hp = g_texel.xy * 0.5 * g_p0.x;
    float4 s = tSrc.Sample(s0, i.uv) * 4.0;
    s += tSrc.Sample(s0, i.uv - hp);
    s += tSrc.Sample(s0, i.uv + hp);
    s += tSrc.Sample(s0, i.uv + float2(hp.x, -hp.y));
    s += tSrc.Sample(s0, i.uv - float2(hp.x, -hp.y));
    return s * 0.125;
}
