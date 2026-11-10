#include "ui_common.hlsli"
Texture2D<float>  tAtlas : register(t0);
Texture2D<float4> tImage : register(t1);
SamplerState sLinear : register(s0);

float sd_round_box(float2 p, float2 b, float4 r) {
    float rad = p.x > 0 ? (p.y > 0 ? r.z : r.y) : (p.y > 0 ? r.w : r.x);
    rad = min(rad, min(b.x, b.y));
    float2 q = abs(p) - b + rad;
    return min(max(q.x, q.y), 0.0) + length(max(q, 0.0)) - rad;
}

// modes: 0 fill, 1 border ring, 2 text, 3 image, 4 shadow, 5 image (alpha only / mask)
float4 main(UiVSOut i) : SV_Target {
    int mode = (int)(i.params.x + 0.5);
    float4 c = i.color;
    if (mode == 2) {
        float cov = tAtlas.Sample(sLinear, i.uv * g_atlas_inv);
        cov = pow(saturate(cov), g_text_gamma);
        return float4(c.rgb, 1) * (c.a * cov);
    }
    float d = sd_round_box(i.local, i.halfsz, i.radius);
    if (mode == 4) {
        float soft = max(i.params.z, 0.5);
        float a = 1.0 - smoothstep(-soft, soft, d);
        a = a * a * (3.0 - 2.0 * a);
        return float4(c.rgb, 1) * (c.a * a);
    }
    float aa = saturate(0.5 - d);
    if (mode == 1) {
        float bw = i.params.y;
        aa *= saturate(0.5 + d + bw);
        return float4(c.rgb, 1) * (c.a * aa);
    }
    if (mode == 3) {
        float4 t = tImage.Sample(sLinear, i.uv);   // premultiplied
        return t * (c.a * aa);
    }
    return float4(c.rgb, 1) * (c.a * aa);
}
