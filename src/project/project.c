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

UwProject *project_new(void) {
    UwProject *p = UW_NEW(UwProject);
    p->version = UW_PROJECT_VERSION;
    p->title = uw_strdup("未命名项目");
    p->canvas_w = 7680;
    p->canvas_h = 1080;
    p->split[0] = 1920;
    p->split[1] = 5760;
    p->safe_margin = 60;
    project_defaults_fill(&p->fill);
    for (int i = 0; i < UW_REGION_COUNT; i++) wall_defaults(&p->walls[i].bg);
    p->walls[UW_WALL_CENTER].bg.type = UW_BG_COLOR;
    p->walls[UW_WALL_CENTER].bg.c1 = uw_hex(0x000000, 1);
    for (int i = UW_ZONE_BAR_LEFT; i <= UW_ZONE_BAR_RIGHT; i++) p->walls[i].bg.type = UW_BG_VIDEO_BLUR;   /* default: blur extension */
    p->loop = true;
    p->bgm_volume = 0.8f;
    p->master_volume = 1.0f;
    return p;
}

void project_layer_free(UwLayer *l) {
    uw_free(l->name);
    uw_free(l->text.text);
    uw_free(l->text.font);
    for (int k = 0; k < UW_PROP_COUNT; k++) uw_vec_free(l->keys[k]);
    memset(l, 0, sizeof *l);
}

void project_free(UwProject *p) {
    if (!p) return;
    for (size_t i = 0; i < uw_vec_len(p->assets); i++) {
        uw_free(p->assets[i].name);
        uw_free(p->assets[i].src_path);
        uw_free(p->assets[i].blob);
    }
    uw_vec_free(p->assets);
    uw_vec_free(p->clips);
    for (int w = 0; w < UW_REGION_COUNT; w++) {
        for (size_t i = 0; i < uw_vec_len(p->walls[w].layers); i++) project_layer_free(&p->walls[w].layers[i]);
        uw_vec_free(p->walls[w].layers);
        for (size_t i = 0; i < uw_vec_len(p->walls[w].content); i++) uw_free(p->walls[w].content[i].text);
        uw_vec_free(p->walls[w].content);
    }
    uw_vec_free(p->tracks);
    uw_vec_free(p->tclips);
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

UwWallId project_region_source(const UwProject *p, UwWallId w) {
    if (p->wall_link == UW_LINK_NONE) return w;
    if (w == UW_WALL_RIGHT) return UW_WALL_LEFT;
    if (w == UW_ZONE_BAR_RIGHT) return UW_ZONE_BAR_LEFT;
    return w;
}

bool project_region_mirrored(const UwProject *p, UwWallId w) {
    return p->wall_link == UW_LINK_MIRROR && (w == UW_WALL_RIGHT || w == UW_ZONE_BAR_RIGHT);
}

bool project_region_custom(const UwProject *p, UwWallId w) {
    if ((int)w < 0 || w >= UW_REGION_COUNT) return false;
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
