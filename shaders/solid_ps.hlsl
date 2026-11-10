#include "common.hlsli"
// Linear gradient from g_color to g_color2 along direction g_p0.xy (unit vector, local space).
// g_p0.z = 1 -> radial gradient centered at g_p1.xy with radius g_p1.z.
float4 main(VSOut i) : SV_Target {
    float t;
    if (g_p0.z > 0.5) {
        float2 d = (i.local - g_p1.xy) * float2(g_p1.w, 1);
        t = saturate(length(d) / max(g_p1.z, 1e-4));
    } else {
        t = saturate(dot(i.local - 0.5, g_p0.xy) + 0.5);
    }
    float4 c = lerp(g_color, g_color2, t);
    return float4(c.rgb * c.a, c.a);
}
