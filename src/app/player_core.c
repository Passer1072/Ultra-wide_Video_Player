#include "player_core.h"
#include "../compose/layers.h"
#include "../project/package.h"
#include "../ui/ui_draw.h"
#include "../interact/interact.h"
#include "../project/project_json.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/* the asset source that was active before the core took over (the editor's open package during an F5 preview) */
static UwAssetSource g_prev_source;
static int g_cores;

void player_core_init(PlayerCore *c, bool audio, const char *audio_device) {
    memset(c, 0, sizeof *c);
    c->audio = audio;
    snprintf(c->audio_device, sizeof c->audio_device, "%s", audio_device ? audio_device : "");
    c->comp = composer_create();
    if (g_cores++ == 0) g_prev_source = g_asset_source;
}

static void drop_project(PlayerCore *c, void *keep_pkg) {
    if (c->ix) { interact_destroy(c->ix); c->ix = NULL; }
    if (c->pb) { playback_destroy(c->pb); c->pb = NULL; }
    if (c->owns_project && c->proj) project_free(c->proj);
    if (c->owns_package && c->package && c->package != keep_pkg) package_close((UwPackage *)c->package);
    c->proj = NULL;
    c->package = NULL;
    c->owns_project = c->owns_package = false;
    c->path[0] = 0;
}

void player_core_unload(PlayerCore *c) {
    drop_project(c, NULL);
    g_asset_source = g_prev_source;
    layers_res_purge(composer_res(c->comp));
}

void player_core_shutdown(PlayerCore *c) {
    drop_project(c, NULL);
    if (c->comp) composer_destroy(c->comp);
    gfx_target_release(&c->canvas);
    if (--g_cores == 0) g_asset_source = g_prev_source;
    memset(c, 0, sizeof *c);
}

bool player_core_loaded(const PlayerCore *c) { return c->proj != NULL && c->pb != NULL; }

void player_core_set_project(PlayerCore *c, UwProject *p, const char *path, void *pkg, bool owns) {
    drop_project(c, pkg);
    /* scripts change the project they run on: a borrowed one (the editor's, F5) gets a private copy */
    bool owns_proj = owns;
    if (!owns && project_has_scripts(p)) {
        UwProject *cp = project_clone(p);
        if (cp) { p = cp; owns_proj = true; }
    }
    c->proj = p;
    c->owns_project = owns_proj;
    c->package = pkg;
    c->owns_package = owns && pkg != NULL;
    /* blobs come from this project's package; a project made of plain files falls back to whatever the host had */
    if (pkg) package_set_asset_source((UwPackage *)pkg);
    else g_asset_source = g_prev_source;
    snprintf(c->path, sizeof c->path, "%s", path ? path : "");
    layers_res_purge(composer_res(c->comp));
    c->pb = playback_create(p, c->audio, c->audio_device[0] ? c->audio_device : NULL);
    playback_play(c->pb);
    if (project_has_scripts(p)) {
        InteractHost host;
        interact_host_for_playback(&host, c->pb);
        c->ix = interact_create(p, &host, IX_LIVE);
        UW_LOGI("player: interactive content (%s)", c->ix ? "scripts running" : "runtime failed to start");
    }
}

bool player_core_interactive(const PlayerCore *c) { return c->ix != NULL; }

bool player_core_pointer(PlayerCore *c, int id, int phase, f32 x, f32 y) {
    if (!c->ix) return false;
    f32 cx, cy;
    bool inside = player_core_to_canvas(c, x, y, &cx, &cy);
    if (!inside && phase == 0) return false;
    return interact_pointer(c->ix, id, phase, cx, cy);
}

bool player_core_load(PlayerCore *c, const char *path, char *err, size_t errn) {
    void *pk = NULL;
    UwProject *p = player_load_project(path, &pk, err, errn);
    if (!p) return false;
    player_core_set_project(c, p, path, pk, true);
    return true;
}

/* ---- test pattern ----------------------------------------------------------------------------------------- */
static void pattern_draw(PlayerCore *c) {
    UwProject *p = c->proj;
    int W = p->canvas_w, H = p->canvas_h;
    gfx_bind_gfx_target(&c->canvas);
    gfx_clear(c->canvas.rtv, uw_rgba(0.05f, 0.05f, 0.06f, 1));
    uidraw_begin(W, H);
    UwColor grid = uw_rgba(1, 1, 1, 0.18f), major = uw_rgba(1, 1, 1, 0.45f);
    for (int x = 0; x <= W; x += 60) uidraw_rect((UwRect){ (f32)x - (x % 240 ? 0.5f : 1.0f), 0, x % 240 ? 1.0f : 2.0f, (f32)H }, x % 240 ? grid : major, ui_radius(0));
    for (int y = 0; y <= H; y += 60) uidraw_rect((UwRect){ 0, (f32)y - (y % 240 ? 0.5f : 1.0f), (f32)W, y % 240 ? 1.0f : 2.0f }, y % 240 ? grid : major, ui_radius(0));
    static const char *names[] = { "左墙", "中墙", "右墙" };
    UwColor cols[] = { uw_hex(0x7C5CFF, 1), uw_hex(0x2FB8E6, 1), uw_hex(0xFF8A3D, 1) };
    for (int w = 0; w < UW_WALL_COUNT; w++) {
        UwRect r = project_wall_rect(p, (UwWallId)w);
        if (r.w < 1) continue;
        uidraw_border(r, cols[w], ui_radius(0), 6);
        f32 cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f;
        f32 rad = UW_MIN(r.w, r.h) * 0.35f;
        uidraw_border((UwRect){ cx - rad, cy - rad, rad * 2, rad * 2 }, uw_rgba(uw_lerpf(cols[w].r, 1, 0.3f), uw_lerpf(cols[w].g, 1, 0.3f), uw_lerpf(cols[w].b, 1, 0.3f), 1), ui_radius(rad), 3);
        uidraw_rect((UwRect){ cx - 1.5f, r.y, 3, r.h }, uw_rgba(1, 1, 1, 0.6f), ui_radius(0));
        uidraw_rect((UwRect){ r.x, cy - 1.5f, r.w, 3 }, uw_rgba(1, 1, 1, 0.6f), ui_radius(0));
        char lab[64];
        snprintf(lab, sizeof lab, "%s  %d × %d", names[w], (int)r.w, (int)r.h);
        uidraw_text_box((UwRect){ r.x, cy - rad - 120, r.w, 80 }, FONT_BOLD, 64, lab, -1, cols[w], 1);
        f32 sm = (f32)p->safe_margin;
        if (sm > 0) uidraw_border((UwRect){ r.x + sm, r.y + sm, r.w - sm * 2, r.h - sm * 2 }, uw_rgba(1, 1, 0.2f, 0.5f), ui_radius(0), 2);
    }
    uidraw_flush(c->canvas.rtv);
}

/* ---- frame ---------------------------------------------------------------------------------------------------- */
void player_core_compose(PlayerCore *c, bool mips) {
    if (!player_core_loaded(c)) return;
    playback_update(c->pb);
    gfx_target_ensure(&c->canvas, c->proj->canvas_w, c->proj->canvas_h, UW_CANVAS_FORMAT, mips);
    if (c->test_pattern) pattern_draw(c);
    else {
        ComposeFrame cf;
        playback_compose_input(c->pb, &cf);
        if (c->ix) {
            interact_update(c->ix, cf.t_free);
            cf.black = UW_MAX(cf.black, interact_black(c->ix));
        }
        composer_render(c->comp, &cf, &c->canvas);
    }
}

void player_core_present(PlayerCore *c, ID3D11RenderTargetView *rtv, int rt_w, int rt_h, UwRect area, const UwRect *view) {
    if (!c->canvas.srv) return;
    UwRect src = view ? *view : (UwRect){ 0, 0, (f32)c->canvas.w, (f32)c->canvas.h };
    if (src.w < 1 || src.h < 1) return;
    f32 sc = UW_MIN(area.w / src.w, area.h / src.h);
    c->dst = (UwRect){ area.x + (area.w - src.w * sc) * 0.5f, area.y + (area.h - src.h * sc) * 0.5f, src.w * sc, src.h * sc };
    c->src = src;
    UwWarpParams wp;
    project_warp_params(c->proj, &wp);
    if (wp.on) {
        /* corner correction: what leaves this program for the walls is pre-warped (docs: 畸变矫正) */
        composer_present_warp(&c->canvas, rtv, rt_w, rt_h, c->dst, src, &wp);
    } else if (view) {
        if (c->dst.w < src.w * 0.95f && c->canvas.mips > 1) ID3D11DeviceContext_GenerateMips(g_gfx->ctx, c->canvas.srv);
        composer_present_region(&c->canvas, rtv, rt_w, rt_h, c->dst, src);
    } else {
        composer_present(&c->canvas, rtv, rt_w, rt_h, c->dst, true);
    }
    /* standby fades to black */
    f32 target = c->standby ? 1.0f : 0.0f;
    c->standby_fade += (target - c->standby_fade) * 0.12f;
    if (fabsf(target - c->standby_fade) < 0.002f) c->standby_fade = target;
    if (c->standby_fade > 0.001f) {
        uidraw_begin(rt_w, rt_h);
        uidraw_rect(c->dst, uw_rgba(0, 0, 0, c->standby_fade), ui_radius(0));
        uidraw_flush(rtv);
    }
}

bool player_core_to_canvas(const PlayerCore *c, f32 x, f32 y, f32 *cx, f32 *cy) {
    if (c->dst.w < 1 || c->dst.h < 1) return false;
    f32 u = (x - c->dst.x) / c->dst.w, v = (y - c->dst.y) / c->dst.h;
    *cx = c->src.x + u * c->src.w;
    *cy = c->src.y + v * c->src.h;
    if (c->proj) {       /* a touch lands on the corrected picture: back to canvas coordinates */
        UwWarpParams wp;
        project_warp_params(c->proj, &wp);
        if (wp.on) *cy = project_unwarp_y(&wp, *cx, *cy);
    }
    return u >= 0 && u <= 1 && v >= 0 && v <= 1;
}

/* ---- transport --------------------------------------------------------------------------------------------- */
void player_core_command(PlayerCore *c, PlayerCmd cmd, f64 value, const char *str) {
    if (cmd == PCMD_LOAD_PROJECT) {
        if (!str || !str[0]) return;
        if (!strcmp(str, c->path) && player_core_loaded(c)) {      /* already showing it: just wake up */
            PlaybackStatus st;
            playback_status(c->pb, &st);
            c->standby = false;
            if (!st.playing) playback_play(c->pb);
            return;
        }
        char err[256];
        if (player_core_load(c, str, err, sizeof err)) { c->standby = false; UW_LOGI("player: switched to %s", str); }
        else UW_LOGE("player: cannot load %s: %s", str, err);
        return;
    }
    if (cmd == PCMD_TEST_PATTERN) { c->test_pattern = value > 0.5; return; }
    if (cmd == PCMD_EVENT) { if (c->ix && str && str[0]) interact_event(c->ix, str, NULL); return; }
    if (!player_core_loaded(c)) return;
    PlaybackStatus st;
    playback_status(c->pb, &st);
    switch (cmd) {
    case PCMD_PLAY: if (!st.playing) playback_play(c->pb); c->standby = false; break;
    case PCMD_PAUSE: if (st.playing) playback_pause(c->pb); break;
    case PCMD_TOGGLE: playback_toggle(c->pb); break;
    case PCMD_NEXT: playback_step_clip(c->pb, 1); break;
    case PCMD_PREV: playback_step_clip(c->pb, -1); break;
    case PCMD_SEEK: playback_seek(c->pb, value); break;
    case PCMD_VOLUME: playback_set_volume(c->pb, (f32)value); break;
    case PCMD_MUTE: playback_set_muted(c->pb, value > 0.5); break;
    case PCMD_STANDBY: c->standby = true; if (st.playing) playback_pause(c->pb); break;
    case PCMD_WAKE: c->standby = false; if (!st.playing) playback_play(c->pb); break;
    default: break;
    }
}

bool player_core_key(PlayerCore *c, const UwEvent *e) {
    if (!player_core_loaded(c)) return false;
    if (c->ix) interact_key(c->ix, e->key, true);
    PlaybackStatus st;
    playback_status(c->pb, &st);
    f64 step = (e->mods & UW_MOD_SHIFT) ? 30.0 : 5.0;
    switch (e->key) {
    case VK_SPACE: playback_toggle(c->pb); return true;
    case VK_LEFT: playback_seek(c->pb, UW_MAX(st.time - step, 0.0)); return true;
    case VK_RIGHT: playback_seek(c->pb, UW_MIN(st.time + step, st.duration - 0.05)); return true;
    case VK_PRIOR: playback_step_clip(c->pb, -1); return true;
    case VK_NEXT: playback_step_clip(c->pb, 1); return true;
    case VK_HOME: playback_seek(c->pb, 0); return true;
    case 'M': playback_set_muted(c->pb, !st.muted); return true;
    case VK_UP: playback_set_volume(c->pb, st.volume + 0.1f); return true;
    case VK_DOWN: playback_set_volume(c->pb, st.volume - 0.1f); return true;
    case 'B': c->standby = !c->standby; return true;
    case 'T': c->test_pattern = !c->test_pattern; return true;
    default: return false;
    }
}
