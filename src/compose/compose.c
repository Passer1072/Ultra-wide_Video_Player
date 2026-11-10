#include "compose.h"
#include "layers.h"

#define MAX_LEVELS 7

typedef struct BlurChain {
    GfxTarget base;               /* video drawn at reduced size     */
    GfxTarget level[MAX_LEVELS];  /* downsample pyramid              */
    GfxTarget result;             /* final upsample (base size)      */
    GfxTarget hist;               /* temporally smoothed result      */
    bool hist_valid;
} BlurChain;

struct Composer {
    BlurChain chain[2];
    BlurChain wchain[4][2];       /* video blur extension per region (left, right, bar l, bar r) x clip slot */
    GfxTarget rgba8;              /* readback helper */
    LayerRes *res;
    GfxTarget aux_rt[8];
    GfxTexture aux_tex[8];
    int last_slot;                /* blur chain of the most recent centre clip (ambient light) */
    bool have_blur;
};

Composer *composer_create(void) {
    Composer *c = UW_NEW(Composer);
    c->res = layers_res_create();
    return c;
}

LayerRes *composer_res(Composer *c) { return c->res; }

static void chain_release(BlurChain *b) {
    gfx_target_release(&b->base);
    for (int i = 0; i < MAX_LEVELS; i++) gfx_target_release(&b->level[i]);
    gfx_target_release(&b->result);
    gfx_target_release(&b->hist);
}

void composer_destroy(Composer *c) {
    if (!c) return;
    for (int i = 0; i < 2; i++) chain_release(&c->chain[i]);
    for (int k = 0; k < 4; k++) for (int i = 0; i < 2; i++) chain_release(&c->wchain[k][i]);
    gfx_target_release(&c->rgba8);
    for (int i = 0; i < 8; i++) gfx_target_release(&c->aux_rt[i]);
    layers_res_destroy(c->res);
    uw_free(c);
}

/* ---- helpers ------------------------------------------------------------------ */
static void draw_solid(UwRect r, UwColor a, UwColor b, f32 angle_deg, f32 opacity) {
    GfxParams p;
    gfx_params_init(&p);
    gfx_params_rect(&p, r.x, r.y, r.w, r.h);
    a.a *= opacity;
    b.a *= opacity;
    gfx_params_color(&p, a);
    p.color2[0] = b.r; p.color2[1] = b.g; p.color2[2] = b.b; p.color2[3] = b.a;
    f32 rad = angle_deg * UW_PI / 180.0f;
    /* angle 0 = left->right, 90 = top->bottom */
    p.p[0][0] = cosf(rad);
    p.p[0][1] = sinf(rad);
    gfx_draw(GFX_PS_SOLID, GFX_BLEND_PREMUL, GFX_SAMP_LINEAR_CLAMP, NULL, 0, &p);
}

static void draw_yuv(const VideoFrame *f, UwRect dst, f32 u0, f32 v0, f32 u1, f32 v1, f32 opacity,
                     f32 feather_x, f32 feather_y, GfxBlend blend, GfxSampler samp) {
    GfxParams p;
    gfx_params_init(&p);
    gfx_params_rect(&p, dst.x, dst.y, dst.w, dst.h);
    gfx_params_uv(&p, u0 * f->uv_max[0], v0 * f->uv_max[1], u1 * f->uv_max[0], v1 * f->uv_max[1]);
    p.color[3] = opacity;
    p.p[0][0] = feather_x;
    p.p[0][1] = feather_y;
    memcpy(p.yuv, f->yuv, sizeof p.yuv);
    ID3D11ShaderResourceView *srv[2] = { f->srv_y, f->srv_uv };
    gfx_draw(GFX_PS_YUV, blend, samp, srv, 2, &p);
}

static void draw_tex(ID3D11ShaderResourceView *srv, UwRect dst, f32 alpha, GfxBlend blend, GfxSampler samp) {
    GfxParams p;
    gfx_params_init(&p);
    gfx_params_rect(&p, dst.x, dst.y, dst.w, dst.h);
    p.color[3] = alpha;
    gfx_draw(GFX_PS_TEX, blend, samp, &srv, 1, &p);
}

UwRect composer_video_rect(const UwProject *proj, const UwClip *clip, int frame_w, int frame_h) {
    return project_clip_rect(proj, clip, frame_w, frame_h);
}

/* Blur pyramid: base -> level[0..n-1] -> result, smoothed into hist. */
static void run_blur(BlurChain *b, int levels, f32 offset) {
    GfxTarget *src = &b->base;
    for (int i = 0; i < levels; i++) {
        int w = UW_MAX(src->w / 2, 2), h = UW_MAX(src->h / 2, 2);
        gfx_target_ensure(&b->level[i], w, h, UW_CANVAS_FORMAT, false);
        gfx_bind_gfx_target(&b->level[i]);
        GfxParams p;
        gfx_params_init(&p);
        gfx_params_rect(&p, 0, 0, (f32)w, (f32)h);
        p.p[0][0] = offset;
        gfx_draw(GFX_PS_BLUR_DOWN, GFX_BLEND_OPAQUE, GFX_SAMP_LINEAR_CLAMP, &src->srv, 1, &p);
        src = &b->level[i];
    }
    for (int i = levels - 1; i >= 0; i--) {
        GfxTarget *dst = i > 0 ? &b->level[i - 1] : &b->result;
        if (i == 0) gfx_target_ensure(&b->result, b->base.w, b->base.h, UW_CANVAS_FORMAT, false);
        gfx_bind_gfx_target(dst);
        GfxParams p;
        gfx_params_init(&p);
        gfx_params_rect(&p, 0, 0, (f32)dst->w, (f32)dst->h);
        p.p[0][0] = offset;
        gfx_draw(GFX_PS_BLUR_UP, GFX_BLEND_OPAQUE, GFX_SAMP_LINEAR_CLAMP, &b->level[i].srv, 1, &p);
    }
}

static void draw_center_fill(Composer *c, const ComposeFrame *in, const ComposeClip *cc, UwRect C, UwRect V,
                             GfxTarget *canvas) {
    const UwFill *fill = project_clip_fill(in->proj, cc->clip);
    const VideoFrame *f = cc->frame;
    f32 op = cc->opacity;
    gfx_bind_gfx_target(canvas);
    switch (fill->mode) {
    case UW_FILL_COLOR: draw_solid(C, fill->color1, fill->color1, 0, op); return;
    case UW_FILL_GRADIENT: draw_solid(C, fill->color1, fill->color2, fill->angle, op); return;
    case UW_FILL_NONE: draw_solid(C, uw_hex(0, 1), uw_hex(0, 1), 0, op); return;
    default: break;
    }
    if (!f) return;
    BlurChain *b = &c->chain[cc->slot & 1];
    int div = in->draft ? 8 : 4;
    int bw = UW_MAX((int)C.w / div, 32), bh = UW_MAX((int)C.h / div, 16);
    gfx_target_ensure(&b->base, bw, bh, UW_CANVAS_FORMAT, false);
    gfx_bind_gfx_target(&b->base);

    f32 fw = (f32)f->width, fh = (f32)f->height;
    GfxSampler samp = GFX_SAMP_LINEAR_CLAMP;
    f32 u0, v0, u1, v1;
    if (fill->mode == UW_FILL_BLUR) {
        f32 sb = UW_MAX(C.w / fw, C.h / fh) * UW_MAX(fill->zoom, 1.0f);
        f32 uw = C.w / (fw * sb), vh = C.h / (fh * sb);
        u0 = 0.5f - uw * 0.5f; u1 = 0.5f + uw * 0.5f;
        v0 = 0.5f - vh * 0.5f; v1 = 0.5f + vh * 0.5f;
    } else {
        /* mirror / edge: extend the sharp video's own mapping across the wall */
        u0 = (C.x - V.x) / V.w; u1 = (C.x + C.w - V.x) / V.w;
        v0 = (C.y - V.y) / V.h; v1 = (C.y + C.h - V.y) / V.h;
        samp = fill->mode == UW_FILL_MIRROR ? GFX_SAMP_LINEAR_MIRROR : GFX_SAMP_LINEAR_CLAMP;
    }
    UwRect base_r = { 0, 0, (f32)bw, (f32)bh };
    draw_yuv(f, base_r, u0, v0, u1, v1, 1.0f, 0, 0, GFX_BLEND_OPAQUE, samp);

    f32 strength = UW_CLAMP(fill->blur, 0.0f, 1.0f);
    int levels = fill->mode == UW_FILL_EDGE ? 2 : 2 + (int)lroundf(strength * 4.0f);
    if (in->draft) levels = UW_MAX(levels - 1, 1);
    while (levels > 1 && ((bw >> levels) < 2 || (bh >> levels) < 2)) levels--;
    run_blur(b, levels, 1.0f + strength * 1.5f);

    /* temporal smoothing */
    gfx_target_ensure(&b->hist, b->result.w, b->result.h, UW_CANVAS_FORMAT, false);
    gfx_bind_gfx_target(&b->hist);
    UwRect hr = { 0, 0, (f32)b->hist.w, (f32)b->hist.h };
    f32 sm = UW_CLAMP(fill->smooth, 0.0f, 0.95f);
    if (!b->hist_valid || cc->reset_history || sm <= 0.001f) {
        draw_tex(b->result.srv, hr, 1.0f, GFX_BLEND_OPAQUE, GFX_SAMP_LINEAR_CLAMP);
        b->hist_valid = true;
    } else {
        draw_tex(b->result.srv, hr, 1.0f - sm, GFX_BLEND_PREMUL, GFX_SAMP_LINEAR_CLAMP);
    }

    gfx_bind_gfx_target(canvas);
    GfxParams p;
    gfx_params_init(&p);
    gfx_params_rect(&p, C.x, C.y, C.w, C.h);
    gfx_params_color(&p, fill->tint);
    p.p[0][0] = fill->brightness;
    p.p[0][1] = fill->saturation;
    p.p[0][2] = fill->vignette;
    p.p[0][3] = C.w / UW_MAX(C.h, 1.0f);
    p.p[1][1] = op;
    gfx_draw(GFX_PS_FILL, GFX_BLEND_PREMUL, GFX_SAMP_LINEAR_CLAMP, &b->hist.srv, 1, &p);
}

/* "视频模糊延伸" for a region outside the video: the clip frame cover-fitted to the region, blurred with the
 * clip's fill parameters (strength, brightness, saturation, zoom, vignette, smoothing). */
static void draw_region_blur(Composer *c, const ComposeFrame *in, int slot_base, UwRect R, bool flip, UwColor base, GfxTarget *canvas) {
    gfx_bind_gfx_target(canvas);
    bool any = false;
    for (int i = 0; i < in->nclips; i++) if (in->clips[i].frame) any = true;
    if (!any) { draw_solid(R, base, base, 0, 1.0f); return; }
    for (int i = 0; i < in->nclips; i++) {
        const ComposeClip *cc = &in->clips[i];
        const VideoFrame *f = cc->frame;
        if (!f) continue;
        const UwFill *fill = project_clip_fill(in->proj, cc->clip);
        BlurChain *b = &c->wchain[slot_base][cc->slot & 1];
        int div = in->draft ? 8 : 4;
        int bw = UW_MAX((int)R.w / div, 16), bh = UW_MAX((int)R.h / div, 16);
        gfx_target_ensure(&b->base, bw, bh, UW_CANVAS_FORMAT, false);
        gfx_bind_gfx_target(&b->base);
        f32 fw = (f32)f->width, fh = (f32)f->height;
        f32 sb = UW_MAX(R.w / fw, R.h / fh) * UW_MAX(fill->zoom, 1.0f);
        f32 uw = R.w / (fw * sb), vh = R.h / (fh * sb);
        f32 u0 = 0.5f - uw * 0.5f, u1 = 0.5f + uw * 0.5f, v0 = 0.5f - vh * 0.5f, v1 = 0.5f + vh * 0.5f;
        if (flip) { f32 tmp = u0; u0 = u1; u1 = tmp; }
        draw_yuv(f, (UwRect){ 0, 0, (f32)bw, (f32)bh }, u0, v0, u1, v1, 1.0f, 0, 0, GFX_BLEND_OPAQUE, GFX_SAMP_LINEAR_CLAMP);
        f32 strength = UW_CLAMP(fill->blur, 0.0f, 1.0f);
        int levels = 2 + (int)lroundf(strength * 4.0f);
        if (in->draft) levels = UW_MAX(levels - 1, 1);
        while (levels > 1 && ((bw >> levels) < 2 || (bh >> levels) < 2)) levels--;
        run_blur(b, levels, 1.0f + strength * 1.5f);
        gfx_target_ensure(&b->hist, b->result.w, b->result.h, UW_CANVAS_FORMAT, false);
        gfx_bind_gfx_target(&b->hist);
        UwRect hr = { 0, 0, (f32)b->hist.w, (f32)b->hist.h };
        f32 sm = UW_CLAMP(fill->smooth, 0.0f, 0.95f);
        if (!b->hist_valid || cc->reset_history || sm <= 0.001f) {
            draw_tex(b->result.srv, hr, 1.0f, GFX_BLEND_OPAQUE, GFX_SAMP_LINEAR_CLAMP);
            b->hist_valid = true;
        } else {
            draw_tex(b->result.srv, hr, 1.0f - sm, GFX_BLEND_PREMUL, GFX_SAMP_LINEAR_CLAMP);
        }
        gfx_bind_gfx_target(canvas);
        GfxParams p;
        gfx_params_init(&p);
        gfx_params_rect(&p, R.x, R.y, R.w, R.h);
        gfx_params_color(&p, fill->tint);
        p.p[0][0] = fill->brightness;
        p.p[0][1] = fill->saturation;
        p.p[0][2] = fill->vignette;
        p.p[0][3] = R.w / UW_MAX(R.h, 1.0f);
        p.p[1][1] = cc->opacity;
        gfx_draw(GFX_PS_FILL, GFX_BLEND_PREMUL, GFX_SAMP_LINEAR_CLAMP, &b->hist.srv, 1, &p);
    }
}

static int region_slot(UwWallId w) { return w == UW_WALL_LEFT ? 0 : w == UW_WALL_RIGHT ? 1 : w == UW_ZONE_BAR_LEFT ? 2 : 3; }

/* Background of a side wall / side area. Video blur needs the frames, everything else goes to layers_draw_bg. */
static void draw_region_bg(Composer *c, const ComposeFrame *in, UwWallId w, GfxTarget *canvas) {
    const UwProject *proj = in->proj;
    UwRect R = project_wall_rect(proj, w);
    if (R.w < 1) return;
    const UwWallBg *bg = &proj->walls[project_region_source(proj, w)].bg;
    bool mirrored = project_region_mirrored(proj, w);
    gfx_bind_gfx_target(canvas);
    if (bg->type == UW_BG_VIDEO_BLUR) {
        if (uw_region_is_bar(w)) return;     /* centre side areas: the centre fill is already there */
        draw_region_blur(c, in, region_slot(w), R, bg->blur_mirror != mirrored, bg->c1, canvas);
    } else {
        layers_draw_bg(c->res, proj, w, R, in->t, mirrored);
    }
}

static void draw_shadow(UwRect V, f32 strength, f32 opacity, f32 scale_ref) {
    if (strength <= 0.001f) return;
    f32 soft = (20.0f + 90.0f * strength) * scale_ref;
    f32 pad = soft * 1.5f;
    UwRect q = { V.x - pad, V.y - pad, V.w + pad * 2, V.h + pad * 2 };
    GfxParams p;
    gfx_params_init(&p);
    gfx_params_rect(&p, q.x, q.y, q.w, q.h);
    gfx_params_color(&p, uw_rgba(0, 0, 0, 0.75f * strength * opacity));
    p.p[0][0] = pad; p.p[0][1] = pad; p.p[0][2] = pad + V.w; p.p[0][3] = pad + V.h;
    p.p[1][0] = soft; p.p[1][1] = q.w; p.p[1][2] = q.h; p.p[1][3] = 0;
    gfx_draw(GFX_PS_SHADOW, GFX_BLEND_PREMUL, GFX_SAMP_LINEAR_CLAMP, NULL, 0, &p);
}

static void draw_clip(Composer *c, const ComposeFrame *in, const ComposeClip *cc, GfxTarget *canvas) {
    const UwProject *proj = in->proj;
    UwRect C = project_wall_rect(proj, UW_WALL_CENTER);
    if (C.w < 1) return;
    const VideoFrame *f = cc->frame;
    const UwFill *fill = project_clip_fill(proj, cc->clip);
    UwRect V = f ? composer_video_rect(proj, cc->clip, f->width, f->height) : C;
    bool covers = V.x <= C.x + 0.5f && V.y <= C.y + 0.5f && V.x + V.w >= C.x + C.w - 0.5f && V.y + V.h >= C.y + C.h - 0.5f;
    if (!covers || !f) draw_center_fill(c, in, cc, C, V, canvas);
    if (!f) return;

    gfx_bind_gfx_target(canvas);
    gfx_set_scissor((int)C.x, (int)C.y, (int)C.w, (int)C.h);   /* own frames may sit anywhere on the centre wall */
    if (!covers && fill->mode <= UW_FILL_EDGE) draw_shadow(V, fill->shadow, cc->opacity, C.h / 1080.0f);
    f32 fx = 0, fy = 0;
    if (!covers && fill->feather > 0) {
        if (V.w < C.w - 1) fx = fill->feather;
        if (V.h < C.h - 1) fy = fill->feather * V.w / UW_MAX(V.h, 1.0f);
    }
    draw_yuv(f, V, 0, 0, 1, 1, cc->opacity, fx, fy, GFX_BLEND_PREMUL, GFX_SAMP_LINEAR_CLAMP);
    gfx_set_scissor(0, 0, 0, 0);
}

void composer_render(Composer *c, const ComposeFrame *in, GfxTarget *canvas) {
    anim_set_free_time(in->t_free > 0 ? in->t_free : in->t);
    const UwProject *proj = in->proj;
    /* side areas that follow the clip on screen (instead of the video frame) */
    bool bar_ovr = false;
    if (proj->bars_follow == 1 && in->nclips > 0 && in->clips[in->nclips - 1].frame) {
        const ComposeClip *cc = &in->clips[in->nclips - 1];
        UwRect V = project_clip_rect(proj, cc->clip, cc->frame->width, cc->frame->height);
        project_set_bar_override(&V);
        bar_ovr = true;
    }
    /* wall / layer videos -> RGBA textures usable like images */
    layers_clear_videos(c->res);
    for (int i = 0; i < in->naux && i < 8; i++) {
        const VideoFrame *f = in->aux[i].frame;
        if (!f) continue;
        GfxTarget *rt = &c->aux_rt[i];
        gfx_target_ensure(rt, f->width, f->height, DXGI_FORMAT_R8G8B8A8_UNORM, false);
        gfx_bind_gfx_target(rt);
        UwRect full = { 0, 0, (f32)f->width, (f32)f->height };
        draw_yuv(f, full, 0, 0, 1, 1, 1.0f, 0, 0, GFX_BLEND_OPAQUE, GFX_SAMP_LINEAR_CLAMP);
        c->aux_tex[i].tex = rt->tex;
        c->aux_tex[i].srv = rt->srv;
        c->aux_tex[i].w = rt->w;
        c->aux_tex[i].h = rt->h;
        layers_set_video(c->res, in->aux[i].asset, &c->aux_tex[i]);
    }
    gfx_bind_gfx_target(canvas);
    gfx_clear(canvas->rtv, uw_rgba(0, 0, 0, 1));

    draw_region_bg(c, in, UW_WALL_LEFT, canvas);
    draw_region_bg(c, in, UW_WALL_RIGHT, canvas);
    gfx_bind_gfx_target(canvas);
    if (in->nclips == 0) layers_draw_bg(c->res, proj, UW_WALL_CENTER, project_wall_rect(proj, UW_WALL_CENTER), in->t, false);

    /* Center: when cross-fading, the outgoing clip is drawn first at full opacity. */
    c->have_blur = false;
    for (int i = 0; i < in->nclips; i++) {
        draw_clip(c, in, &in->clips[i], canvas);
        if (in->clips[i].frame) {
            const UwFill *f = project_clip_fill(proj, in->clips[i].clip);
            if (f->mode <= UW_FILL_EDGE && c->chain[in->clips[i].slot & 1].hist_valid) {
                c->last_slot = in->clips[i].slot & 1;
                c->have_blur = true;
            }
        }
    }
    /* ambient light: extend the centre's blurred colours into the side walls */
    if (c->have_blur) {
        gfx_bind_gfx_target(canvas);
        const UwFill *f = in->nclips ? project_clip_fill(proj, in->clips[in->nclips - 1].clip) : &proj->fill;
        ID3D11ShaderResourceView *blur = c->chain[c->last_slot].hist.srv;
        layers_draw_ambient(proj, UW_WALL_LEFT, project_wall_rect(proj, UW_WALL_LEFT), blur, f->brightness, f->saturation, f->vignette);
        layers_draw_ambient(proj, UW_WALL_RIGHT, project_wall_rect(proj, UW_WALL_RIGHT), blur, f->brightness, f->saturation, f->vignette);
    }

    if (in->black > 0.001f) {
        gfx_bind_gfx_target(canvas);
        UwRect C = project_wall_rect(proj, UW_WALL_CENTER);
        draw_solid(C, uw_rgba(0, 0, 0, 1), uw_rgba(0, 0, 0, 1), 0, UW_MIN(in->black, 1.0f));
    }
    /* centre side areas with their own content sit on top of the centre fill / video */
    draw_region_bg(c, in, UW_ZONE_BAR_LEFT, canvas);
    draw_region_bg(c, in, UW_ZONE_BAR_RIGHT, canvas);
    /* overlay videos of the extra video tracks: above the centre and the side areas' backgrounds, below the layers */
    if (in->noverlays) {
        UwRect C = project_wall_rect(proj, UW_WALL_CENTER);
        static const GfxBlend bm[] = { GFX_BLEND_PREMUL, GFX_BLEND_ADD, GFX_BLEND_SCREEN, GFX_BLEND_MULTIPLY };
        gfx_bind_gfx_target(canvas);
        gfx_set_scissor((int)C.x, (int)C.y, (int)C.w, (int)C.h);
        for (int i = 0; i < in->noverlays; i++) {
            const UwTrackClip *tc = in->overlays[i].clip;
            const VideoFrame *f = in->overlays[i].frame;
            UwRect V = project_tclip_rect(proj, tc, f->width, f->height);
            draw_yuv(f, V, 0, 0, 1, 1, in->overlays[i].opacity, 0, 0, bm[UW_CLAMP((int)tc->blend, 0, 3)], GFX_SAMP_LINEAR_CLAMP);
        }
        gfx_set_scissor(0, 0, 0, 0);
    }
    layers_render(c->res, proj, in->t, in->iteration, canvas);
    if (bar_ovr) project_set_bar_override(NULL);
}

void composer_present(GfxTarget *canvas, ID3D11RenderTargetView *rtv, int rt_w, int rt_h, UwRect dst, bool dither) {
    bool minify = dst.w < canvas->w * 0.95f;
    if (minify && canvas->mips > 1) ID3D11DeviceContext_GenerateMips(g_gfx->ctx, canvas->srv);
    gfx_bind_target(rtv, rt_w, rt_h);
    GfxParams p;
    gfx_params_init(&p);
    gfx_params_rect(&p, dst.x, dst.y, dst.w, dst.h);
    p.p[0][0] = dither ? 1.0f : 0.0f;
    gfx_draw(GFX_PS_PRESENT, GFX_BLEND_OPAQUE, minify ? GFX_SAMP_TRILINEAR_CLAMP : GFX_SAMP_LINEAR_CLAMP, &canvas->srv, 1, &p);
}

void composer_present_region(GfxTarget *canvas, ID3D11RenderTargetView *rtv, int rt_w, int rt_h, UwRect dst, UwRect src) {
    bool minify = dst.w < src.w * 0.95f;
    gfx_bind_target(rtv, rt_w, rt_h);
    GfxParams p;
    gfx_params_init(&p);
    gfx_params_rect(&p, dst.x, dst.y, dst.w, dst.h);
    gfx_params_uv(&p, src.x / canvas->w, src.y / canvas->h, (src.x + src.w) / canvas->w, (src.y + src.h) / canvas->h);
    p.p[0][0] = 1.0f;
    gfx_draw(GFX_PS_PRESENT, GFX_BLEND_OPAQUE, minify ? GFX_SAMP_TRILINEAR_CLAMP : GFX_SAMP_LINEAR_CLAMP, &canvas->srv, 1, &p);
}

bool composer_readback(GfxTarget *canvas, u8 *rgba) {
    static GfxTarget t;
    if (!gfx_target_ensure(&t, canvas->w, canvas->h, DXGI_FORMAT_R8G8B8A8_UNORM, false)) return false;
    UwRect r = { 0, 0, (f32)canvas->w, (f32)canvas->h };
    composer_present(canvas, t.rtv, t.w, t.h, r, true);
    return gfx_readback_rgba8(&t, rgba);
}
