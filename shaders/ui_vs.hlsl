#include "ui_common.hlsli"
UiVSOut main(UiVSIn i) {
    UiVSOut o;
    o.pos = float4(i.pos.x * g_inv_screen.x - 1.0, 1.0 - i.pos.y * g_inv_screen.y, 0, 1);
    o.uv = i.uv;
    o.color = i.color;
    o.local = i.local;
    o.halfsz = i.halfsz;
    o.radius = i.radius;
    o.params = i.params;
    return o;
}
