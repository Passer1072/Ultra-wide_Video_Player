/* UltraWall unit tests (run from the build output directory: ctest or uwtests.exe <repo_root>). */
#include "base/base.h"
#include "project/project.h"
#include "project/project_json.h"
#include "project/package.h"
#include "project/venue.h"
#include "project/refl.h"
#include "compose/layers.h"
#include "compose/animcode.h"
#include "compose/fxcode.h"
#include "compose/plugins.h"
#include "vision/cutout.h"
#include "compose/anim.h"
#include "ai/agent.h"
#include "ai/ai_sessions.h"
#include "interact/interact.h"
#include "vision/asr.h"
#include <math.h>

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

/* saving never dies on one missing file; blobs dropped from the newest TOC are found in earlier saves; a whole-file
   rewrite works while this process still reads the file */
static void test_package_robust(void) {
    UwProject *p = load_demo();
    if (!p) { CHECK(0); return; }
    char tmpdir[MAX_PATH];
    GetTempPathA(MAX_PATH, tmpdir);
    char *path = uw_fmt("%suwtest_rb_%u.uwv", tmpdir, (unsigned)GetCurrentProcessId());
    char err[512];
    CHECK(package_save(path, p, NULL, false, NULL, NULL, err, sizeof err));
    UwPackage *pk = package_open(path, err, sizeof err);
    UwProject *q = pk ? package_load_project(pk, err, sizeof err) : NULL;
    CHECK(q && uw_vec_len(q->assets) == 2);
    if (!q) { package_close(pk); project_free(p); DeleteFileA(path); uw_free(path); return; }
    /* delete asset 1 and save: its blob leaves the newest TOC */
    UwAsset gone = q->assets[1];
    uw_vec_remove(q->assets, 1);
    CHECK(package_save(path, q, pk, false, NULL, NULL, err, sizeof err));
    package_close(pk);
    /* undo the deletion with the source file unreachable: the blob comes back from the earlier save */
    pk = package_open(path, err, sizeof err);
    UwProject *r = pk ? package_load_project(pk, err, sizeof err) : NULL;
    CHECK(r && uw_vec_len(r->assets) == 1);
    uw_free(gone.src_path);
    gone.src_path = uw_strdup("Z:\\uwtest-nowhere\\gone.png");
    CHECK(pk && package_has_blob(pk, gone.blob));
    if (r) uw_vec_push(r->assets, gone);
    else { uw_free(gone.name); uw_free(gone.src_path); uw_free(gone.blob); uw_free(gone.code); }
    CHECK(r && package_save(path, r, pk, false, NULL, NULL, err, sizeof err));
    CHECK(package_save_warning()[0] == 0);
    /* an asset whose data is nowhere: the save succeeds with a warning */
    if (r) {
        UwAsset ghost;
        memset(&ghost, 0, sizeof ghost);
        snprintf(ghost.id, UW_ID_LEN, "ghost1");
        ghost.type = UW_ASSET_IMAGE;
        ghost.name = uw_strdup("ghost.png");
        ghost.src_path = uw_strdup("Z:\\uwtest-nowhere\\ghost.png");
        uw_vec_push(r->assets, ghost);
        CHECK(package_save(path, r, pk, false, NULL, NULL, err, sizeof err));
        CHECK(strstr(package_save_warning(), "ghost.png") != NULL);
    }
    /* compact (whole-file rewrite) while a decoder-style handle reads the file */
    UwMediaIo io;
    memset(&io, 0, sizeof io);
    bool have_io = r && package_blob_io(pk, r->assets[0].blob, &io);
    CHECK(have_io);
    bool ok = r && package_save(path, r, pk, true, NULL, NULL, err, sizeof err);
    CHECK(ok);
    if (!ok) printf("  compact save error: %s\n", err);
    if (have_io) io.close(io.user);
    package_close(pk);
    pk = package_open(path, err, sizeof err);
    UwProject *s2 = pk ? package_load_project(pk, err, sizeof err) : NULL;
    CHECK(s2 && uw_vec_len(s2->assets) == 3 && s2->assets[1].blob && package_has_blob(pk, s2->assets[1].blob));
    project_free(s2);
    package_close(pk);
    project_free(r);
    project_free(q);
    project_free(p);
    DeleteFileA(path);
    uw_free(path);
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

/* ---- interactive scripts ------------------------------------------------------------------------------------------ */
/* a project with one director script (runs without a picture, so no GPU is needed) */
static UwProject *ix_project(const char *code) {
    UwProject *p = project_new();
    UwAsset a;
    memset(&a, 0, sizeof a);
    snprintf(a.id, UW_ID_LEN, "s1");
    a.type = UW_ASSET_SCRIPT;
    a.name = uw_strdup("t.lua");
    a.code = uw_strdup(code);
    uw_vec_push(p->assets, a);
    UwScriptRef r;
    memset(&r, 0, sizeof r);
    snprintf(r.asset, UW_ID_LEN, "s1");
    r.enabled = true;
    uw_vec_push(p->scripts, r);
    return p;
}

static bool log_has(const char *needle) {
    for (int i = 0; i < interact_log_count(); i++) {
        const IxLogEntry *e = interact_log_get(i);
        if (e && strstr(e->text, needle)) return true;
    }
    return false;
}

/* runs `frames` updates at 60 fps; returns the instance status (1 running, 2 failed) */
static int ix_run(const char *code, int frames, char *err, size_t errn, f64 *ms) {
    UwProject *p = ix_project(code);
    Interact *ix = interact_create(p, NULL, IX_LIVE);
    f64 t0 = uw_time_now();
    for (int f = 0; f < frames; f++) interact_update(ix, f / 60.0);
    if (ms) *ms = (uw_time_now() - t0) * 1000.0;
    int st = interact_status(ix, NULL, "s1", err, errn);
    interact_destroy(ix);
    project_free(p);
    return st;
}

static void test_interact_sandbox(void) {
    char err[300];
    interact_log_clear();
    int st = ix_run("print('libs', type(os), type(io), type(load), type(dofile), type(string.dump), type(debug), type(package))\n", 2, err, sizeof err, NULL);
    CHECK(st == 1);
    CHECK(log_has("libs  nil  nil  nil  nil  nil  nil  nil"));
    /* trying to use them is an error that stops the script, nothing else */
    st = ix_run("function init() os.execute('calc') end\n", 2, err, sizeof err, NULL);
    CHECK(st == 2);
    /* endless loop: stopped by the time limit, quickly */
    f64 ms = 0;
    st = ix_run("function update(dt) while true do end end\n", 3, err, sizeof err, &ms);
    CHECK(st == 2);
    CHECK(strstr(err, "超") != NULL);
    CHECK(ms < 2000);
    /* pcall must not swallow the stop */
    st = ix_run("function update(dt) while true do pcall(function() while true do end end) end end\n", 3, err, sizeof err, &ms);
    CHECK(st == 2);
    CHECK(ms < 2000);
    /* memory cap */
    st = ix_run("function init() local t = {} for i = 1, 1e9 do t[i] = string.rep('x', 4096) .. i end end\n", 1, err, sizeof err, NULL);
    CHECK(st == 2);
    CHECK(strstr(err, "内存") != NULL || strstr(err, "memory") != NULL);
    /* a good script after all that still runs (the runtime survives) */
    st = ix_run("local n = 0\nfunction update(dt) n = n + 1 end\n", 5, err, sizeof err, NULL);
    CHECK(st == 1);
}

static void test_interact_probe(void) {
    ScriptInfo si;
    CHECK(!interact_probe("function draw(g)\n  g.rect(0, 0, 10, 10\nend\n", "bad.lua", &si));
    CHECK(si.error_line == 3 || si.error_line == 2);
    CHECK(si.error[0] != 0);
    script_info_free(&si);
    const char *code =
        "uw.meta{ name = \"测试组件\", description = \"说明\", kind = \"component\", size = { 640, 480 } }\n"
        "uw.param{ name = \"color\", type = \"color\", default = \"#22D3EE\", label = \"颜色\" }\n"
        "uw.param{ name = \"radius\", type = \"number\", default = 320, min = 60, max = 1200, step = 10 }\n"
        "uw.param{ name = \"mode\", type = \"choice\", default = \"a\", options = { \"a\", \"b\", \"c\" } }\n"
        "uw.param{ name = \"on\", default = true }\n"
        "print('probe output must not reach the console')\n";
    interact_log_clear();
    CHECK(interact_probe(code, "c.lua", &si));
    CHECK(interact_log_count() == 0);
    CHECK(!strcmp(si.title, "测试组件") && !strcmp(si.kind, "component"));
    CHECK(fabsf(si.size[0] - 640) < 0.5f && fabsf(si.size[1] - 480) < 0.5f);
    CHECK(uw_vec_len(si.params) == 4);
    if (uw_vec_len(si.params) == 4) {
        CHECK(!strcmp(si.params[0].type, "color") && !strcmp(si.params[0].def_json, "\"#22D3EE\""));
        CHECK(!strcmp(si.params[1].type, "number") && si.params[1].min == 60 && si.params[1].max == 1200);
        CHECK(!strcmp(si.params[2].options, "a|b|c"));
        CHECK(!strcmp(si.params[3].type, "bool"));   /* inferred from the default */
    }
    char *merged = interact_params_with_defaults(&si, "{\"radius\":500,\"extra\":1}");
    CHECK(strstr(merged, "\"radius\":500") != NULL);
    CHECK(strstr(merged, "\"color\":\"#22D3EE\"") != NULL);
    CHECK(strstr(merged, "\"extra\":1") != NULL);
    uw_free(merged);
    script_info_free(&si);
    /* every built-in component compiles and declares itself */
    char *dir = rootp("assets\\interactive\\components\\*.lua");
    wchar_t *w = uw_utf8_to_wide(dir);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(w, &fd);
    int n = 0;
    if (h != INVALID_HANDLE_VALUE) {
        do {
            char *fn = uw_wide_to_utf8(fd.cFileName);
            char *rel = uw_fmt("assets\\interactive\\components\\%s", fn);
            char *path = rootp(rel);
            void *data;
            size_t size;
            if (uw_read_file(path, &data, &size)) {
                char *src = uw_strndup((const char *)data, size);
                bool ok = interact_probe(src, fn, &si);
                if (!ok || !si.title[0]) printf("FAIL component %s: %s\n", fn, si.error);
                CHECK(ok && si.title[0] && si.description[0]);
                script_info_free(&si);
                uw_free(src);
                uw_free(data);
                n++;
            }
            uw_free(path);
            uw_free(rel);
            uw_free(fn);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    uw_free(w);
    uw_free(dir);
    CHECK(n >= 9);
}

static void test_interact_events(void) {
    char err[300];
    interact_log_clear();
    /* timers, coroutines, events between scripts */
    int st = ix_run(
        "function init()\n"
        "  uw.after(0.5, function() print('after') end)\n"
        "  uw.on('ping', function(d) print('got', d.v) end)\n"
        "  uw.run(function() uw.wait(0.25); print('waited'); uw.emit('ping', { v = 7 }) end)\n"
        "  local o = { x = 0 }\n"
        "  uw.tween(o, { x = 100 }, 0.3, 'linear', function() print('tween', math.floor(o.x)) end)\n"
        "end\n", 60, err, sizeof err, NULL);
    CHECK(st == 1);
    CHECK(log_has("after"));
    CHECK(log_has("waited"));
    CHECK(log_has("got  7"));
    CHECK(log_has("tween  100"));
    /* touches that hit no component go to directors (on_pointer / on_tap) and to uw.on("touch") */
    UwProject *p = ix_project(
        "function init() uw.on('touch', function(e) print('touch', math.floor(e.x)) end) end\n"
        "function on_tap(e) print('tap', math.floor(e.x), math.floor(e.y)) end\n"
        "function on_event(name, data) print('event', name) end\n");
    Interact *ix = interact_create(p, NULL, IX_LIVE);
    interact_log_clear();
    interact_update(ix, 0);
    interact_pointer(ix, 1, 0, 100, 200);
    interact_pointer(ix, 1, 2, 102, 201);
    interact_event(ix, "remote_go", NULL);
    interact_update(ix, 1.0 / 60);
    CHECK(log_has("touch  100"));
    CHECK(log_has("tap  102  201"));
    CHECK(log_has("event  remote_go"));
    /* a long press is not a tap */
    interact_log_clear();
    interact_pointer(ix, 2, 0, 300, 300);
    interact_pointer(ix, 2, 1, 600, 300);
    interact_pointer(ix, 2, 2, 600, 300);
    CHECK(!log_has("tap"));
    /* the editor's passive mode: no input */
    InteractButton b[4];
    CHECK(interact_buttons(ix, b, 4) == 0);
    interact_destroy(ix);
    Interact *pv = interact_create(p, NULL, IX_PASSIVE);
    interact_update(pv, 0);
    CHECK(!interact_pointer(pv, 1, 0, 100, 200));
    interact_destroy(pv);
    project_free(p);
}

static void test_interact_json(void) {
    UwProject *p = project_new();
    UwAsset a;
    memset(&a, 0, sizeof a);
    snprintf(a.id, UW_ID_LEN, "s_comp");
    a.type = UW_ASSET_SCRIPT;
    a.name = uw_strdup("组件.lua");
    a.code = uw_strdup("-- 中文注释 \"引号\" \\ 反斜杠\nfunction draw(g)\n\tg.text('a\\nb', 0, 0)\nend\n");
    uw_vec_push(p->assets, a);
    UwLayer l;
    project_defaults_layer(&l, UW_LAYER_SCRIPT);
    snprintf(l.id, UW_ID_LEN, "L_ix");
    snprintf(l.asset, UW_ID_LEN, "s_comp");
    l.name = uw_strdup("互动");
    l.params = uw_strdup("{\"color\":\"#FF0000\",\"n\":3,\"on\":false}");
    l.w = 800;
    l.h = 600;
    uw_vec_push(p->walls[UW_WALL_LEFT].layers, l);
    UwScriptRef r;
    memset(&r, 0, sizeof r);
    snprintf(r.asset, UW_ID_LEN, "s_comp");
    r.enabled = true;
    r.params = uw_strdup("{\"idle\":1}");
    uw_vec_push(p->scripts, r);
    CHECK(project_has_scripts(p));
    CHECK(project_find_script(p, "组件.lua") != NULL);
    char *js = project_to_json(p, false);
    char err[256];
    UwProject *q = project_from_json(js, strlen(js), err, sizeof err);
    CHECK(q != NULL);
    if (q) {
        const UwAsset *qa = project_find_asset(q, "s_comp");
        CHECK(qa && qa->type == UW_ASSET_SCRIPT && qa->code && !strcmp(qa->code, a.code));
        CHECK(uw_vec_len(q->walls[UW_WALL_LEFT].layers) == 1);
        if (uw_vec_len(q->walls[UW_WALL_LEFT].layers) == 1) {
            const UwLayer *ql = &q->walls[UW_WALL_LEFT].layers[0];
            CHECK(ql->type == UW_LAYER_SCRIPT && !strcmp(ql->asset, "s_comp"));
            CHECK(ql->params && strstr(ql->params, "\"n\":3") && strstr(ql->params, "\"on\":false"));
            CHECK(fabsf(ql->w - 800) < 1e-3f);
        }
        CHECK(uw_vec_len(q->scripts) == 1 && q->scripts[0].enabled && q->scripts[0].params && strstr(q->scripts[0].params, "idle"));
        char *js2 = project_to_json(q, false);
        CHECK(strcmp(js, js2) == 0);
        free(js2);
        project_free(q);
    }
    CHECK(q == NULL || p->version >= 3 || UW_PROJECT_VERSION >= 3);
    free(js);
    project_free(p);
}

static void test_interact_api_doc(void) {
    int n = interact_api_count();
    CHECK(n > 40);
    for (int i = 0; i < n; i++) {
        const IxApiDoc *d = interact_api_get(i);
        CHECK(d && d->topic && d->sig && d->sig[0] && d->desc && d->desc[0]);
    }
    char *md = interact_api_markdown();
    CHECK(md && strstr(md, "uw.video.jump") && strstr(md, "## 绘图 (g)"));
    uw_free(md);
    char *decl = interact_api_luadecl();
    CHECK(decl && strstr(decl, "---@meta") && strstr(decl, "jump"));
    uw_free(decl);
    char *guide = interact_ai_guide();
    CHECK(guide && strstr(guide, "uw.meta") && strstr(guide, "```lua") && strstr(guide, "uw.video.jump"));
    uw_free(guide);
}

/* 0.4.2: scenes, image adjustments, background removal, animation / transition code */
/* complete sources: what get_*_source hands out compiles / runs as it is, and plugins round-trip through JSON */
static void test_utf8_cut(void) {
    char a[8] = "ab\xE4\xB8";          /* half of a CJK character */
    uw_utf8_cut(a); CHECK(!strcmp(a, "ab"));
    char b[8] = "a\xE4\xB8\xAD";      /* complete */
    uw_utf8_cut(b); CHECK(!strcmp(b, "a\xE4\xB8\xAD"));
    char c[4] = "\xF0\x9F"; uw_utf8_cut(c); CHECK(c[0] == 0);
    char d[4] = "abc"; uw_utf8_cut(d); CHECK(!strcmp(d, "abc"));
}

static void test_full_sources_plugins(void) {
    char e[700];
    for (int fx = 0; fx < 4; fx++) {
        char *full = fxcode_full_source_kind(FXK_EFFECT, NULL, fx);
        CHECK(full && strstr(full, "float3 palette(") && strstr(full, "float4 main("));
        CHECK(full && fxcode_check(full, e, sizeof e));
        if (!(full && fxcode_check(full, e, sizeof e))) printf("  effect %d: %s\n", fx, e);
        uw_free(full);
    }
    char *ft = fxcode_full_source_kind(FXK_TRANSITION, NULL, 3);
    CHECK(ft && fxcode_check_kind(FXK_TRANSITION, ft, e, sizeof e));
    uw_free(ft);
    char *fc = fxcode_full_source_kind(FXK_EFFECT, "col = base + palette(q.x + time * 0.1) * inten * 0.3;", 0);
    CHECK(fc && fxcode_check(fc, e, sizeof e));
    uw_free(fc);
    char *fa = animcode_full_source("y = y + sin(ft) * 10");
    CHECK(fa && strstr(fa, "function bounce(") && animcode_is_full(fa));
    CHECK(fa && animcode_check(fa, e, sizeof e));
    uw_free(fa);
    CHECK(!animcode_check("return function(x) return nope.nope end", e, sizeof e));
    for (int i = 0; i < plugins_builtin_count(); i++) {
        UwPlugin pl;
        CHECK(plugins_builtin(i, &pl) && pl.nparams > 0);
        CHECK(plugins_check(&pl, plugins_code(&pl), e, sizeof e));
        if (!plugins_check(&pl, plugins_code(&pl), e, sizeof e)) printf("  plugin %s: %s\n", pl.kind, e);
        char *full = plugins_full_source(&pl, NULL);
        CHECK(full && fxcode_check_full(full, e, sizeof e));
        CHECK(full && plugins_check(&pl, full, e, sizeof e));        /* the complete form is accepted back */
        uw_free(full);
        /* JSON round trip keeps the definition and the values */
        pl.values[0] = pl.params[0].max;
        yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
        yyjson_mut_doc_set_root(d, plugin_to_json(d, &pl, true));
        yyjson_doc *id = yyjson_mut_doc_imut_copy(d, NULL);
        UwPlugin back;
        CHECK(plugin_from_json(&back, yyjson_doc_get_root(id), e, sizeof e));
        CHECK(back.nparams == pl.nparams && fabsf(back.values[0] - pl.params[0].max) < 1e-4f && !strcmp(back.kind, pl.kind));
        yyjson_doc_free(id);
        yyjson_mut_doc_free(d);
    }
    UwPlugin bb;
    CHECK(plugins_builtin_find("border_blend", &bb) && plugins_param_index(&bb, "width") >= 0);
    CHECK(!plugins_check(&bb, "col = nope;", e, sizeof e) && strstr(e, "行 1") != NULL);
    /* a parameter named like the code uses it */
    const char *js = "{\"name\":\"t\",\"params\":[{\"name\":\"amount\",\"label\":\"量\",\"min\":0,\"max\":2,\"default\":1}],\"code\":\"col *= amount;\"}";
    yyjson_doc *jd = yyjson_read(js, strlen(js), 0);
    UwPlugin cu;
    CHECK(plugin_from_json(&cu, yyjson_doc_get_root(jd), e, sizeof e) && cu.values[0] == 1.0f);
    CHECK(plugins_check(&cu, cu.code, e, sizeof e));
    yyjson_doc_free(jd);
    const char *bad = "{\"name\":\"t\",\"params\":[{\"name\":\"9x\"}]}";
    jd = yyjson_read(bad, strlen(bad), 0);
    CHECK(!plugin_from_json(&cu, yyjson_doc_get_root(jd), e, sizeof e));
    yyjson_doc_free(jd);
    /* the project keeps its plugins */
    UwProject *p = project_new();
    uw_vec_push(p->plugins, bb);
    char *pj = project_to_json(p, true);
    UwProject *q = project_from_json(pj, strlen(pj), e, sizeof e);
    CHECK(q && uw_vec_len(q->plugins) == 1 && !strcmp(q->plugins[0].kind, "border_blend"));
    free(pj);
    project_free(p);
    project_free(q);
}

static void test_scenes_images(void) {
    UwProject *p = project_new();
    UwClip c0, c1;
    memset(&c0, 0, sizeof c0);
    memset(&c1, 0, sizeof c1);
    snprintf(c0.id, UW_ID_LEN, "c0");
    snprintf(c1.id, UW_ID_LEN, "c1");
    c0.out = 10;
    c1.out = 5;
    uw_vec_push(p->clips, c0);
    uw_vec_push(p->clips, c1);
    UwLayer l;
    project_defaults_layer(&l, UW_LAYER_TEXT);
    snprintf(l.id, UW_ID_LEN, "T1");
    uw_free(l.text.text);
    l.text.text = uw_strdup("第一套");
    uw_vec_push(p->walls[UW_WALL_LEFT].layers, l);
    /* no scenes: one design, every clip shows it */
    CHECK(project_scene_count(p) == 0 && project_clip_scene(p, &p->clips[1]) == -1);
    CHECK(project_layer_scene(p, "T1") == 0 && project_layer_scene(p, "nope") == -1);
    /* the first new scene turns the existing design into scene 0 and is a deep copy of it */
    int s1 = project_scene_add(p, "第二套", -1);
    CHECK(s1 == 1 && project_scene_count(p) == 2 && p->scene_cur == 0);
    CHECK(!strcmp(p->scenes[0].name, "默认") && !strcmp(p->scenes[1].name, "第二套") && strcmp(p->scenes[0].id, p->scenes[1].id));
    snprintf(p->clips[1].scene, UW_ID_LEN, "%s", p->scenes[1].id);
    CHECK(project_clip_scene(p, &p->clips[0]) == 0 && project_clip_scene(p, &p->clips[1]) == 1);
    project_scene_activate(p, 1);
    CHECK(p->scene_cur == 1 && uw_vec_len(p->walls[UW_WALL_LEFT].layers) == 1);
    UwLayer *e = &p->walls[UW_WALL_LEFT].layers[0];
    uw_free(e->text.text);
    e->text.text = uw_strdup("第二套的字");
    CHECK(!strcmp(project_scene_walls(p, 0)[UW_WALL_LEFT].layers[0].text.text, "第一套"));     /* the other scene is untouched */
    CHECK(project_scene_walls(p, 1) == p->walls);
    /* JSON round trip keeps both designs, who uses which, and which one is being edited */
    char *js = project_to_json(p, true);
    char err[200] = "";
    UwProject *q = project_from_json(js, strlen(js), err, sizeof err);
    CHECK(q != NULL);
    if (q) {
        CHECK(project_scene_count(q) == 2 && q->scene_cur == 1);
        CHECK(!strcmp(q->walls[UW_WALL_LEFT].layers[0].text.text, "第二套的字"));
        CHECK(!strcmp(project_scene_walls(q, 0)[UW_WALL_LEFT].layers[0].text.text, "第一套"));
        CHECK(project_clip_scene(q, &q->clips[1]) == 1 && project_clip_scene(q, &q->clips[0]) == 0);
        project_scene_activate(q, 0);
        CHECK(!strcmp(q->walls[UW_WALL_LEFT].layers[0].text.text, "第一套") && q->scene_cur == 0);
        project_free(q);
    }
    free(js);
    /* an empty scene; removing scenes brings the project back to one design */
    int s2 = project_scene_add(p, "空", -2);
    CHECK(s2 == 2 && uw_vec_len(project_scene_walls(p, 2)[UW_WALL_LEFT].layers) == 0);
    CHECK(!project_scene_remove(p, 0));                                   /* the default scene stays */
    CHECK(project_scene_remove(p, 2) && project_scene_count(p) == 2);
    CHECK(project_scene_remove(p, 1) && project_scene_count(p) == 0);     /* was being edited: scene 0 comes back */
    CHECK(!p->clips[1].scene[0] && !strcmp(p->walls[UW_WALL_LEFT].layers[0].text.text, "第一套"));
    /* which clip plays when */
    CHECK(project_clip_at(p, 0) == 0 && project_clip_at(p, 9.9) == 0 && project_clip_at(p, 10.1) == 1 && project_clip_at(p, 999) == 1);
    project_free(p);

    /* image adjustments on straight-alpha pixels */
    enum { W = 40, H = 20 };
    u8 *px = (u8 *)uw_alloc(W * H * 4);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) { u8 *d = px + (y * W + x) * 4; d[0] = (u8)(x * 6); d[1] = 40; d[2] = 200; d[3] = (u8)(x < 20 ? 255 : 128); }
    UwImgAdj a;
    memset(&a, 0, sizeof a);
    int ow, oh;
    u8 *o = layers_adjust_pixels(px, W, H, &a, &ow, &oh);
    CHECK(ow == W && oh == H && !memcmp(o, px, W * H * 4));               /* nothing set: the picture as it is */
    uw_free(o);
    a.crop_l = 0.25f; a.crop_r = 0.25f; a.crop_t = 0.5f;
    o = layers_adjust_pixels(px, W, H, &a, &ow, &oh);
    CHECK(ow == 20 && oh == 10 && o[0] == px[(10 * W + 10) * 4]);          /* the middle half, the lower half */
    uw_free(o);
    memset(&a, 0, sizeof a);
    a.flip_h = true;
    o = layers_adjust_pixels(px, W, H, &a, &ow, &oh);
    CHECK(o[0] == px[(W - 1) * 4] && o[3] == 128);
    uw_free(o);
    memset(&a, 0, sizeof a);
    a.saturation = -1;
    o = layers_adjust_pixels(px, W, H, &a, &ow, &oh);
    CHECK(abs(o[0] - o[1]) <= 1 && abs(o[1] - o[2]) <= 1);                 /* grey */
    uw_free(o);
    memset(&a, 0, sizeof a);
    a.tint_amount = 1;
    a.tint = uw_rgba(1, 0.5f, 0, 1);
    o = layers_adjust_pixels(px, W, H, &a, &ow, &oh);
    CHECK(o[0] == 255 && abs(o[1] - 128) <= 1 && o[2] == 0 && o[3] == 255 && o[(W - 1) * 4 + 3] == 128);   /* one colour, alpha kept */
    uw_free(o);
    a.tint_mode = 1;
    o = layers_adjust_pixels(px, W, H, &a, &ow, &oh);
    CHECK(o[0] != 255 || o[2] != 0);                                       /* colourise keeps the shading */
    uw_free(o);
    memset(&a, 0, sizeof a);
    a.invert = true;
    o = layers_adjust_pixels(px, W, H, &a, &ow, &oh);
    CHECK(o[1] == 215 && o[2] == 55);
    uw_free(o);
    uw_free(px);

    /* background removal by colour: a red ring on white, the inside of the ring is background too */
    enum { N = 80 };
    u8 *im = (u8 *)uw_alloc(N * N * 4);
    for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++) {
            f32 d = sqrtf((f32)((x - 40) * (x - 40) + (y - 40) * (y - 40)));
            bool ring = d > 14 && d < 28;
            u8 *t = im + (y * N + x) * 4;
            t[0] = 255; t[1] = (u8)(ring ? 20 : 255); t[2] = (u8)(ring ? 20 : 255); t[3] = 255;
        }
    CutoutInfo ci;
    char cerr[200] = "";
    CHECK(cutout_run(im, N, N, CUTOUT_COLOR, 0, &ci, cerr, sizeof cerr));
    CHECK(ci.used == CUTOUT_COLOR && ci.border_uniform > 0.99f && ci.removed > 0.6f && ci.removed < 0.8f);
    CHECK(im[3] == 0 && im[(40 * N + 40) * 4 + 3] == 0);                   /* corner and the hole are transparent */
    CHECK(im[(40 * N + 61) * 4 + 3] == 255 && im[(40 * N + 61) * 4] == 255 && im[(40 * N + 61) * 4 + 1] == 20);   /* the ring is untouched */
    CHECK(!cutout_run(im, N, N, CUTOUT_COLOR, 0, &ci, cerr, sizeof cerr));  /* already transparent */
    uw_free(im);

    /* animation code: checked before it is used */
    char e2[300];
    CHECK(animcode_check("x = x + cos(ft) * 30\ny = y + sin(ft) * 30", e2, sizeof e2));
    CHECK(animcode_check("y = y - (1 - bounce(t / 1.2)) * 300\nopacity = opacity * ease(t / 0.3)", e2, sizeof e2));
    CHECK(!animcode_check("y = y +", e2, sizeof e2) && strstr(e2, "行 1") != NULL);
    CHECK(!animcode_check("x = 1\ny = nothing.field", e2, sizeof e2) && strstr(e2, "行 2") != NULL);
    CHECK(!animcode_check("while true do end", e2, sizeof e2));            /* stopped by the instruction limit */
    CHECK(!animcode_check("opacity = 'half'", e2, sizeof e2));
    CHECK(!animcode_check("x = 0 / 0", e2, sizeof e2));                    /* not a number */
    CHECK(!animcode_check("io.open('x')", e2, sizeof e2) && !animcode_check("require('os')", e2, sizeof e2));   /* no files, no modules */
    LayerEval ev;
    memset(&ev, 0, sizeof ev);
    ev.x = 100; ev.y = 200; ev.scale = 1; ev.opacity = 1; ev.local_t = 2;
    animcode_apply(refl_intern("x = x + t * 10\nscale = scale * 2"), NULL, 2, 2, 0, &ev);
    CHECK(fabsf(ev.x - 120) < 1e-3f && fabsf(ev.scale - 2) < 1e-4f && ev.y == 200);
    /* transition code compiles against the transition template (no GPU needed) */
    CHECK(fxcode_check_kind(FXK_TRANSITION, "float half = abs(uv.x - 0.5) * 2.0;\ncol = lerp(A(uv), B(uv), smoothstep(0.03, -0.03, half - e * 1.05));", e2, sizeof e2));
    CHECK(!fxcode_check_kind(FXK_TRANSITION, "col = lerp(A(uv), B(uv), nope);", e2, sizeof e2) && strstr(e2, "行 1") != NULL);
    CHECK(!fxcode_check_kind(FXK_EFFECT, "col = A(uv);", e2, sizeof e2));   /* A / B exist only in transitions */
    CHECK(fxcode_transition_count() >= 12 && fxcode_transition_find("dissolve") == 0 && fxcode_transition_find("zzz") == -1);
    for (int i = 0; i < fxcode_transition_count(); i++) {
        char *srcs = fxcode_builtin_source_kind(FXK_TRANSITION, i);
        CHECK(srcs != NULL && fxcode_check_kind(FXK_TRANSITION, srcs, e2, sizeof e2));       /* every built-in one round-trips as custom code */
        uw_free(srcs);
    }
}

/* 0.4.1: joined regions, true corners and the corner correction */
static void test_corners_join(void) {
    UwProject *p = project_new();
    /* corners follow the splits until they are set */
    CHECK(project_corner_x(p, 0) == 1920 && project_corner_x(p, 1) == 5760);
    p->corner[0] = 2200;
    p->corner[1] = 5480;
    CHECK(project_corner_x(p, 0) == 2200 && project_corner_x(p, 1) == 5480);
    /* correction off: identity */
    UwWarpParams wp;
    project_warp_params(p, &wp);
    CHECK(!wp.on);
    CHECK(project_warp_scale(&wp, 2200) == 1.0f);
    p->warp.on = true;
    project_warp_params(p, &wp);
    CHECK(wp.on);
    CHECK(fabsf(wp.eye_y - 540) < 0.01f);
    CHECK(wp.amp[0] > 0.02f && wp.amp[0] < 0.12f);                 /* a few per cent with the default settings */
    CHECK(fabsf(wp.amp[0] - wp.amp[1]) < 1e-5f);                   /* symmetric room */
    CHECK(fabsf(project_warp_scale(&wp, 2200) - (1 + wp.amp[0])) < 1e-5f);      /* most at the corner */
    CHECK(project_warp_scale(&wp, 2200 - 400) == 1.0f);            /* nothing at the end of the range ... */
    CHECK(project_warp_scale(&wp, 2200 + 400) == 1.0f);
    CHECK(project_warp_scale(&wp, 1000) == 1.0f && project_warp_scale(&wp, 3840) == 1.0f);   /* ... and outside */
    CHECK(fabsf(project_warp_scale(&wp, 2200 - 399.5f) - 1.0f) < 1e-4f);         /* no step where it starts */
    CHECK(project_warp_scale(&wp, 2300) > project_warp_scale(&wp, 2400));        /* falls off monotonically */
    /* the eye level stays where it is; other lines move away from it; there and back again */
    CHECK(fabsf(project_warp_y(&wp, 2200, 540) - 540) < 1e-3f);
    CHECK(project_warp_y(&wp, 2200, 100) < 100 && project_warp_y(&wp, 2200, 1000) > 1000);
    for (int x = 1700; x <= 2700; x += 50)
        for (int y = 0; y <= 1080; y += 90) CHECK(fabsf(project_unwarp_y(&wp, (f32)x, project_warp_y(&wp, (f32)x, (f32)y)) - (f32)y) < 0.01f);
    /* separate ranges on the two sides of a corner; a negative strength reverses it */
    p->warp.range_in[0] = 800;
    p->warp.range_out[0] = 200;
    p->warp.strength[1] = -1;
    project_warp_params(p, &wp);
    CHECK(project_warp_scale(&wp, 2200 + 600) > 1.0f && project_warp_scale(&wp, 2200 - 600) == 1.0f);
    CHECK(wp.amp[1] < 0 && project_warp_scale(&wp, 5480) < 1.0f);
    /* joined regions */
    p->walls[UW_ZONE_BAR_LEFT].bg.type = UW_BG_GRADIENT;
    p->walls[UW_WALL_LEFT].bg.type = UW_BG_EFFECT;
    CHECK(!project_region_joined(p, UW_ZONE_BAR_LEFT) && !project_region_joined(p, UW_WALL_LEFT));
    p->walls[UW_ZONE_BAR_LEFT].join = true;
    CHECK(project_region_joined(p, UW_ZONE_BAR_LEFT) && project_region_joined(p, UW_WALL_LEFT));
    CHECK(!project_region_joined(p, UW_ZONE_BAR_RIGHT) && !project_region_joined(p, UW_WALL_RIGHT) && !project_region_joined(p, UW_WALL_CENTER));
    CHECK(project_region_custom(p, UW_ZONE_BAR_LEFT));
    UwRect g = project_join_rect(p, UW_ZONE_BAR_LEFT), wl = project_wall_rect(p, UW_WALL_LEFT), bl = project_wall_rect(p, UW_ZONE_BAR_LEFT);
    CHECK(g.x == 0 && fabsf(g.w - (wl.w + bl.w)) < 0.5f);
    UwRect g2 = project_join_rect(p, UW_WALL_LEFT);
    CHECK(g2.x == g.x && g2.w == g.w);                             /* the wall and its side area share one rectangle */
    p->walls[UW_WALL_LEFT].bg.type = UW_BG_VIDEO_BLUR;             /* video blur cannot run across */
    CHECK(!project_region_joined(p, UW_ZONE_BAR_LEFT));
    p->walls[UW_WALL_LEFT].bg.type = UW_BG_EFFECT;
    p->wall_link = UW_LINK_MIRROR;                                 /* the right side follows the left */
    CHECK(project_region_joined(p, UW_ZONE_BAR_RIGHT) && project_region_joined(p, UW_WALL_RIGHT));
    p->wall_link = UW_LINK_NONE;
    /* JSON round trip */
    p->corner_lock = true;
    char *js = project_to_json(p, true);
    char err[200] = "";
    UwProject *q = project_from_json(js, strlen(js), err, sizeof err);
    CHECK(q != NULL);
    if (q) {
        CHECK(q->corner[0] == 2200 && q->corner[1] == 5480 && q->corner_lock && !q->corner_hide);
        CHECK(q->warp.on && fabsf(q->warp.range_in[0] - 800) < 0.5f && fabsf(q->warp.strength[1] + 1) < 1e-3f && fabsf(q->warp.eye_dist - 0.5f) < 1e-3f);
        CHECK(q->walls[UW_ZONE_BAR_LEFT].join && !q->walls[UW_ZONE_BAR_RIGHT].join);
        project_free(q);
    }
    free(js);
    /* a venue carries the corners and the correction */
    UwVenue v;
    venue_from_project(p, &v);
    CHECK(venue_matches(p, &v));
    UwProject *n = project_new();
    CHECK(!venue_matches(n, &v));
    venue_apply(n, &v);
    CHECK(n->corner[0] == 2200 && n->warp.on && venue_matches(n, &v));
    UwVenue old;                                                   /* a venue from before 0.4.1 keeps the project's correction */
    memset(&old, 0, sizeof old);
    old.canvas_w = 7680; old.canvas_h = 1080; old.split[0] = 1920; old.split[1] = 5760; old.safe_margin = 60;
    venue_apply(n, &old);
    CHECK(n->warp.on && n->warp.eye_dist > 0.4f && n->corner[0] == 0);
    project_free(n);
    project_free(p);
}

/* speech transcripts: JSON round trip, statistics, and the prompt text that is thinned when a talk is long
   (the recognition itself needs the downloaded model, so it is covered by --asr-test, not here) */
static void test_speech_text(void) {
    UwStr js = { 0 };
    uw_str_append(&js, "{\"version\":1,\"audio_seconds\":600,\"seconds\":20,\"segments\":[");
    for (int i = 0; i < 60; i++)
        uw_str_appendf(&js, "%s{\"t0\":%d,\"t1\":%d,\"text\":\"第%02d句：这是一段用来测试讲稿长度的句子，内容并不重要。\",\"lang\":\"%s\",\"emotion\":\"neutral\",\"event\":\"%s\"}",
                       i ? "," : "", i * 10, i * 10 + 8, i, i == 30 ? "en" : "zh", i == 5 ? "applause" : i == 6 ? "bgm" : "speech");
    uw_str_append(&js, ",{\"t0\":700,\"t1\":701,\"text\":\"\"}]}");
    AsrResult *r = asr_from_json(js.ptr, js.len);
    CHECK(r != NULL);
    if (r) {
        CHECK(uw_vec_len(r->segs) == 60);                     /* the empty line is dropped */
        CHECK(!strcmp(r->language, "zh"));
        CHECK(fabs(r->speech_seconds - 480) < 0.01);
        CHECK(r->n_applause == 1 && r->n_bgm == 1 && r->n_laughter == 0);
        CHECK(r->nchars > 60 * 20);
        char *full = asr_prompt_text(r, 100000);
        CHECK(strstr(full, "[0:00] 第00句") && strstr(full, "[9:50] 第59句") && strstr(full, "[5:00] 第30句") && !strstr(full, "略去"));
        char *thin = asr_prompt_text(r, 600);
        int lines = 0;
        for (const char *p = thin; *p; p++) lines += *p == '\n';
        CHECK(strstr(thin, "第00句") && strstr(thin, "第03句") && strstr(thin, "第56句") && strstr(thin, "第59句"));    /* both ends whole */
        CHECK(strstr(thin, "略去") && lines >= 9 && lines < 40);
        CHECK(strlen(thin) < strlen(full) / 2);
        uw_free(full);
        uw_free(thin);
        char *back = asr_to_json(r);
        AsrResult *r2 = asr_from_json(back, strlen(back));
        CHECK(r2 && uw_vec_len(r2->segs) == 60 && !strcmp(r2->segs[59].text, r->segs[59].text) && !strcmp(r2->segs[5].event, "applause"));
        asr_free(r2);
        uw_free(back);
        asr_free(r);
    }
    CHECK(asr_from_json("{\"segments\":[]}", 15) == NULL);     /* no version: not ours */
    AsrResult empty;
    memset(&empty, 0, sizeof empty);
    char *none = asr_prompt_text(&empty, 1000);
    CHECK(none && !none[0]);
    uw_free(none);
    uw_free(js.ptr);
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
    test_interact_sandbox();
    test_interact_probe();
    test_interact_events();
    test_interact_json();
    test_interact_api_doc();
    test_speech_text();
    test_corners_join();
    test_scenes_images();
    test_full_sources_plugins();
    test_utf8_cut();
    test_package_robust();
    printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
