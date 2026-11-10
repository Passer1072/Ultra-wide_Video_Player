// Shared declarations. Must match GfxParams in src/gfx/gfx.h
cbuffer Params : register(b0) {
    float4 g_dst;     // NDC rect x0, y0(top), x1, y1(bottom)
    float4 g_src;     // UV rect u0, v0, u1, v1
    float4 g_color;
    float4 g_color2;
    float4 g_p0;
    float4 g_p1;
    float4 g_p2;
    float4 g_p3;
    float4 g_yuv_r;
    float4 g_yuv_g;
    float4 g_yuv_b;
    float4 g_texel;   // 1/w, 1/h, w, h (destination)
};

struct VSOut {
    float4 pos   : SV_Position;
    float2 uv    : TEXCOORD0;
    float2 local : TEXCOORD1;   // 0..1 across the quad
};

SamplerState s0 : register(s0);

float luma709(float3 c) { return dot(c, float3(0.2126, 0.7152, 0.0722)); }

// Interleaved gradient noise (Jimenez 2014) for dithering.
float ign(float2 p) { return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715)))); }
