#include "common.hlsli"
// Triangle strip quad generated from SV_VertexID (4 vertices, no vertex buffer).
VSOut main(uint vid : SV_VertexID) {
    float2 t = float2(vid & 1, vid >> 1);
    VSOut o;
    o.pos = float4(lerp(g_dst.x, g_dst.z, t.x), lerp(g_dst.y, g_dst.w, t.y), 0, 1);
    o.uv = lerp(g_src.xy, g_src.zw, t);
    o.local = t;
    return o;
}
