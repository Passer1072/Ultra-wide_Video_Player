#include "common.hlsli"
Texture2D tCanvas : register(t0);
// Canvas (float) -> 8-bit target with interleaved-gradient-noise dithering.
// g_p0.x = dither amplitude in LSB (1.0 default), g_p0.y = mip bias / lod (unused for SampleLevel=0).
float4 main(VSOut i) : SV_Target {
    float3 c = tCanvas.Sample(s0, i.uv).rgb;
    float n = ign(i.pos.xy) - 0.5;
    c += n * g_p0.x / 255.0;
    return float4(saturate(c), 1);
}
