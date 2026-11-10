#include "common.hlsli"
// Soft rectangle shadow. Quad covers the shadow extent.
// g_p0 = inner rect (x0, y0, x1, y1) in quad pixels, g_p1 = (softness px, quad w, quad h, corner radius)
// g_color = shadow color (straight alpha)
float4 main(VSOut i) : SV_Target {
    float2 p = i.local * g_p1.yz;
    float2 c = (g_p0.xy + g_p0.zw) * 0.5;
    float2 he = (g_p0.zw - g_p0.xy) * 0.5;
    float2 q = abs(p - c) - he + g_p1.w;
    float d = length(max(q, 0)) + min(max(q.x, q.y), 0) - g_p1.w;
    float a = 1.0 - smoothstep(-g_p1.x * 0.5, g_p1.x, d);
    a *= g_color.a;
    return float4(g_color.rgb * a, a);
}
