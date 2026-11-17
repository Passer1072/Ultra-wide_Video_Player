/* Interactive runtime glue: a host that drives the playback engine, and the headless test run. */
#include "interact.h"
#include "../engine/playback.h"
#include "../compose/compose.h"
#include "../project/project_json.h"
#include "yyjson.h"
#include "stb_image_write.h"

/* ---- host: playback ----------------------------------------------------------------------------------------------- */
static void pb_video(void *u, const char *op, f64 a, f64 b) {
    Playback *pb = (Playback *)u;
    UwProject *p = playback_project(pb);
    PlaybackStatus st;
    playback_status(pb, &st);
    if (!strcmp(op, "play")) { if (!st.playing) playback_play(pb); }
    else if (!strcmp(op, "pause")) { if (st.playing) playback_pause(pb); }
    else if (!strcmp(op, "toggle")) playback_toggle(pb);
    else if (!strcmp(op, "seek")) playback_seek(pb, UW_CLAMP(a, 0.0, UW_MAX(st.duration - 0.05, 0.0)));
    else if (!strcmp(op, "next")) playback_step_clip(pb, 1);
    else if (!strcmp(op, "prev")) playback_step_clip(pb, -1);
    else if (!strcmp(op, "volume")) playback_set_volume(pb, (f32)a);
    else if (!strcmp(op, "mute")) playback_set_muted(pb, a > 0.5);
    else if (!strcmp(op, "release")) playback_set_hold(pb, -1);
    else if (!strcmp(op, "hold")) playback_set_hold(pb, (int)a);
    else if (!strcmp(op, "goto")) {
        int k = (int)a;
        if (k < 0 || k >= (int)uw_vec_len(p->clips)) return;
        playback_jump(pb, k);
        if (b > 0.5) playback_set_hold(pb, k);
        if (!st.playing) playback_play(pb);
    }
}

static void pb_status(void *u, InteractVideo *v) {
    Playback *pb = (Playback *)u;
    PlaybackStatus st;
    playback_status(pb, &st);
    v->playing = st.playing;
    v->waiting = st.waiting;
    v->time = st.time;
    v->duration = st.duration;
    v->clip = st.clip_index;
    v->clip_count = (int)uw_vec_len(playback_project(pb)->clips);
    v->loop_count = st.iteration;
    v->hold = st.hold;
}

static void pb_sound(void *u, const char *asset, f32 vol) {
    Playback *pb = (Playback *)u;
    playback_play_sound(pb, project_find_asset(playback_project(pb), asset), vol);
}

void interact_host_for_playback(InteractHost *out, struct Playback *pb) {
    memset(out, 0, sizeof *out);
    out->user = pb;
    out->video = pb_video;
    out->video_status = pb_status;
    out->sound = pb_sound;
}

/* ---- headless test run ------------------------------------------------------------------------------------------ */
typedef struct TestEv { f64 t; char kind[16]; f32 x, y; char name[64]; bool done; } TestEv;

static int parse_events(const char *s, TestEv *out, int max) {
    int n = 0;
    if (!s) return 0;
    char *buf = uw_strdup(s);
    for (char *tok = strtok(buf, ";\n"); tok && n < max; tok = strtok(NULL, ";\n")) {
        TestEv e;
        memset(&e, 0, sizeof e);
        char a[64] = "", b[64] = "", c[64] = "";
        double t = 0;
        int k = sscanf(tok, " %lf , %15[^,] , %63[^,] , %63[^,]", &t, e.kind, a, b);
        if (k < 2) continue;
        e.t = t;
        if (!strcmp(e.kind, "event") || !strcmp(e.kind, "key")) snprintf(e.name, sizeof e.name, "%s", a);
        else { e.x = (f32)atof(a); e.y = (f32)atof(b); }
        UW_UNUSED(c);
        out[n++] = e;
    }
    uw_free(buf);
    return n;
}

static int key_vk(const char *name) {
    if (!strcmp(name, "space")) return 0x20;
    if (!strcmp(name, "enter")) return 0x0D;
    if (!strcmp(name, "left")) return 0x25;
    if (!strcmp(name, "up")) return 0x26;
    if (!strcmp(name, "right")) return 0x27;
    if (!strcmp(name, "down")) return 0x28;
    if (strlen(name) == 1 && name[0] >= 'a' && name[0] <= 'z') return name[0] - 'a' + 'A';
    if (strlen(name) == 1 && name[0] >= '0' && name[0] <= '9') return name[0];
    return 0;
}

int interact_test_run(UwProject *proj, int frames, const char *events, const char *png, int png_div, char **report) {
    UwProject *p = project_clone(proj);
    if (!p) return 1;
    Composer *comp = composer_create();
    Playback *pb = playback_create(p, false, NULL);
    playback_play(pb);
    InteractHost host;
    interact_host_for_playback(&host, pb);
    u32 log_from = interact_log_serial();
    int log_first = interact_log_count();
    Interact *ix = interact_create(p, &host, IX_LIVE);
    GfxTarget canvas = { 0 };
    gfx_target_ensure(&canvas, p->canvas_w, p->canvas_h, UW_CANVAS_FORMAT, false);
    TestEv ev[64];
    int nev = parse_events(events, ev, 64);
    frames = UW_CLAMP(frames, 1, 36000);
    f64 t0 = uw_time_now();
    for (int f = 0; f < frames; f++) {
        f64 t = f / 60.0;
        /* real-time pacing: the video plays at its own speed, so scripts that react to it see what a player would */
        while (uw_time_now() - t0 < t) uw_sleep_ms(1);
        playback_update(pb);
        ComposeFrame cf;
        playback_compose_input(pb, &cf);
        cf.t_free = t;                      /* simulated time: the run does not depend on how fast this machine is */
        for (int i = 0; i < nev; i++) {
            TestEv *e = &ev[i];
            if (e->done || e->t > t) continue;
            e->done = true;
            if (!strcmp(e->kind, "down")) interact_pointer(ix, 1, 0, e->x, e->y);
            else if (!strcmp(e->kind, "move")) interact_pointer(ix, 1, 1, e->x, e->y);
            else if (!strcmp(e->kind, "up")) interact_pointer(ix, 1, 2, e->x, e->y);
            else if (!strcmp(e->kind, "tap")) { interact_pointer(ix, 1, 0, e->x, e->y); interact_pointer(ix, 1, 2, e->x, e->y); }
            else if (!strcmp(e->kind, "event")) interact_event(ix, e->name, NULL);
            else if (!strcmp(e->kind, "key")) { int vk = key_vk(e->name); if (vk) { interact_key(ix, vk, true); interact_key(ix, vk, false); } }
        }
        interact_update(ix, t);
        cf.black = UW_MAX(cf.black, interact_black(ix));
        composer_render(comp, &cf, &canvas);
        if ((f & 15) == 15) gfx_finish();   /* keep the GPU queue short */
    }
    f64 elapsed = uw_time_now() - t0;
    int running = 0, failed = 0;
    interact_counts(ix, &running, &failed);
    int rc = failed ? 2 : 0;
    if (png) {
        size_t n = (size_t)canvas.w * canvas.h * 4;
        u8 *px = (u8 *)uw_alloc(n);
        if (composer_readback(&canvas, px)) {
            int w = canvas.w, h = canvas.h, d = UW_MAX(png_div, 1);
            int nw = w / d, nh = h / d;
            u8 *thumb_px = (u8 *)uw_alloc((size_t)nw * nh * 4);
            for (int y = 0; y < nh; y++)
                for (int x = 0; x < nw; x++)
                    for (int c = 0; c < 4; c++) {
                        int acc = 0;
                        for (int yy = 0; yy < d; yy++)
                            for (int xx = 0; xx < d; xx++) acc += px[((size_t)(y * d + yy) * w + (size_t)(x * d + xx)) * 4 + c];
                        thumb_px[((size_t)y * nw + x) * 4 + c] = (u8)(acc / (d * d));
                    }
            stbi_write_png(png, nw, nh, 4, thumb_px, nw * 4);
            uw_free(thumb_px);
        }
        uw_free(px);
    }
    if (report) {
        yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
        yyjson_mut_val *o = yyjson_mut_obj(d);
        yyjson_mut_doc_set_root(d, o);
        yyjson_mut_obj_add_bool(d, o, "ok", failed == 0);
        yyjson_mut_obj_add_int(d, o, "frames", frames);
        yyjson_mut_obj_add_real(d, o, "seconds_simulated", frames / 60.0);
        yyjson_mut_obj_add_real(d, o, "ms_per_frame", elapsed * 1000.0 / frames);
        yyjson_mut_obj_add_int(d, o, "scripts_running", running);
        yyjson_mut_obj_add_int(d, o, "scripts_failed", failed);
        yyjson_mut_val *errs = yyjson_mut_arr(d), *logs = yyjson_mut_arr(d);
        int total = interact_log_count();
        u32 added = interact_log_serial() - log_from;
        int first = (int)UW_MAX((i64)total - (i64)added, 0);
        UW_UNUSED(log_first);
        for (int i = first; i < total; i++) {
            const IxLogEntry *e = interact_log_get(i);
            yyjson_mut_val *eo = yyjson_mut_obj(d);
            yyjson_mut_obj_add_strcpy(d, eo, "script", e->source);
            if (e->line) yyjson_mut_obj_add_int(d, eo, "line", e->line);
            yyjson_mut_obj_add_strcpy(d, eo, "text", e->text);
            yyjson_mut_arr_append(e->level == IX_LOG_ERROR ? errs : logs, eo);
        }
        yyjson_mut_obj_add_val(d, o, "errors", errs);
        yyjson_mut_obj_add_val(d, o, "log", logs);
        char *js = yyjson_mut_write(d, YYJSON_WRITE_PRETTY_TWO_SPACES, NULL);
        *report = uw_strdup(js ? js : "{}");
        free(js);
        yyjson_mut_doc_free(d);
    }
    interact_destroy(ix);
    gfx_target_release(&canvas);
    playback_destroy(pb);
    composer_destroy(comp);
    project_free(p);
    return rc;
}
