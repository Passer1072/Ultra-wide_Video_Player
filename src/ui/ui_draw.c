#include "ui_draw.h"
#include "ui_vs.h"
#include "ui_ps.h"

static UwColor ui_lerp_color(UwColor a, UwColor b, f32 t) {
    return uw_rgba(uw_lerpf(a.r, b.r, t), uw_lerpf(a.g, b.g, t), uw_lerpf(a.b, b.b, t), uw_lerpf(a.a, b.a, t));
}

typedef struct UiVertex {
    f32 pos[2];
    f32 uv[2];
    f32 color[4];
    f32 local[2];
    f32 half[2];
    f32 radius[4];
    f32 params[4];
} UiVertex;

typedef struct UiCmd {
    u32 first, count;           /* indices */
    int blend;
    ID3D11ShaderResourceView *image;
    ID3D11ShaderResourceView *atlas;
    UwRect scissor;
} UiCmd;

typedef struct UiCB {
    f32 inv_screen[2];
    f32 atlas_inv[2];
    f32 text_gamma;
    f32 pad[3];
} UiCB;

static struct {
    ID3D11VertexShader *vs;
    ID3D11PixelShader *ps;
    ID3D11InputLayout *layout;
    ID3D11Buffer *vb, *ib, *cb;
    u32 vb_cap, ib_cap;
    ID3D11BlendState *blend;
    ID3D11BlendState *blend_modes[4];
    ID3D11RasterizerState *rs;
    f32 xf[6];
    bool has_xf;
    f32 alpha_mul;
    int cur_blend;
    FontAtlas *atlases[8];
    int natlases;
    ID3D11SamplerState *samp;
    UiVertex *verts;            /* vec */
    UiCmd *cmds;                /* vec */
    UwRect scissors[32];
    int nscissor;
    int w, h;
    f32 text_gamma;
    ID3D11ShaderResourceView *cur_atlas;
    f32 cur_atlas_size;
} U;

bool uidraw_init(void) {
    memset(&U, 0, sizeof U);
    ID3D11Device *d = g_gfx->dev;
    if (FAILED(ID3D11Device_CreateVertexShader(d, g_ui_vs, sizeof g_ui_vs, NULL, &U.vs))) return false;
    if (FAILED(ID3D11Device_CreatePixelShader(d, g_ui_ps, sizeof g_ui_ps, NULL, &U.ps))) return false;
    D3D11_INPUT_ELEMENT_DESC il[] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 8, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "TEXCOORD", 1, DXGI_FORMAT_R32G32_FLOAT, 0, 32, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "TEXCOORD", 2, DXGI_FORMAT_R32G32_FLOAT, 0, 40, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "TEXCOORD", 3, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 48, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "TEXCOORD", 4, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 64, D3D11_INPUT_PER_VERTEX_DATA, 0 },
    };
    if (FAILED(ID3D11Device_CreateInputLayout(d, il, (UINT)UW_ARRAY_COUNT(il), g_ui_vs, sizeof g_ui_vs, &U.layout))) return false;
    D3D11_BUFFER_DESC cbd = { sizeof(UiCB), D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0 };
    ID3D11Device_CreateBuffer(d, &cbd, NULL, &U.cb);
    D3D11_BLEND_DESC bd = { 0 };
    bd.RenderTarget[0].BlendEnable = TRUE;
    bd.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
    bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    ID3D11Device_CreateBlendState(d, &bd, &U.blend);
    U.blend_modes[0] = U.blend;
    ID3D11BlendState_AddRef(U.blend);
    bd.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;                                   /* add */
    bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
    ID3D11Device_CreateBlendState(d, &bd, &U.blend_modes[1]);
    bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_COLOR;                         /* screen */
    bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    ID3D11Device_CreateBlendState(d, &bd, &U.blend_modes[2]);
    bd.RenderTarget[0].SrcBlend = D3D11_BLEND_DEST_COLOR;                             /* multiply */
    bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    ID3D11Device_CreateBlendState(d, &bd, &U.blend_modes[3]);
    D3D11_RASTERIZER_DESC rd = { 0 };
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.ScissorEnable = TRUE;
    rd.DepthClipEnable = TRUE;
    ID3D11Device_CreateRasterizerState(d, &rd, &U.rs);
    D3D11_SAMPLER_DESC sd = { 0 };
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    ID3D11Device_CreateSamplerState(d, &sd, &U.samp);
    U.text_gamma = 1.0f;
    U.alpha_mul = 1.0f;
    return true;
}

void uidraw_set_transform(const f32 *m) {
    if (!m) { U.has_xf = false; return; }
    memcpy(U.xf, m, sizeof U.xf);
    U.has_xf = true;
}
void uidraw_set_alpha(f32 a) { U.alpha_mul = a; }
void uidraw_set_blend(int mode) { U.cur_blend = UW_CLAMP(mode, 0, 3); }

void uidraw_shutdown(void) {
    UW_SAFE_RELEASE(U.vs);
    UW_SAFE_RELEASE(U.ps);
    UW_SAFE_RELEASE(U.layout);
    UW_SAFE_RELEASE(U.vb);
    UW_SAFE_RELEASE(U.ib);
    UW_SAFE_RELEASE(U.cb);
    UW_SAFE_RELEASE(U.blend);
    for (int i = 0; i < 4; i++) UW_SAFE_RELEASE(U.blend_modes[i]);
    UW_SAFE_RELEASE(U.rs);
    UW_SAFE_RELEASE(U.samp);
    uw_vec_free(U.verts);
    uw_vec_free(U.cmds);
}

void uidraw_set_text_gamma(f32 g) { U.text_gamma = g; }

void uidraw_begin(int w, int h) {
    U.w = w;
    U.h = h;
    uw_vec_clear(U.verts);
    uw_vec_clear(U.cmds);
    U.nscissor = 0;
    U.scissors[0] = (UwRect){ 0, 0, (f32)w, (f32)h };
    U.nscissor = 1;
    U.has_xf = false;
    U.alpha_mul = 1.0f;
    U.cur_blend = 0;
    U.natlases = 0;
    FontAtlas *a = font_ui_atlas();
    font_atlas_flush(a);
    U.cur_atlas = font_atlas_srv(a);
}

static UwRect cur_scissor(void) { return U.scissors[U.nscissor - 1]; }
UwRect uidraw_current_scissor(void) { return cur_scissor(); }

static void ensure_cmd(ID3D11ShaderResourceView *image) {
    size_t n = uw_vec_len(U.cmds);
    UwRect sc = cur_scissor();
    if (n) {
        UiCmd *c = &U.cmds[n - 1];
        bool same_sc = memcmp(&c->scissor, &sc, sizeof sc) == 0;
        bool img_ok = !image || !c->image || c->image == image;
        if (same_sc && img_ok && c->atlas == U.cur_atlas && c->blend == U.cur_blend) {
            if (image) c->image = image;
            return;
        }
    }
    UiCmd c = { (u32)(uw_vec_len(U.verts) / 4 * 6), 0, U.cur_blend, image, U.cur_atlas, sc };
    uw_vec_push(U.cmds, c);
}

static void quad4(f32 x0, f32 y0, f32 x1, f32 y1, f32 u0, f32 v0, f32 u1, f32 v1, const UwColor *cols, UwRect shape,
                  UiRadius rad, f32 mode, f32 p1, f32 p2, ID3D11ShaderResourceView *image) {
    UwRect sc = cur_scissor();
    f32 xs[4] = { x0, x1, x0, x1 }, ys[4] = { y0, y0, y1, y1 };
    f32 txs[4], tys[4];
    for (int i = 0; i < 4; i++) {
        if (U.has_xf) {
            txs[i] = U.xf[0] * xs[i] + U.xf[2] * ys[i] + U.xf[4];
            tys[i] = U.xf[1] * xs[i] + U.xf[3] * ys[i] + U.xf[5];
        } else { txs[i] = xs[i]; tys[i] = ys[i]; }
    }
    f32 bx0 = UW_MIN(UW_MIN(txs[0], txs[1]), UW_MIN(txs[2], txs[3])), bx1 = UW_MAX(UW_MAX(txs[0], txs[1]), UW_MAX(txs[2], txs[3]));
    f32 by0 = UW_MIN(UW_MIN(tys[0], tys[1]), UW_MIN(tys[2], tys[3])), by1 = UW_MAX(UW_MAX(tys[0], tys[1]), UW_MAX(tys[2], tys[3]));
    if (bx1 <= sc.x || by1 <= sc.y || bx0 >= sc.x + sc.w || by0 >= sc.y + sc.h) return;
    if (cols[0].a <= 0.0001f && cols[1].a <= 0.0001f && cols[2].a <= 0.0001f && cols[3].a <= 0.0001f) return;
    if (U.alpha_mul <= 0.0001f) return;
    ensure_cmd(image);
    f32 cx = shape.x + shape.w * 0.5f, cy = shape.y + shape.h * 0.5f;
    f32 hx = shape.w * 0.5f, hy = shape.h * 0.5f;
    f32 us[4] = { u0, u1, u0, u1 }, vs[4] = { v0, v0, v1, v1 };
    for (int i = 0; i < 4; i++) {
        UiVertex v;
        v.pos[0] = txs[i]; v.pos[1] = tys[i];
        v.uv[0] = us[i]; v.uv[1] = vs[i];
        UwColor c = cols[i];
        v.color[0] = c.r; v.color[1] = c.g; v.color[2] = c.b; v.color[3] = c.a * U.alpha_mul;
        v.local[0] = xs[i] - cx; v.local[1] = ys[i] - cy;
        v.half[0] = hx; v.half[1] = hy;
        v.radius[0] = rad.tl; v.radius[1] = rad.tr; v.radius[2] = rad.br; v.radius[3] = rad.bl;
        v.params[0] = mode; v.params[1] = p1; v.params[2] = p2; v.params[3] = 0;
        uw_vec_push(U.verts, v);
    }
    U.cmds[uw_vec_len(U.cmds) - 1].count += 6;
}

static void quad(f32 x0, f32 y0, f32 x1, f32 y1, f32 u0, f32 v0, f32 u1, f32 v1, UwColor c, UwRect shape, UiRadius rad,
                 f32 mode, f32 p1, f32 p2, ID3D11ShaderResourceView *image) {
    UwColor cols[4] = { c, c, c, c };
    quad4(x0, y0, x1, y1, u0, v0, u1, v1, cols, shape, rad, mode, p1, p2, image);
}

void uidraw_rect_grad4(UwRect r, UwColor tl, UwColor tr, UwColor bl, UwColor br, UiRadius rad) {
    /* vertices are emitted at the AA-expanded quad; colours interpolate across it */
    UwColor cols[4] = { tl, tr, bl, br };
    quad4(r.x, r.y, r.x + r.w, r.y + r.h, 0, 0, 0, 0, cols, r, rad, 0, 0, 0, NULL);
}

void uidraw_rect(UwRect r, UwColor c, UiRadius rad) {
    quad(r.x - 1, r.y - 1, r.x + r.w + 1, r.y + r.h + 1, 0, 0, 0, 0, c, r, rad, 0, 0, 0, NULL);
}

void uidraw_border(UwRect r, UwColor c, UiRadius rad, f32 width) {
    quad(r.x - 1, r.y - 1, r.x + r.w + 1, r.y + r.h + 1, 0, 0, 0, 0, c, r, rad, 1, width, 0, NULL);
}

void uidraw_shadow(UwRect r, UwColor c, f32 radius, f32 softness, f32 spread, f32 dx, f32 dy) {
    UwRect s = { r.x - spread + dx, r.y - spread + dy, r.w + spread * 2, r.h + spread * 2 };
    f32 pad = softness * 2 + 2;
    quad(s.x - pad, s.y - pad, s.x + s.w + pad, s.y + s.h + pad, 0, 0, 0, 0, c, s, ui_radius(radius + spread), 4, 0, softness, NULL);
}

void uidraw_image(UwRect r, ID3D11ShaderResourceView *srv, f32 u0, f32 v0, f32 u1, f32 v1, f32 alpha, UiRadius rad) {
    if (!srv) return;
    /* no AA bleed outside the image: expand by 0 */
    quad(r.x, r.y, r.x + r.w, r.y + r.h, u0, v0, u1, v1, uw_rgba(1, 1, 1, alpha), r, rad, 3, 0, 0, srv);
}

void uidraw_line(f32 x0, f32 y0, f32 x1, f32 y1, f32 width, UwColor c) {
    if (fabsf(y1 - y0) < 0.01f) uidraw_rect((UwRect){ UW_MIN(x0, x1), y0 - width * 0.5f, fabsf(x1 - x0), width }, c, ui_radius(0));
    else if (fabsf(x1 - x0) < 0.01f) uidraw_rect((UwRect){ x0 - width * 0.5f, UW_MIN(y0, y1), width, fabsf(y1 - y0) }, c, ui_radius(0));
    else {
        /* diagonal: approximate with small squares (rare in UI) */
        f32 len = sqrtf((x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0));
        int n = (int)(len / UW_MAX(width, 1.0f)) + 1;
        for (int i = 0; i <= n; i++) {
            f32 t = (f32)i / n;
            uidraw_circle(x0 + (x1 - x0) * t, y0 + (y1 - y0) * t, width * 0.5f, c);
        }
    }
}

void uidraw_circle(f32 cx, f32 cy, f32 r, UwColor c) {
    uidraw_rect((UwRect){ cx - r, cy - r, r * 2, r * 2 }, c, ui_radius(r));
}

f32 uidraw_text_atlas(FontAtlas *atlas, f32 x, f32 baseline, int style, int px, const char *s, int len, UwColor c, f32 ls) {
    ID3D11ShaderResourceView *prev = U.cur_atlas;
    if (atlas != font_ui_atlas()) {
        bool known = false;
        for (int i = 0; i < U.natlases; i++) if (U.atlases[i] == atlas) known = true;
        if (!known && U.natlases < 8) U.atlases[U.natlases++] = atlas;
        if (!font_atlas_srv(atlas)) font_atlas_flush(atlas);
        U.cur_atlas = font_atlas_srv(atlas);
    }
    f32 pen = x;
    f32 by = roundf(baseline);
    for (int i = 0; i < len;) {
        u32 cp;
        i += uw_utf8_decode(s + i, &cp);
        if (cp == '\n') continue;
        const Glyph *g = font_glyph(atlas, style, px, cp);
        if (!g->empty) {
            f32 gx = roundf(pen) + g->bx, gy = by - g->by;
            UwRect r = { gx, gy, (f32)g->w, (f32)g->h };
            quad(gx, gy, gx + g->w, gy + g->h, g->u0, g->v0, g->u1, g->v1, c, r, ui_radius(0), 2, 0, 0, NULL);
        }
        pen += g->advance + ls;
    }
    U.cur_atlas = prev;
    return pen - x;
}

f32 uidraw_text_styled(const UiTextStyle *ts, f32 x, f32 baseline, const char *s, int len, int *char_index) {
    ID3D11ShaderResourceView *prev = U.cur_atlas;
    FontAtlas *atlas = ts->atlas ? ts->atlas : font_ui_atlas();
    if (atlas != font_ui_atlas()) {
        bool known = false;
        for (int i = 0; i < U.natlases; i++) if (U.atlases[i] == atlas) known = true;
        if (!known && U.natlases < 8) U.atlases[U.natlases++] = atlas;
        if (!font_atlas_srv(atlas)) font_atlas_flush(atlas);
        U.cur_atlas = font_atlas_srv(atlas);
    }
    f32 pen = x;
    f32 by = roundf(baseline);
    int ci = char_index ? *char_index : 0;
    f32 gy0 = ts->grad_y0, gy1 = ts->grad_y1 > ts->grad_y0 ? ts->grad_y1 : ts->grad_y0 + 1;
    for (int i = 0; i < len;) {
        u32 cp;
        i += uw_utf8_decode(s + i, &cp);
        if (cp == '\n') continue;
        f32 ca = 1.0f;
        if (ts->reveal >= 0) {
            ca = uw_saturate(ts->reveal - (f32)ci);
            if (ca <= 0) { ci++; pen += font_glyph(atlas, ts->style, ts->px, cp)->advance + ts->ls; continue; }
        }
        const Glyph *g = font_glyph(atlas, ts->style, ts->px, cp);
        if (!g->empty) {
            f32 gx = roundf(pen) + g->bx + ts->dx, gy = by - g->by + ts->dy;
            UwRect r = { gx, gy, (f32)g->w, (f32)g->h };
            f32 t0 = uw_saturate((gy - gy0) / (gy1 - gy0)), t1 = uw_saturate((gy + g->h - gy0) / (gy1 - gy0));
            UwColor top = ui_lerp_color(ts->top, ts->bottom, t0), bot = ui_lerp_color(ts->top, ts->bottom, t1);
            if (ts->shine_w > 0) {
                f32 cx = gx + g->w * 0.5f;
                f32 k = expf(-((cx - ts->shine_x) * (cx - ts->shine_x)) / (ts->shine_w * ts->shine_w)) * ts->shine_color.a;
                f32 ta = top.a, ba = bot.a;
                top = ui_lerp_color(top, ts->shine_color, k);
                bot = ui_lerp_color(bot, ts->shine_color, k);
                top.a = ta; bot.a = ba;
            }
            top.a *= ca;
            bot.a *= ca;
            UwColor cols[4] = { top, top, bot, bot };
            quad4(gx, gy, gx + g->w, gy + g->h, g->u0, g->v0, g->u1, g->v1, cols, r, ui_radius(0), 2, 0, 0, NULL);
        }
        pen += g->advance + ts->ls;
        ci++;
    }
    if (char_index) *char_index = ci;
    U.cur_atlas = prev;
    return pen - x;
}

f32 uidraw_text(f32 x, f32 baseline, int style, int px, const char *s, int len, UwColor c, f32 ls) {
    return uidraw_text_atlas(font_ui_atlas(), x, baseline, style, px, s, len, c, ls);
}

void uidraw_text_box(UwRect box, int style, int px, const char *s, int len, UwColor c, int align) {
    if (len < 0) len = (int)strlen(s);
    f32 w = font_measure(style, px, s, len, 0);
    f32 x = box.x;
    if (align == 1) x = box.x + (box.w - w) * 0.5f;
    else if (align == 2) x = box.x + box.w - w;
    f32 lh = font_line_height(style, px);
    f32 base = box.y + (box.h - lh) * 0.5f + font_ascent(style, px);
    uidraw_text(x, base, style, px, s, len, c, 0);
}

void uidraw_push_scissor(UwRect r) {
    UwRect p = cur_scissor();
    f32 x0 = UW_MAX(p.x, r.x), y0 = UW_MAX(p.y, r.y);
    f32 x1 = UW_MIN(p.x + p.w, r.x + r.w), y1 = UW_MIN(p.y + p.h, r.y + r.h);
    UwRect n = { x0, y0, UW_MAX(0.0f, x1 - x0), UW_MAX(0.0f, y1 - y0) };
    if (U.nscissor < (int)UW_ARRAY_COUNT(U.scissors)) U.scissors[U.nscissor++] = n;
}

void uidraw_pop_scissor(void) {
    if (U.nscissor > 1) U.nscissor--;
}

void uidraw_flush(ID3D11RenderTargetView *rtv) {
    size_t nv = uw_vec_len(U.verts);
    if (!nv || !uw_vec_len(U.cmds)) { uw_vec_clear(U.verts); uw_vec_clear(U.cmds); return; }
    ID3D11Device *d = g_gfx->dev;
    ID3D11DeviceContext *c = g_gfx->ctx;
    /* glyphs may have been rasterised while building the frame: upload and remap views */
    {
        ID3D11ShaderResourceView *old_ui = font_atlas_srv(font_ui_atlas());
        font_atlas_flush(font_ui_atlas());
        ID3D11ShaderResourceView *new_ui = font_atlas_srv(font_ui_atlas());
        for (size_t i = 0; i < uw_vec_len(U.cmds); i++)
            if (!U.cmds[i].atlas || U.cmds[i].atlas == old_ui) U.cmds[i].atlas = new_ui;
        for (int k = 0; k < U.natlases; k++) {
            ID3D11ShaderResourceView *old = font_atlas_srv(U.atlases[k]);
            font_atlas_flush(U.atlases[k]);
            ID3D11ShaderResourceView *nw = font_atlas_srv(U.atlases[k]);
            for (size_t i = 0; i < uw_vec_len(U.cmds); i++) if (U.cmds[i].atlas == old) U.cmds[i].atlas = nw;
        }
        U.cur_atlas = new_ui;
    }

    if (nv > U.vb_cap) {
        UW_SAFE_RELEASE(U.vb);
        U.vb_cap = (u32)UW_MAX(nv * 2, 4096);
        D3D11_BUFFER_DESC bd = { (UINT)(U.vb_cap * sizeof(UiVertex)), D3D11_USAGE_DYNAMIC, D3D11_BIND_VERTEX_BUFFER,
                                 D3D11_CPU_ACCESS_WRITE, 0, 0 };
        ID3D11Device_CreateBuffer(d, &bd, NULL, &U.vb);
    }
    u32 nidx = (u32)(nv / 4 * 6);
    if (nidx > U.ib_cap) {
        UW_SAFE_RELEASE(U.ib);
        U.ib_cap = UW_MAX(nidx * 2, 6144u);
        u32 *idx = (u32 *)uw_alloc(sizeof(u32) * U.ib_cap);
        for (u32 q = 0; q < U.ib_cap / 6; q++) {
            idx[q * 6 + 0] = q * 4 + 0; idx[q * 6 + 1] = q * 4 + 1; idx[q * 6 + 2] = q * 4 + 2;
            idx[q * 6 + 3] = q * 4 + 2; idx[q * 6 + 4] = q * 4 + 1; idx[q * 6 + 5] = q * 4 + 3;
        }
        D3D11_BUFFER_DESC bd = { (UINT)(U.ib_cap * sizeof(u32)), D3D11_USAGE_IMMUTABLE, D3D11_BIND_INDEX_BUFFER, 0, 0, 0 };
        D3D11_SUBRESOURCE_DATA sd = { idx, 0, 0 };
        ID3D11Device_CreateBuffer(d, &bd, &sd, &U.ib);
        uw_free(idx);
    }
    D3D11_MAPPED_SUBRESOURCE m;
    if (SUCCEEDED(ID3D11DeviceContext_Map(c, (ID3D11Resource *)U.vb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
        memcpy(m.pData, U.verts, nv * sizeof(UiVertex));
        ID3D11DeviceContext_Unmap(c, (ID3D11Resource *)U.vb, 0);
    }
    gfx_bind_target(rtv, U.w, U.h);
    ID3D11DeviceContext_IASetInputLayout(c, U.layout);
    ID3D11DeviceContext_IASetPrimitiveTopology(c, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    UINT stride = sizeof(UiVertex), off = 0;
    ID3D11DeviceContext_IASetVertexBuffers(c, 0, 1, &U.vb, &stride, &off);
    ID3D11DeviceContext_IASetIndexBuffer(c, U.ib, DXGI_FORMAT_R32_UINT, 0);
    ID3D11DeviceContext_VSSetShader(c, U.vs, NULL, 0);
    ID3D11DeviceContext_PSSetShader(c, U.ps, NULL, 0);
    FLOAT bf[4] = { 0 };
    ID3D11DeviceContext_OMSetBlendState(c, U.blend, bf, 0xffffffffu);
    ID3D11DeviceContext_RSSetState(c, U.rs);
    ID3D11DeviceContext_PSSetSamplers(c, 0, 1, &U.samp);
    ID3D11DeviceContext_VSSetConstantBuffers(c, 0, 1, &U.cb);
    ID3D11DeviceContext_PSSetConstantBuffers(c, 0, 1, &U.cb);
    for (size_t i = 0; i < uw_vec_len(U.cmds); i++) {
        UiCmd *cmd = &U.cmds[i];
        if (!cmd->count) continue;
        UiCB cb = { { 2.0f / U.w, 2.0f / U.h }, { 1.0f, 1.0f }, U.text_gamma, { 0, 0, 0 } };
        ID3D11Resource *res = NULL;
        if (cmd->atlas) {
            ID3D11ShaderResourceView_GetResource(cmd->atlas, &res);
            if (res) {
                D3D11_TEXTURE2D_DESC td;
                ID3D11Texture2D_GetDesc((ID3D11Texture2D *)res, &td);
                cb.atlas_inv[0] = 1.0f / (f32)td.Width;
                cb.atlas_inv[1] = 1.0f / (f32)td.Height;
                ID3D11Resource_Release(res);
            }
        }
        D3D11_MAPPED_SUBRESOURCE cm;
        if (SUCCEEDED(ID3D11DeviceContext_Map(c, (ID3D11Resource *)U.cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &cm))) {
            memcpy(cm.pData, &cb, sizeof cb);
            ID3D11DeviceContext_Unmap(c, (ID3D11Resource *)U.cb, 0);
        }
        ID3D11DeviceContext_OMSetBlendState(c, U.blend_modes[cmd->blend], bf, 0xffffffffu);
        ID3D11ShaderResourceView *srvs[2] = { cmd->atlas, cmd->image };
        ID3D11DeviceContext_PSSetShaderResources(c, 0, 2, srvs);
        D3D11_RECT r = { (LONG)floorf(cmd->scissor.x), (LONG)floorf(cmd->scissor.y),
                         (LONG)ceilf(cmd->scissor.x + cmd->scissor.w), (LONG)ceilf(cmd->scissor.y + cmd->scissor.h) };
        ID3D11DeviceContext_RSSetScissorRects(c, 1, &r);
        ID3D11DeviceContext_DrawIndexed(c, cmd->count, cmd->first, 0);
    }
    ID3D11ShaderResourceView *nulls[2] = { 0 };
    ID3D11DeviceContext_PSSetShaderResources(c, 0, 2, nulls);
    uw_vec_clear(U.verts);
    uw_vec_clear(U.cmds);
}
