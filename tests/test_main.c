/* UltraWall unit tests (run from the build output directory: ctest or uwtests.exe <repo_root>). */
#include "base/base.h"
#include "project/project.h"
#include "project/project_json.h"
#include "project/package.h"
#include "compose/anim.h"
#include "ai/agent.h"
#include "ai/ai_sessions.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static int g_fail, g_pass;
#define CHECK(c) do { if (c) g_pass++; else { g_fail++; printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

static char *g_root;

static char *rootp(const char *rel) { return uw_path_join(g_root, rel); }

static UwProject *load_demo(void) {
    char *p = rootp("tests\\projects\\demo_layers.json");
    void *d;
    size_t n;
    UwProject *pr = NULL;
    if (uw_read_file(p, &d, &n)) {
        char err[256];
        pr = project_from_json((const char *)d, n, err, sizeof err);
        uw_free(d);
    }
    uw_free(p);
    /* make asset paths absolute */
    for (size_t i = 0; pr && i < uw_vec_len(pr->assets); i++) {
        char *abs = rootp(pr->assets[i].src_path);
        for (char *c = abs; *c; c++) if (*c == '/') *c = '\\';
        uw_free(pr->assets[i].src_path);
        pr->assets[i].src_path = abs;
    }
    return pr;
}

static void test_json_roundtrip(void) {
    UwProject *p = load_demo();
    CHECK(p != NULL);
    if (!p) return;
    CHECK(uw_vec_len(p->walls[UW_WALL_LEFT].layers) == 3);
    CHECK(p->walls[UW_WALL_LEFT].bg.effect == UW_FX_AURORA);
    char *a = project_to_json(p, true);
    UwProject *q = project_from_json(a, strlen(a), NULL, 0);
    char *b = project_to_json(q, true);
    CHECK(strcmp(a, b) == 0);
    free(a);
    free(b);
    project_free(q);
    project_free(p);
}

static void test_refl_patch(void) {
    UwLayer l;
    project_defaults_layer(&l, UW_LAYER_TEXT);
    const char *js = "{\"text.size\": 150, \"x\": 321, \"anim_in\": \"typewriter\", \"text\": {\"color\": \"#FF000080\"}}";
    yyjson_doc *d = yyjson_read(js, strlen(js), 0);
    char err[128] = { 0 };
    bool ok = layer_from_json(&l, yyjson_doc_get_root(d), err, sizeof err);
    CHECK(ok);
    CHECK(fabsf(l.text.size - 150) < 1e-3f);
    CHECK(fabsf(l.x - 321) < 1e-3f);
    CHECK(l.anim_in == UW_IN_TYPEWRITER);
    CHECK(fabsf(l.text.color.a - 128 / 255.0f) < 0.01f && l.text.color.r > 0.99f);
    yyjson_doc_free(d);
    const char *bad = "{\"anim_in\": \"spin\"}";
    d = yyjson_read(bad, strlen(bad), 0);
    err[0] = 0;
    CHECK(!layer_from_json(&l, yyjson_doc_get_root(d), err, sizeof err));
    CHECK(strstr(err, "typewriter") != NULL);   /* error lists valid values */
    yyjson_doc_free(d);
    project_layer_free(&l);
}

static void test_timeline(void) {
    UwProject *p = project_new();
    for (int i = 0; i < 3; i++) {
        UwAsset a;
        memset(&a, 0, sizeof a);
        snprintf(a.id, UW_ID_LEN, "a%d", i);
        a.type = UW_ASSET_VIDEO;
        a.info.duration = 10.0;
        a.info.has_video = true;
        uw_vec_push(p->assets, a);
        UwClip c;
        memset(&c, 0, sizeof c);
        snprintf(c.id, UW_ID_LEN, "c%d", i);
        snprintf(c.asset, UW_ID_LEN, "a%d", i);
        c.transition = UW_TR_CROSSFADE;
        c.transition_dur = 1.0;
        uw_vec_push(p->clips, c);
    }
    p->loop = true;
    /* 3 clips of 10 s with 1 s crossfades, looping: 3 * (10 - 1) = 27 s */
    CHECK(fabs(project_timeline_duration(p) - 27.0) < 1e-6);
    CHECK(fabs(project_clip_start(p, 1) - 9.0) < 1e-6);
    CHECK(fabs(project_clip_start(p, 2) - 18.0) < 1e-6);
    p->loop = false;
    CHECK(fabs(project_timeline_duration(p) - 28.0) < 1e-6);
    /* anchored layer */
    UwLayer l;
    project_defaults_layer(&l, UW_LAYER_TEXT);
    snprintf(l.anchor_clip, UW_ID_LEN, "c1");
    l.start = 2;
    l.end = 5;
    f64 s, e;
    project_layer_range(p, &l, &s, &e);
    CHECK(fabs(s - 11.0) < 1e-6 && fabs(e - 14.0) < 1e-6);
    /* entrance animation: invisible before start, fully settled after in_dur */
    l.anim_in = UW_IN_FADE;
    l.in_dur = 1.0f;
    LayerEval ev;
    anim_eval(p, &l, 10.0, 0, &ev);
    CHECK(!ev.visible);
    anim_eval(p, &l, 11.5, 0, &ev);
    CHECK(ev.visible && ev.opacity > 0.3f && ev.opacity < 1.0f);
    anim_eval(p, &l, 13.0, 0, &ev);
    CHECK(fabsf(ev.opacity - 1.0f) < 1e-4f);
    project_layer_free(&l);
    project_free(p);
}

static void test_package(void) {
    UwProject *p = load_demo();
    if (!p) { CHECK(0); return; }
    char tmpdir[MAX_PATH];
    GetTempPathA(MAX_PATH, tmpdir);
    char *path = uw_fmt("%suwtest_%u.uwv", tmpdir, (unsigned)GetCurrentProcessId());
    char err[512];
    bool ok = package_save(path, p, NULL, false, NULL, NULL, err, sizeof err);
    CHECK(ok);
    if (!ok) printf("  save error: %s\n", err);
    i64 size1 = uw_file_size(path);
    UwPackage *pk = package_open(path, err, sizeof err);
    CHECK(pk != NULL);
    if (pk) {
        UwProject *q = package_load_project(pk, err, sizeof err);
        CHECK(q != NULL);
        CHECK(q && uw_vec_len(q->assets) == 2 && q->assets[0].blob != NULL);
        void *data;
        size_t n;
        CHECK(q && package_read_blob(pk, q->assets[1].blob, &data, &n));
        if (q && n) { CHECK(uw_crc32(0, data, n) == q->assets[1].crc); uw_free(data); }
        /* incremental save: change the title only */
        uw_free(q->title);
        q->title = uw_strdup("增量保存测试");
        ok = package_save(path, q, pk, false, NULL, NULL, err, sizeof err);
        CHECK(ok);
        package_close(pk);
        i64 size2 = uw_file_size(path);
        CHECK(size2 > size1 && size2 - size1 < (1 << 20));       /* only manifest + toc appended */
        pk = package_open(path, err, sizeof err);
        UwProject *r = pk ? package_load_project(pk, err, sizeof err) : NULL;
        CHECK(r && !strcmp(r->title, "增量保存测试"));
        CHECK(r && uw_vec_len(r->assets) == 2);
        project_free(r);
        package_close(pk);
        project_free(q);
        /* simulate an interrupted save: garbage at the tail -> previous version recovered */
        FILE *f = fopen(path, "ab");
        if (f) { char junk[5000]; memset(junk, 0x5A, sizeof junk); fwrite(junk, 1, sizeof junk, f); fclose(f); }
        pk = package_open(path, err, sizeof err);
        CHECK(pk != NULL);
        r = pk ? package_load_project(pk, err, sizeof err) : NULL;
        CHECK(r && !strcmp(r->title, "增量保存测试"));
        project_free(r);
        package_close(pk);
    }
    DeleteFileA(path);
    uw_free(path);
    project_free(p);
}


/* AI conversations: create / rename / duplicate / reorder / delete / cite, and reload from disk */
static void test_ai_sessions(void) {
    char tmp[MAX_PATH];
    GetTempPathA(sizeof tmp, tmp);
    char *dir = uw_fmt("%suwtest_sess_%lu", tmp, (unsigned long)GetCurrentProcessId());
    _putenv_s("UW_SETTINGS_DIR", dir);
    char *assets = rootp("assets");
    ai_init(assets);
    ai_sessions_init(true);
    const AiSessionInfo *ls;
    CHECK(ai_sessions_list(&ls) == 1);
    ai_debug_push(true, "第一个会话的问题：左墙用什么配色");
    ai_debug_push(false, "建议深海蓝。");
    char a[24], b[24];
    snprintf(a, sizeof a, "%s", ai_sessions_current());
    snprintf(b, sizeof b, "%s", ai_sessions_new());
    CHECK(strcmp(a, b) != 0);
    CHECK(ai_sessions_list(&ls) == 2 && !strcmp(ls[0].id, b));
    CHECK(ai_sessions_find(a) && strstr(ai_sessions_find(a)->title, "第一个会话") != NULL);
    CHECK(!strcmp(ai_sessions_new(), b));                    /* empty conversation is reused */
    ai_debug_push(true, "second");
    CHECK(ai_sessions_rename(b, "重命名的会话"));
    const char *dup = ai_sessions_duplicate(a);
    CHECK(dup != NULL);
    char d[24];
    snprintf(d, sizeof d, "%s", dup ? dup : "");
    CHECK(ai_sessions_list(&ls) == 3 && !strcmp(ls[2].id, d) && !strcmp(ls[1].id, a));
    CHECK(ai_sessions_move(a, 0) && !strcmp(ai_sessions_list(&ls) ? ls[0].id : "", a));
    char *t = ai_sessions_transcript(a, 0);
    CHECK(t && strstr(t, "深海蓝"));
    uw_free(t);
    char *cite = ai_sessions_citations(uw_fmt("参考 uw://ai/session/%s 的配色", a));
    CHECK(cite && strstr(cite, "深海蓝"));
    uw_free(cite);
    CHECK(ai_sessions_open(a));
    int n;
    ai_messages(&n);
    CHECK(n == 2);
    CHECK(ai_sessions_delete(d) && ai_sessions_list(&ls) == 2);
    /* reload everything from disk */
    ai_sessions_shutdown();
    ai_sessions_init(true);
    CHECK(ai_sessions_list(&ls) == 2 && !strcmp(ai_sessions_current(), a));
    CHECK(!strcmp(ls[0].id, a) && !strcmp(ls[1].title, "重命名的会话"));
    ai_messages(&n);
    CHECK(n == 2);
    ai_shutdown();
    _putenv_s("UW_SETTINGS_DIR", "");
    uw_free(assets);
    uw_free(dir);
}


/* ---- video frame geometry / tracks -------------------------------------------------------------------------- */
static void add_vclip(UwProject *p, const char *name, int w, int h, int rot) {
    UwAsset a;
    memset(&a, 0, sizeof a);
    snprintf(a.id, UW_ID_LEN, "a_%s", name);
    a.type = UW_ASSET_VIDEO;
    a.name = uw_strdup(name);
    a.src_path = uw_strdup("x.mp4");
    a.info.width = w;
    a.info.height = h;
    a.info.rotation = rot;
    a.info.duration = 10.0;
    a.info.has_video = true;
    a.info.has_audio = true;
    uw_vec_push(p->assets, a);
    UwClip c;
    memset(&c, 0, sizeof c);
    snprintf(c.id, UW_ID_LEN, "c_%s", name);
    snprintf(c.asset, UW_ID_LEN, "a_%s", name);
    c.fit = UW_FIT_CONTAIN;
    c.scale = 1.0f;
    c.volume = 1.0f;
    c.fill = p->fill;
    uw_vec_push(p->clips, c);
}

static void reset_clips(UwProject *p) {
    uw_vec_clear(p->clips);
}

static bool closeto(f32 a, f32 b) { return fabsf(a - b) < 1.0f; }

static void test_video_frame(void) {
    UwProject *p = project_new();
    UwRect C = project_wall_rect(p, UW_WALL_CENTER);
    CHECK(closeto(C.w, 3840) && closeto(C.h, 1080));
    /* automatic frame: the first clip's picture, as large as fits the centre wall */
    add_vclip(p, "a", 1920, 1080, 0);
    UwRect F = project_video_frame(p);
    CHECK(!project_video_frame_manual(p));
    CHECK(closeto(F.h, 1080) && closeto(F.w, 1920) && closeto(F.x, C.x + 960));
    UwRect BL = project_wall_rect(p, UW_ZONE_BAR_LEFT), BR = project_wall_rect(p, UW_ZONE_BAR_RIGHT);
    CHECK(closeto(BL.w, 960) && closeto(BR.w, 960) && closeto(BL.x, C.x) && closeto(BR.x, F.x + F.w));
    /* 4:3 (720p stretched to the wall height): wider side areas */
    reset_clips(p);
    add_vclip(p, "b", 960, 720, 0);
    F = project_video_frame(p);
    BL = project_wall_rect(p, UW_ZONE_BAR_LEFT);
    BR = project_wall_rect(p, UW_ZONE_BAR_RIGHT);
    CHECK(closeto(F.h, 1080) && closeto(F.w, 1440) && closeto(BL.w, 1200) && closeto(BR.w, 1200));
    /* 21:9 */
    reset_clips(p);
    add_vclip(p, "c", 1680, 720, 0);
    F = project_video_frame(p);
    CHECK(closeto(F.h, 1080) && closeto(F.w, 2520));
    /* portrait phone clip: rotation swaps width and height */
    reset_clips(p);
    add_vclip(p, "d", 1920, 1080, 90);
    F = project_video_frame(p);
    CHECK(closeto(F.h, 1080) && closeto(F.w, 608));
    /* manual frame: asymmetric side areas */
    reset_clips(p);
    add_vclip(p, "e", 1920, 1080, 0);
    p->vframe[0] = 0.1f; p->vframe[1] = 0.0f; p->vframe[2] = 0.5f; p->vframe[3] = 1.0f;
    CHECK(project_video_frame_manual(p));
    F = project_video_frame(p);
    BL = project_wall_rect(p, UW_ZONE_BAR_LEFT);
    BR = project_wall_rect(p, UW_ZONE_BAR_RIGHT);
    CHECK(closeto(F.x, C.x + 384) && closeto(F.w, 1920) && closeto(BL.w, 384) && closeto(BR.w, 1536));
    /* a clip with its own rectangle ignores the shared frame */
    UwClip *cl = &p->clips[0];
    cl->own_frame = true;
    cl->frame[0] = 0.25f; cl->frame[1] = 0.25f; cl->frame[2] = 0.5f; cl->frame[3] = 0.5f;
    UwRect R = project_clip_rect(p, cl, 1920, 1080);
    CHECK(closeto(R.x, C.x + 960) && closeto(R.y, 270) && closeto(R.w, 1920) && closeto(R.h, 540));
    /* fit modes */
    UwRect box = { 100, 50, 400, 200 };
    UwRect st = project_fit_rect(box, UW_FIT_STRETCH, 1920, 1080, 1080);
    CHECK(closeto(st.w, 400) && closeto(st.h, 200));
    UwRect cv = project_fit_rect(box, UW_FIT_COVER, 1920, 1080, 1080);
    CHECK(closeto(cv.w, 400) && cv.h > 200 && closeto(cv.y + cv.h * 0.5f, 150));
    UwRect ct = project_fit_rect(box, UW_FIT_CONTAIN, 1920, 1080, 1080);
    CHECK(ct.w < 400 + 0.5f && closeto(ct.h, 200) && closeto(ct.x + ct.w * 0.5f, 300));
    UwRect og = project_fit_rect(box, UW_FIT_ORIGINAL, 960, 720, 1080);   /* source pixels 1:1, centred */
    CHECK(closeto(og.w, 960) && closeto(og.h, 720) && closeto(og.x + og.w * 0.5f, 300));
    /* frame <-> fraction conversion round-trips */
    f32 fr[4];
    project_rect_frac(p, R, fr);
    CHECK(fabsf(fr[0] - 0.25f) < 1e-3f && fabsf(fr[3] - 0.5f) < 1e-3f);
    project_free(p);
}

static void test_tracks(void) {
    UwProject *p = project_new();
    p->loop = false;
    add_vclip(p, "main", 1920, 1080, 0);
    CHECK(fabs(project_timeline_duration(p) - 10.0) < 1e-6);
    UwAsset au;
    memset(&au, 0, sizeof au);
    snprintf(au.id, UW_ID_LEN, "a_tone");
    au.type = UW_ASSET_AUDIO;
    au.name = uw_strdup("tone");
    au.src_path = uw_strdup("tone.m4a");
    au.info.duration = 6.0;
    au.info.has_audio = true;
    uw_vec_push(p->assets, au);
    UwTrack t;
    memset(&t, 0, sizeof t);
    snprintf(t.id, UW_ID_LEN, "t_v");
    t.kind = UW_TRACK_VIDEO;
    t.volume = 1.0f;
    uw_vec_push(p->tracks, t);
    snprintf(t.id, UW_ID_LEN, "t_a");
    t.kind = UW_TRACK_AUDIO;
    t.volume = 0.8f;
    t.muted = true;
    uw_vec_push(p->tracks, t);
    CHECK(project_track_number(p, &p->tracks[0]) == 2 && project_track_number(p, &p->tracks[1]) == 2);
    CHECK(!strcmp(project_track_label(p, &p->tracks[0]), "V2") && !strcmp(project_track_label(p, &p->tracks[1]), "A2"));
    CHECK(project_find_track(p, "t_a", NULL) == &p->tracks[1]);
    /* an audio clip that runs past the end of the video lengthens the timeline */
    UwTrackClip tc;
    project_defaults_tclip(&tc);
    snprintf(tc.id, UW_ID_LEN, "k1");
    snprintf(tc.track, UW_ID_LEN, "t_a");
    snprintf(tc.asset, UW_ID_LEN, "a_tone");
    tc.start = 8.0;
    tc.volume = 0.5f;
    tc.fade_in = 0.5f;
    uw_vec_push(p->tclips, tc);
    CHECK(fabs(project_tclip_duration(p, &p->tclips[0]) - 6.0) < 1e-6);
    CHECK(fabs(project_timeline_duration(p) - 14.0) < 1e-6);
    /* trimmed: 2 s of it */
    p->tclips[0].in = 1.0;
    p->tclips[0].out = 3.0;
    CHECK(fabs(project_tclip_duration(p, &p->tclips[0]) - 2.0) < 1e-6 && fabs(project_timeline_duration(p) - 10.0) < 1e-6);
    /* an overlay video clip: default box = the shared frame, own box = its rectangle */
    project_defaults_tclip(&tc);
    snprintf(tc.id, UW_ID_LEN, "k2");
    snprintf(tc.track, UW_ID_LEN, "t_v");
    snprintf(tc.asset, UW_ID_LEN, "a_main");
    tc.start = 2.0;
    tc.out = 4.0;
    uw_vec_push(p->tclips, tc);
    UwRect F = project_video_frame(p), B = project_tclip_box(p, &p->tclips[1]);
    CHECK(closeto(B.w, F.w) && closeto(B.x, F.x));
    p->tclips[1].frame[0] = 0.6f; p->tclips[1].frame[1] = 0.5f; p->tclips[1].frame[2] = 0.3f; p->tclips[1].frame[3] = 0.4f;
    UwRect C = project_wall_rect(p, UW_WALL_CENTER);
    B = project_tclip_box(p, &p->tclips[1]);
    CHECK(closeto(B.x, C.x + 0.6f * C.w) && closeto(B.h, 0.4f * C.h));
    /* the frame, per-clip frames, tracks and track clips survive a save / load */
    p->vframe[0] = 0.2f; p->vframe[1] = 0.0f; p->vframe[2] = 0.4f; p->vframe[3] = 1.0f;
    p->bars_follow = 1;
    p->clips[0].own_frame = true;
    p->clips[0].fit = UW_FIT_ORIGINAL;
    p->clips[0].frame[0] = 0.1f; p->clips[0].frame[1] = 0.2f; p->clips[0].frame[2] = 0.3f; p->clips[0].frame[3] = 0.4f;
    char *a = project_to_json(p, true);
    UwProject *q = project_from_json(a, strlen(a), NULL, 0);
    CHECK(q != NULL);
    if (q) {
        char *b = project_to_json(q, true);
        CHECK(strcmp(a, b) == 0);
        CHECK(uw_vec_len(q->tracks) == 2 && uw_vec_len(q->tclips) == 2);
        CHECK(q->tracks[1].kind == UW_TRACK_AUDIO && q->tracks[1].muted && fabsf(q->tracks[1].volume - 0.8f) < 1e-3f);
        CHECK(!strcmp(q->tclips[0].track, "t_a") && fabs(q->tclips[0].start - 8.0) < 1e-6 && fabsf(q->tclips[0].fade_in - 0.5f) < 1e-3f);
        CHECK(fabs(q->tclips[0].in - 1.0) < 1e-6 && fabs(q->tclips[0].out - 3.0) < 1e-6);
        CHECK(project_video_frame_manual(q) && q->bars_follow == 1 && fabsf(q->vframe[0] - 0.2f) < 1e-3f);
        CHECK(q->clips[0].own_frame && q->clips[0].fit == UW_FIT_ORIGINAL && fabsf(q->clips[0].frame[2] - 0.3f) < 1e-3f);
        free(b);
        project_free(q);
    }
    free(a);
    project_free(p);
}

static void test_version_migration(void) {
    /* projects from before template roles: every layer is replaced by the next template (from_template) */
    UwProject *p = load_demo();
    CHECK(p != NULL);
    if (!p) return;
    bool all = true;
    int n = 0;
    for (int w = 0; w < UW_REGION_COUNT; w++)
        for (size_t i = 0; i < uw_vec_len(p->walls[w].layers); i++) { n++; if (!p->walls[w].layers[i].from_template) all = false; }
    CHECK(n > 0 && all);
    CHECK(p->version == UW_PROJECT_VERSION);
    CHECK(uw_vec_len(p->tracks) == 0 && !project_video_frame_manual(p));
    project_free(p);
}

int main(int argc, char **argv) {
    SetConsoleOutputCP(CP_UTF8);
    uw_log_init(NULL);
    if (argc > 1) g_root = uw_strdup(argv[1]);
    else {
        /* exe lives in build/<cfg>/bin -> repo root is three levels up */
        char *d = uw_exe_dir();
        g_root = uw_fmt("%s\\..\\..\\..", d);
        uw_free(d);
    }
    test_json_roundtrip();
    test_refl_patch();
    test_timeline();
    test_video_frame();
    test_tracks();
    test_version_migration();
    test_package();
    test_ai_sessions();
    printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
