#include "project.h"

void project_defaults_fill(UwFill *f) {
    memset(f, 0, sizeof *f);
    f->mode = UW_FILL_BLUR;
    f->blur = 0.65f;
    f->brightness = 0.72f;
    f->saturation = 1.15f;
    f->zoom = 1.15f;
    f->vignette = 0.35f;
    f->feather = 0.02f;
    f->shadow = 0.45f;
    f->smooth = 0.5f;
    f->tint = uw_rgba(0, 0, 0, 0);
    f->color1 = uw_hex(0x0E1116, 1);
    f->color2 = uw_hex(0x1C2433, 1);
    f->angle = 90.0f;
}

void project_defaults_layer(UwLayer *l, UwLayerType type) {
    memset(l, 0, sizeof *l);
    l->type = type;
    l->visible = true;
    l->scale = 1.0f;
    l->opacity = 1.0f;
    l->w = 600;
    l->h = 200;
    l->x = 480;
    l->y = 540;
    l->in_dur = 0.8f;
    l->out_dur = 0.6f;
    l->loop_speed = 1.0f;
    l->loop_amount = 0.5f;
    l->video_mute = true;
    l->video_volume = 1.0f;
    l->text.size = 96;
    l->text.weight = 700;
    l->text.color = uw_hex(0xFFFFFF, 1);
    l->text.color2 = uw_hex(0x7FD8FF, 1);
    l->text.line_height = 1.25f;
    l->text.align = 1;
    l->text.stroke_color = uw_hex(0x000000, 1);
    l->text.shadow_color = uw_rgba(0, 0, 0, 0.5f);
    l->text.shadow_dy = 4;
    l->fx[0] = 1.0f;  /* speed     */
    l->fx[1] = 0.5f;  /* density   */
    l->fx[2] = 0.5f;  /* size      */
    l->fx[3] = 0.6f;  /* intensity */
    l->fx_colors[0] = uw_hex(0x2B6CFF, 1);
    l->fx_colors[1] = uw_hex(0x00D1C1, 1);
    l->fx_colors[2] = uw_hex(0x8A5CFF, 1);
    l->fx_colors[3] = uw_hex(0x0A0F1E, 1);
    l->shape_color = uw_rgba(1, 1, 1, 0.12f);
    l->shape_radius = 24;
}

static void wall_defaults(UwWallBg *bg) {
    memset(bg, 0, sizeof *bg);
    bg->type = UW_BG_GRADIENT;
    bg->c1 = uw_hex(0x0B1020, 1);
    bg->c2 = uw_hex(0x15203A, 1);
    bg->angle = 90.0f;
    bg->fit = UW_FIT_COVER;
    bg->effect = UW_FX_FLOW_GRADIENT;
    bg->fx[0] = 1.0f; bg->fx[1] = 0.5f; bg->fx[2] = 0.5f; bg->fx[3] = 0.6f;
    bg->fx_colors[0] = uw_hex(0x2B6CFF, 1);
    bg->fx_colors[1] = uw_hex(0x00D1C1, 1);
    bg->fx_colors[2] = uw_hex(0x8A5CFF, 1);
    bg->fx_colors[3] = uw_hex(0x0A0F1E, 1);
    bg->ambient = 0.0f;
    bg->ambient_reach = 0.6f;
    bg->custom_type = UW_BG_GRADIENT;
    bg->blur_mirror = true;
}

void project_defaults_wallbg(UwWallBg *bg) { wall_defaults(bg); }

void project_walls_defaults(UwWall *walls) {
    memset(walls, 0, sizeof(UwWall) * UW_REGION_COUNT);
    for (int i = 0; i < UW_REGION_COUNT; i++) wall_defaults(&walls[i].bg);
    walls[UW_WALL_CENTER].bg.type = UW_BG_COLOR;
    walls[UW_WALL_CENTER].bg.c1 = uw_hex(0x000000, 1);
    for (int i = UW_ZONE_BAR_LEFT; i <= UW_ZONE_BAR_RIGHT; i++) walls[i].bg.type = UW_BG_VIDEO_BLUR;   /* default: blur extension */
}

void project_walls_free(UwWall *walls) {
    for (int w = 0; w < UW_REGION_COUNT; w++) {
        for (size_t i = 0; i < uw_vec_len(walls[w].layers); i++) project_layer_free(&walls[w].layers[i]);
        uw_vec_free(walls[w].layers);
        for (size_t i = 0; i < uw_vec_len(walls[w].content); i++) uw_free(walls[w].content[i].text);
        uw_vec_free(walls[w].content);
    }
    memset(walls, 0, sizeof(UwWall) * UW_REGION_COUNT);
}

/* ---- scenes ---------------------------------------------------------------------------------------------------- */
int project_scene_count(const UwProject *p) { return (int)uw_vec_len(p->scenes); }

int project_scene_index(const UwProject *p, const char *id) {
    int n = project_scene_count(p);
    if (!n) return -1;
    if (id && id[0]) for (int i = 0; i < n; i++) if (!strcmp(p->scenes[i].id, id)) return i;
    return 0;
}

int project_clip_scene(const UwProject *p, const UwClip *c) { return project_scene_index(p, c ? c->scene : ""); }

const UwWall *project_scene_walls(const UwProject *p, int idx) {
    if (idx < 0 || idx >= project_scene_count(p) || idx == p->scene_cur) return p->walls;
    return p->scenes[idx].walls;
}

void project_scene_activate(UwProject *p, int idx) {
    int n = project_scene_count(p);
    if (idx < 0 || idx >= n || idx == p->scene_cur) return;
    UwWall tmp[UW_REGION_COUNT];
    memcpy(tmp, p->walls, sizeof tmp);                                  /* the walls move as they are: no copies */
    memcpy(p->walls, p->scenes[idx].walls, sizeof tmp);
    memset(p->scenes[idx].walls, 0, sizeof tmp);
    if (p->scene_cur >= 0 && p->scene_cur < n) memcpy(p->scenes[p->scene_cur].walls, tmp, sizeof tmp);
    p->scene_cur = idx;
}

int project_layer_scene(const UwProject *p, const char *layer_id) {
    int n = project_scene_count(p);
    for (int s = 0; s < UW_MAX(n, 1) && layer_id; s++) {
        const UwWall *W = project_scene_walls(p, s);
        for (int w = 0; w < UW_REGION_COUNT; w++)
            for (size_t i = 0; i < uw_vec_len(W[w].layers); i++)
                if (!strcmp(W[w].layers[i].id, layer_id)) return n ? s : 0;
    }
    return -1;
}

bool project_scene_remove(UwProject *p, int idx) {
    int n = project_scene_count(p);
    if (idx <= 0 || idx >= n) return false;                             /* scene 0 stays */
    if (p->scene_cur == idx) project_scene_activate(p, 0);
    for (size_t i = 0; i < uw_vec_len(p->clips); i++) if (!strcmp(p->clips[i].scene, p->scenes[idx].id)) p->clips[i].scene[0] = 0;
    project_walls_free(p->scenes[idx].walls);
    uw_vec_remove(p->scenes, (size_t)idx);
    if (p->scene_cur > idx) p->scene_cur--;
    if (project_scene_count(p) == 1) {                                  /* one design again: no scenes */
        for (size_t i = 0; i < uw_vec_len(p->clips); i++) p->clips[i].scene[0] = 0;
        uw_vec_free(p->scenes);
        p->scenes = NULL;
        p->scene_cur = 0;
    }
    return true;
}

UwProject *project_new(void) {
    UwProject *p = UW_NEW(UwProject);
    p->version = UW_PROJECT_VERSION;
    p->title = uw_strdup("未命名项目");
    p->canvas_w = 7680;
    p->canvas_h = 1080;
    p->split[0] = 1920;
    p->split[1] = 5760;
    p->safe_margin = 60;
    p->bars_trans_dur = 0.8f;
    project_defaults_warp(&p->warp);
    project_defaults_fill(&p->fill);
    project_walls_defaults(p->walls);
    p->loop = true;
    p->bgm_volume = 0.8f;
    p->master_volume = 1.0f;
    return p;
}

void project_layer_free(UwLayer *l) {
    uw_free(l->name);
    uw_free(l->text.text);
    uw_free(l->text.font);
    uw_free(l->params);
    for (int k = 0; k < UW_PROP_COUNT; k++) uw_vec_free(l->keys[k]);
    memset(l, 0, sizeof *l);
}

void project_free(UwProject *p) {
    if (!p) return;
    for (size_t i = 0; i < uw_vec_len(p->assets); i++) {
        uw_free(p->assets[i].name);
        uw_free(p->assets[i].src_path);
        uw_free(p->assets[i].blob);
        uw_free(p->assets[i].code);
    }
    uw_vec_free(p->assets);
    uw_vec_free(p->clips);
    project_walls_free(p->walls);
    for (size_t i = 0; i < uw_vec_len(p->scenes); i++) project_walls_free(p->scenes[i].walls);
    uw_vec_free(p->scenes);
    uw_vec_free(p->plugins);
    uw_vec_free(p->tracks);
    uw_vec_free(p->tclips);
    for (size_t i = 0; i < uw_vec_len(p->scripts); i++) uw_free(p->scripts[i].params);
    uw_vec_free(p->scripts);
    uw_free(p->title);
    uw_free(p);
}

void project_new_id(UwProject *p, const char *prefix, UwId out) {
    p->id_counter++;
    u32 salt = uw_hash_bytes(&p->id_counter, sizeof p->id_counter, (u32)(uw_time_now() * 1000.0));
    snprintf(out, UW_ID_LEN, "%s%u_%04x", prefix, p->id_counter, salt & 0xFFFF);
}

UwAsset *project_find_asset(const UwProject *p, const char *id) {
    if (!id || !id[0]) return NULL;
    for (size_t i = 0; i < uw_vec_len(p->assets); i++)
        if (strcmp(p->assets[i].id, id) == 0) return &p->assets[i];
    return NULL;
}

UwClip *project_find_clip(const UwProject *p, const char *id, int *index) {
    for (size_t i = 0; i < uw_vec_len(p->clips); i++)
        if (strcmp(p->clips[i].id, id) == 0) { if (index) *index = (int)i; return &p->clips[i]; }
    return NULL;
}

UwLayer *project_find_layer(const UwProject *p, const char *id, UwWallId *wall, int *index) {
    for (int w = 0; w < UW_REGION_COUNT; w++)
        for (size_t i = 0; i < uw_vec_len(p->walls[w].layers); i++)
            if (strcmp(p->walls[w].layers[i].id, id) == 0) {
                if (wall) *wall = (UwWallId)w;
                if (index) *index = (int)i;
                return &p->walls[w].layers[i];
            }
    return NULL;
}

static bool   g_bar_ovr_on;
static UwRect g_bar_ovr;
void project_set_bar_override(const UwRect *video) { g_bar_ovr_on = video != NULL; if (video) g_bar_ovr = *video; }

static UwRect centre_rect(const UwProject *p) {
    f32 a = (f32)UW_CLAMP(p->split[0], 0, p->canvas_w);
    f32 b = (f32)UW_CLAMP(p->split[1], (int)a, p->canvas_w);
    return (UwRect){ a, 0, b - a, (f32)p->canvas_h };
}

/* fixed-width side areas (set_zone bar_width) only apply while the video frame is automatic */
static bool fixed_bars(const UwProject *p) { return p->bar_width > 0 && !project_video_frame_manual(p); }

static f32 fixed_bar_width(const UwProject *p) {
    UwRect C = centre_rect(p);
    return UW_CLAMP((f32)p->bar_width, 0.0f, UW_MAX(C.w * 0.5f - 16.0f, 0.0f));
}

static UwRect wall_rect(const UwProject *p, UwWallId w, bool design) {
    UwRect C = centre_rect(p);
    UwRect r = { 0, 0, 0, (f32)p->canvas_h };
    switch (w) {
    case UW_WALL_LEFT: r.x = 0; r.w = C.x; break;
    case UW_WALL_CENTER: r = C; break;
    case UW_ZONE_BAR_LEFT:
    case UW_ZONE_BAR_RIGHT: {
        if (fixed_bars(p)) {
            f32 bw = fixed_bar_width(p);
            r.x = w == UW_ZONE_BAR_LEFT ? C.x : C.x + C.w - bw;
            r.w = bw;
            break;
        }
        UwRect F = !design && g_bar_ovr_on ? g_bar_ovr : project_video_frame(p);
        f32 fl = UW_CLAMP(F.x, C.x, C.x + C.w), fr = UW_CLAMP(F.x + F.w, fl, C.x + C.w);
        if (w == UW_ZONE_BAR_LEFT) { r.x = C.x; r.w = floorf(fl - C.x); }
        else { r.x = ceilf(fr); r.w = UW_MAX(0.0f, C.x + C.w - ceilf(fr)); }
        break;
    }
    default: r.x = C.x + C.w; r.w = (f32)p->canvas_w - (C.x + C.w); break;
    }
    return r;
}

UwRect project_wall_rect(const UwProject *p, UwWallId w) { return wall_rect(p, w, false); }
UwRect project_wall_rect_design(const UwProject *p, UwWallId w) { return wall_rect(p, w, true); }

f32 project_bar_width(const UwProject *p) {
    if (fixed_bars(p)) return fixed_bar_width(p);
    return project_wall_rect_design(p, UW_ZONE_BAR_LEFT).w;
}

/* ---- video frame ---------------------------------------------------------------------------------------------- */
bool project_video_frame_manual(const UwProject *p) { return p->vframe[2] > 0.001f && p->vframe[3] > 0.001f; }

static f32 asset_aspect(const UwAsset *a) {
    if (!a) return 0;
    int w = a->type == UW_ASSET_IMAGE ? a->img_w : a->info.width, h = a->type == UW_ASSET_IMAGE ? a->img_h : a->info.height;
    if (w <= 0 || h <= 0) return 0;
    if (a->info.rotation == 90 || a->info.rotation == 270) { int t = w; w = h; h = t; }
    return (f32)w / (f32)h;
}

f32 project_primary_aspect(const UwProject *p) {
    for (size_t i = 0; i < uw_vec_len(p->clips); i++) {
        f32 a = asset_aspect(project_find_asset(p, p->clips[i].asset));
        if (a > 0) return a;
    }
    return 16.0f / 9.0f;
}

UwRect project_frac_rect(const UwProject *p, const f32 fr[4]) {
    UwRect C = centre_rect(p);
    return (UwRect){ C.x + fr[0] * C.w, C.y + fr[1] * C.h, fr[2] * C.w, fr[3] * C.h };
}

void project_rect_frac(const UwProject *p, UwRect r, f32 out[4]) {
    UwRect C = centre_rect(p);
    out[0] = C.w > 0 ? (r.x - C.x) / C.w : 0;
    out[1] = C.h > 0 ? (r.y - C.y) / C.h : 0;
    out[2] = C.w > 0 ? r.w / C.w : 0;
    out[3] = C.h > 0 ? r.h / C.h : 0;
}

UwRect project_video_frame(const UwProject *p) {
    UwRect C = centre_rect(p);
    if (project_video_frame_manual(p)) return project_frac_rect(p, p->vframe);
    if (p->bar_width > 0 && (project_region_custom(p, UW_ZONE_BAR_LEFT) || project_region_custom(p, UW_ZONE_BAR_RIGHT))) {
        f32 bw = fixed_bar_width(p);   /* fixed side areas with content: the window between them */
        return (UwRect){ C.x + bw, C.y, C.w - bw * 2, C.h };
    }
    f32 ar = project_primary_aspect(p);
    UwRect F = C;
    if (C.w / UW_MAX(C.h, 1.0f) > ar) { F.w = roundf(C.h * ar); F.x = C.x + roundf((C.w - F.w) * 0.5f); }
    else { F.h = roundf(C.w / ar); F.y = C.y + roundf((C.h - F.h) * 0.5f); }
    return F;
}

UwRect project_fit_rect(UwRect box, UwFit fit, int frame_w, int frame_h, f32 canvas_h) {
    f32 fw = (f32)UW_MAX(frame_w, 1), fh = (f32)UW_MAX(frame_h, 1);
    f32 sc;
    switch (fit) {
    case UW_FIT_STRETCH: return box;
    case UW_FIT_COVER: sc = UW_MAX(box.w / fw, box.h / fh); break;
    case UW_FIT_ORIGINAL: sc = canvas_h > 0 ? canvas_h / 1080.0f : 1.0f; break;   /* source pixels at 1080-line scale */
    default: sc = UW_MIN(box.w / fw, box.h / fh); break;
    }
    UwRect V = { 0, 0, fw * sc, fh * sc };
    V.x = box.x + (box.w - V.w) * 0.5f;
    V.y = box.y + (box.h - V.h) * 0.5f;
    return V;
}

UwRect project_clip_rect(const UwProject *p, const UwClip *c, int fw, int fh) {
    if (c && c->own_frame && c->frame[2] > 0.001f && c->frame[3] > 0.001f) return project_frac_rect(p, c->frame);
    UwRect F = project_video_frame(p);
    UwFit fit = c ? c->fit : UW_FIT_CONTAIN;
    if (fit != UW_FIT_CUSTOM) return project_fit_rect(F, fit, fw, fh, (f32)p->canvas_h);
    /* legacy custom: scale on top of "contain", offset as a fraction of the frame */
    UwRect V = project_fit_rect(F, UW_FIT_CONTAIN, fw, fh, (f32)p->canvas_h);
    f32 s = c->scale > 0.01f ? c->scale : 1.0f;
    f32 cx = V.x + V.w * 0.5f + c->offset_x * F.w, cy = V.y + V.h * 0.5f + c->offset_y * F.h;
    V.w *= s;
    V.h *= s;
    V.x = cx - V.w * 0.5f;
    V.y = cy - V.h * 0.5f;
    return V;
}

UwRect project_bars_clip_rect(const UwProject *p, const UwClip *c, int fw, int fh) {
    if (!c || c->bars_keep) return project_video_frame(p);
    if (fw <= 0 || fh <= 0) {
        const UwAsset *a = project_find_asset(p, c->asset);
        if (a) {
            fw = a->type == UW_ASSET_IMAGE ? a->img_w : a->info.width;
            fh = a->type == UW_ASSET_IMAGE ? a->img_h : a->info.height;
            if (a->info.rotation == 90 || a->info.rotation == 270) { int t = fw; fw = fh; fh = t; }
        }
    }
    if (fw <= 0 || fh <= 0) return project_video_frame(p);
    return project_clip_rect(p, c, fw, fh);
}

f32 project_bars_ease(int ease, f32 x) {
    x = UW_CLAMP(x, 0.0f, 1.0f);
    switch (ease) {
    case 1: return x;
    case 2: { f32 u = 1.0f - x; return 1.0f - u * u * u; }
    case 3: { f32 c1 = 1.70158f, c3 = c1 + 1.0f, u = x - 1.0f; return 1.0f + c3 * u * u * u + c1 * u * u; }
    default: return x * x * (3.0f - 2.0f * x);
    }
}

UwWallId project_region_source(const UwProject *p, UwWallId w) {
    if (p->wall_link == UW_LINK_NONE) return w;
    if (w == UW_WALL_RIGHT) return UW_WALL_LEFT;
    if (w == UW_ZONE_BAR_RIGHT) return UW_ZONE_BAR_LEFT;
    return w;
}

bool project_region_mirrored(const UwProject *p, UwWallId w) {
    return p->wall_link == UW_LINK_MIRROR && (w == UW_WALL_RIGHT || w == UW_ZONE_BAR_RIGHT);
}

/* ---- joined regions ------------------------------------------------------------------------------------------ */
UwWallId project_join_wall(UwWallId w) {
    if (w == UW_ZONE_BAR_LEFT) return UW_WALL_LEFT;
    if (w == UW_ZONE_BAR_RIGHT) return UW_WALL_RIGHT;
    return w;
}

static UwWallId join_bar(UwWallId w) { return w == UW_WALL_LEFT || w == UW_ZONE_BAR_LEFT ? UW_ZONE_BAR_LEFT : UW_ZONE_BAR_RIGHT; }

bool project_region_joined(const UwProject *p, UwWallId w) {
    if ((int)w < 0 || w >= UW_REGION_COUNT || w == UW_WALL_CENTER) return false;
    if (!p->walls[project_region_source(p, join_bar(w))].join) return false;
    /* video blur comes from the centre picture: it cannot run across */
    return p->walls[project_region_source(p, project_join_wall(w))].bg.type != UW_BG_VIDEO_BLUR;
}

static UwRect rect_union(UwRect a, UwRect b) {
    if (b.w < 1) return a;
    if (a.w < 1) return b;
    f32 x0 = UW_MIN(a.x, b.x), x1 = UW_MAX(a.x + a.w, b.x + b.w);
    return (UwRect){ x0, a.y, x1 - x0, a.h };
}

UwRect project_join_rect(const UwProject *p, UwWallId w) {
    return rect_union(project_wall_rect_design(p, project_join_wall(w)), project_wall_rect_design(p, join_bar(w)));
}

UwRect project_join_rect_live(const UwProject *p, UwWallId w) {
    return rect_union(project_wall_rect(p, project_join_wall(w)), project_wall_rect(p, join_bar(w)));
}

/* ---- true corners, corner correction ------------------------------------------------------------------------ */
void project_detach_corners(UwProject *p) {
    for (int i = 0; i < 2; i++) if (p->corner[i] <= 0) p->corner[i] = UW_CLAMP(p->split[i], 1, p->canvas_w - 1);
}

int project_corner_x(const UwProject *p, int i) {
    i = i ? 1 : 0;
    int x = p->corner[i] > 0 ? p->corner[i] : p->split[i];
    return UW_CLAMP(x, 0, p->canvas_w);
}

void project_defaults_warp(UwWarp *w) {
    memset(w, 0, sizeof *w);
    w->eye_dist = 0.5f;
    w->eye_y = 0.5f;
    for (int i = 0; i < 2; i++) { w->strength[i] = 1.0f; w->range_in[i] = 400.0f; w->range_out[i] = 400.0f; }
}

/* The viewer stands in front of the middle of the centre wall, eye_dist wall widths away. Along the centre wall the
   distance to a point grows towards the corner, along the side wall it shrinks again: r(s) = r0 - a|s| on one side,
   r0 - b|s| on the other. Replacing that peak by a curve without a kink, r~ = r - K (1 - |s| / R)^2, needs
   K = (a + b) / (2 / Rin + 2 / Rout); a level line then has to be drawn r / r~ times further from the eye level. */
void project_warp_params(const UwProject *p, UwWarpParams *out) {
    memset(out, 0, sizeof *out);
    const UwWarp *w = &p->warp;
    out->eye_y = UW_CLAMP(w->eye_y, 0.0f, 1.0f) * (f32)p->canvas_h;
    out->cw = (f32)UW_MAX(p->canvas_w, 1);
    out->ch = (f32)UW_MAX(p->canvas_h, 1);
    f32 c0 = (f32)project_corner_x(p, 0), c1 = (f32)project_corner_x(p, 1);
    f32 hx = UW_MAX((c1 - c0) * 0.5f, 1.0f), d = UW_MAX(w->eye_dist, 0.05f) * UW_MAX(c1 - c0, 1.0f);
    f32 r0 = sqrtf(hx * hx + d * d), a = hx / r0, b = d / r0;
    for (int i = 0; i < 2; i++) {
        out->c[i] = i ? c1 : c0;
        out->rin[i] = UW_MAX(w->range_in[i], 1.0f);
        out->rout[i] = UW_MAX(w->range_out[i], 1.0f);
        f32 k = (a + b) / (2.0f / out->rin[i] + 2.0f / out->rout[i]);
        k = UW_MIN(k, r0 * 0.4f);
        out->amp[i] = UW_CLAMP(k / (r0 - k) * w->strength[i], -0.5f, 0.5f);
        if (out->c[i] <= 0.5f || out->c[i] >= (f32)p->canvas_w - 0.5f) out->amp[i] = 0;     /* no corner: one flat wall */
    }
    out->on = w->on && (fabsf(out->amp[0]) > 1e-5f || fabsf(out->amp[1]) > 1e-5f);
}

f32 project_warp_scale(const UwWarpParams *wp, f32 x) {
    f32 s = 1.0f;
    if (!wp->on) return s;
    for (int i = 0; i < 2; i++) {
        f32 dx = x - wp->c[i];
        bool inward = i == 0 ? dx > 0 : dx < 0;            /* towards the centre wall */
        f32 t = fabsf(dx) / (inward ? wp->rin[i] : wp->rout[i]);
        if (t < 1.0f) s += wp->amp[i] * (1.0f - t) * (1.0f - t);
    }
    return UW_MAX(s, 0.25f);
}

f32 project_warp_y(const UwWarpParams *wp, f32 x, f32 y) { return wp->eye_y + (y - wp->eye_y) * project_warp_scale(wp, x); }
f32 project_unwarp_y(const UwWarpParams *wp, f32 x, f32 y) { return wp->eye_y + (y - wp->eye_y) / project_warp_scale(wp, x); }

bool project_region_custom(const UwProject *p, UwWallId w) {
    if ((int)w < 0 || w >= UW_REGION_COUNT) return false;
    if (uw_region_is_bar(w) && project_region_joined(p, w)) return true;
    return p->walls[project_region_source(p, w)].bg.type != UW_BG_VIDEO_BLUR;
}

UwRect project_video_window(const UwProject *p) { return project_video_frame(p); }

f64 project_clip_duration(const UwProject *p, const UwClip *c) {
    const UwAsset *a = project_find_asset(p, c->asset);
    f64 len = a ? a->info.duration : 0;
    if (a && (a->type == UW_ASSET_IMAGE || a->info.is_image)) len = c->out > 0 ? c->out - c->in : 10.0;
    f64 out = c->out > 0 ? c->out : len;
    if (len > 0 && out > len) out = len;
    f64 d = out - c->in;
    return d > 0.04 ? d : 0.04;
}

const UwFill *project_clip_fill(const UwProject *p, const UwClip *c) {
    return (c && c->fill_override) ? &c->fill : &p->fill;
}

static f64 clip_overlap(const UwProject *p, int i) {
    size_t n = uw_vec_len(p->clips);
    if (n < 2) return 0;
    const UwClip *c = &p->clips[i];
    if (c->transition != UW_TR_CROSSFADE) return 0;
    if (!p->loop && (size_t)i == n - 1) return 0;
    f64 d = c->transition_dur;
    const UwClip *next = &p->clips[((size_t)i + 1) % n];
    f64 lim = 0.45 * UW_MIN(project_clip_duration(p, c), project_clip_duration(p, next));
    return UW_CLAMP(d, 0.0, lim);
}

f64 project_clip_start(const UwProject *p, int index) {
    f64 t = 0;
    for (int i = 0; i < index && (size_t)i < uw_vec_len(p->clips); i++)
        t += project_clip_duration(p, &p->clips[i]) - clip_overlap(p, i);
    return t;
}

int project_clip_at(const UwProject *p, f64 t) {
    int best = -1;
    f64 at = 0;
    for (size_t i = 0; i < uw_vec_len(p->clips); i++) {
        if (t >= at - 1e-6 || best < 0) best = (int)i;
        at += project_clip_duration(p, &p->clips[i]) - clip_overlap(p, (int)i);
    }
    return best;
}

f64 project_timeline_duration(const UwProject *p) {
    size_t n = uw_vec_len(p->clips);
    f64 t = 0;
    for (size_t i = 0; i < n; i++) t += project_clip_duration(p, &p->clips[i]) - clip_overlap(p, (int)i);
    /* clips on the other tracks extend the timeline */
    for (size_t i = 0; i < uw_vec_len(p->tclips); i++) t = UW_MAX(t, p->tclips[i].start + project_tclip_duration(p, &p->tclips[i]));
    if (n == 0 && !uw_vec_len(p->tclips)) return 30.0;
    return t > 0.5 ? t : 0.5;
}

/* ---- tracks ------------------------------------------------------------------------------------------------- */
UwTrack *project_find_track(const UwProject *p, const char *id, int *index) {
    if (!id) return NULL;
    for (size_t i = 0; i < uw_vec_len(p->tracks); i++)
        if (!strcmp(p->tracks[i].id, id)) { if (index) *index = (int)i; return &p->tracks[i]; }
    return NULL;
}

UwTrackClip *project_find_tclip(const UwProject *p, const char *id, int *index) {
    if (!id) return NULL;
    for (size_t i = 0; i < uw_vec_len(p->tclips); i++)
        if (!strcmp(p->tclips[i].id, id)) { if (index) *index = (int)i; return &p->tclips[i]; }
    return NULL;
}

int project_track_number(const UwProject *p, const UwTrack *t) {
    int n = 2;
    for (size_t i = 0; i < uw_vec_len(p->tracks) && &p->tracks[i] != t; i++) if (p->tracks[i].kind == t->kind) n++;
    return n;
}

const char *project_track_label(const UwProject *p, const UwTrack *t) {
    static char buf[48];
    if (t->name[0]) snprintf(buf, sizeof buf, "%s", t->name);
    else snprintf(buf, sizeof buf, "%c%d", t->kind == UW_TRACK_VIDEO ? 'V' : 'A', project_track_number(p, t));
    return buf;
}

UwRect project_tclip_box(const UwProject *p, const UwTrackClip *c) {
    if (c->frame[2] > 0.001f && c->frame[3] > 0.001f) return project_frac_rect(p, c->frame);
    return project_video_frame(p);
}

UwRect project_tclip_rect(const UwProject *p, const UwTrackClip *c, int fw, int fh) {
    return project_fit_rect(project_tclip_box(p, c), c->fit, fw, fh, (f32)p->canvas_h);
}

f64 project_tclip_duration(const UwProject *p, const UwTrackClip *c) {
    const UwAsset *a = project_find_asset(p, c->asset);
    f64 len = a ? a->info.duration : 0;
    if (a && (a->type == UW_ASSET_IMAGE || a->info.is_image)) len = c->out > 0 ? c->out : 10.0;
    f64 out = c->out > 0 ? c->out : len;
    if (len > 0 && out > len) out = len;
    f64 d = out - c->in;
    return d > 0.04 ? d : 0.04;
}

void project_defaults_tclip(UwTrackClip *c) {
    memset(c, 0, sizeof *c);
    c->fit = UW_FIT_CONTAIN;
    c->opacity = 1.0f;
    c->volume = 1.0f;
}

void project_layer_range(const UwProject *p, const UwLayer *l, f64 *start, f64 *end) {
    f64 total = project_timeline_duration(p);
    f64 s = l->start, e = l->end;
    if (l->anchor_clip[0]) {
        int idx = -1;
        UwClip *c = project_find_clip(p, l->anchor_clip, &idx);
        if (c) {
            f64 cs = project_clip_start(p, idx);
            f64 cd = project_clip_duration(p, c);
            if (e <= s) { s = cs; e = cs + cd; }
            else { s += cs; e += cs; if (e > cs + cd) e = cs + cd; }
        }
    } else if (e <= s) {
        s = 0;
        e = total;
    }
    *start = s;
    *end = e;
}

const char *project_wall_name(UwWallId w) {
    static const char *names[] = { "左墙", "中墙", "右墙", "中墙左侧区域", "中墙右侧区域" };
    return (unsigned)w < UW_REGION_COUNT ? names[w] : "?";
}

bool project_has_scripts(const UwProject *p) {
    for (size_t i = 0; i < uw_vec_len(p->scripts); i++)
        if (p->scripts[i].enabled && project_find_asset(p, p->scripts[i].asset)) return true;
    for (int w = 0; w < UW_REGION_COUNT; w++)
        for (size_t i = 0; i < uw_vec_len(p->walls[w].layers); i++)
            if (p->walls[w].layers[i].type == UW_LAYER_SCRIPT) return true;
    return false;
}

UwAsset *project_find_script(const UwProject *p, const char *id_or_name) {
    if (!id_or_name || !id_or_name[0]) return NULL;
    UwAsset *a = project_find_asset(p, id_or_name);
    if (a && a->type == UW_ASSET_SCRIPT) return a;
    for (size_t i = 0; i < uw_vec_len(p->assets); i++)
        if (p->assets[i].type == UW_ASSET_SCRIPT && p->assets[i].name && !uw_stricmp(p->assets[i].name, id_or_name)) return &p->assets[i];
    return NULL;
}

/* ---- template roles ---------------------------------------------------------------------------------------- */
int project_layer_content_sig(const UwLayer *l) {
    u32 h = 2166136261u;
    const char *s = l->type == UW_LAYER_TEXT ? (l->text.text ? l->text.text : "") : (l->type == UW_LAYER_IMAGE || l->type == UW_LAYER_VIDEO) ? l->asset : "";
    for (; *s; s++) h = (h ^ (u8)*s) * 16777619u;
    return (int)(h & 0x7FFFFFFF);
}

UwRoleContent *project_role_content(UwWall *w, const char *role) {
    if (!role || !role[0]) return NULL;
    for (size_t i = 0; i < uw_vec_len(w->content); i++) if (!strcmp(w->content[i].role, role)) return &w->content[i];
    return NULL;
}

void project_role_content_set(UwWall *w, const char *role, const char *text, const char *asset) {
    if (!role || !role[0]) return;
    UwRoleContent *c = project_role_content(w, role);
    if (!c) {
        UwRoleContent n;
        memset(&n, 0, sizeof n);
        snprintf(n.role, UW_ID_LEN, "%s", role);
        uw_vec_push(w->content, n);
        c = &w->content[uw_vec_len(w->content) - 1];
    }
    if (text) { uw_free(c->text); c->text = uw_strdup(text); }
    if (asset) snprintf(c->asset, UW_ID_LEN, "%s", asset);
}
