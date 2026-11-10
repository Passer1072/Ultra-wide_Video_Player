#include "common.hlsli"
Texture2D tTex : register(t0);
// Premultiplied texture, modulated by g_color (premultiplied tint: rgb*a, a).
float4 main(VSOut i) : SV_Target {
    float4 c = tTex.Sample(s0, i.uv);
    return c * float4(g_color.rgb * g_color.a, g_color.a);
}
