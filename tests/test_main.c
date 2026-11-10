/* UltraWall unit tests (run from the build output directory: ctest or uwtests.exe <repo_root>). */
#include "base/base.h"
#include "project/project.h"
#include "project/project_json.h"
#include "project/package.h"
#include "compose/anim.h"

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
    test_package();
    printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
