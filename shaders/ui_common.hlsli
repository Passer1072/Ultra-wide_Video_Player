cbuffer UiParams : register(b0) {
    float2 g_inv_screen;   // 2/width, 2/height
    float2 g_atlas_inv;    // 1/atlas size (text uv in pixels)
    float  g_text_gamma;   // coverage exponent for text
    float3 g_pad;
};
struct UiVSIn {
    float2 pos    : POSITION;
    float2 uv     : TEXCOORD0;
    float4 color  : COLOR0;      // straight alpha
    float2 local  : TEXCOORD1;   // pixel offset from rect center
    float2 halfsz : TEXCOORD2;   // rect half size
    float4 radius : TEXCOORD3;   // tl, tr, br, bl
    float4 params : TEXCOORD4;   // mode, border width, softness, extra
};
struct UiVSOut {
    float4 pos    : SV_Position;
    float2 uv     : TEXCOORD0;
    float4 color  : COLOR0;
    float2 local  : TEXCOORD1;
    float2 halfsz : TEXCOORD2;
    float4 radius : TEXCOORD3;
    float4 params : TEXCOORD4;
};
