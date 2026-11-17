/*
 * UltraWall Studio entry point.
 *
 *   UltraWall.exe                         start page: play mode / edit mode
 *   UltraWall.exe show.uwv                play mode, playing that file (fullscreen on the exhibition display)
 *   UltraWall.exe --player [file...]      play mode
 *   UltraWall.exe --edit [file]           editor
 *   UltraWall.exe --play <file...>        bare output window: play project or media files (exhibition / scripts)
 *   UltraWall.exe --render-frame <file> --time 12.5 --out f.png
 *   UltraWall.exe --probe <file>
 *
 * Common options: --window  --monitor N  --rect x,y,w,h  --split a,b  --fill blur|mirror|edge|color|gradient|none
 *                 --no-audio  --no-loop  --stats  --exit-after S  --gfx-debug  --div N
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include "app/live_link.h"
#include "base/base.h"
#include "platform/window.h"
#include "gfx/gfx.h"
#include "media/media.h"
#include "project/project.h"
#include "app/player_app.h"
#include "app/diag.h"
#include "app/gallery.h"
#include "app/ui_host.h"
#include "app/editor.h"
#include "app/app_mode.h"
#include "interact/interact.h"
#include "api/api.h"
#include "app/settings.h"
#include "kiosk/kiosk.h"
#include "export/export.h"
#include "ai/agent.h"
#include "ai/ai_sessions.h"
#include "project/project_json.h"
#include "project/package.h"
#include "font/font.h"
#include "ui/ui_draw.h"
#include "vision/video_scan.h"
#include "vision/storyboard.h"
#include "vision/vs_project.h"
#include "vision/components.h"
#include "vision/ocr.h"
#include "vision/asr.h"
#include "gfx/image.h"
#include "platform/dialogs.h"

typedef struct Args {
    const char *mode;          /* "play", "render-frame", "probe", "edit" */
    char *files[64];
    int  nfiles;
    PlayerOptions player;
    f64  time;
    const char *out;
    int  split[2];
    bool has_split;
    int  fill_mode;
    bool no_loop;
    bool gfx_debug;
    int  div;
    int  size[2];
    f32  scale;
    bool light;
    int  sel;
    const char *script;
    const char *remote_pin;
    int  remote_port;
    int  fps, codec;
    f64  end;
    const char *prompt;
    bool yes;
    bool opened_file;          /* no mode given, just a file (double click on a .uwv) */
    int  frames;               /* --script-run */
    const char *events, *report;
    bool decl, json, guide;
    const char *depth;         /* --analyze-video */
} Args;

static int parse_fill(const char *s) {
    static const char *names[] = { "blur", "mirror", "edge", "color", "gradient", "none" };
    for (int i = 0; i < (int)UW_ARRAY_COUNT(names); i++) if (uw_stricmp(s, names[i]) == 0) return i;
    return -1;
}

static void parse_args(int argc, char **argv, Args *a) {
    memset(a, 0, sizeof *a);
    a->player.monitor = -1;
    a->player.audio = true;
    a->fill_mode = -1;
    a->div = 1;
    for (int i = 1; i < argc; i++) {
        const char *s = argv[i];
        bool more = i + 1 < argc;
        if (!strcmp(s, "--play")) a->mode = "play";
        else if (!strcmp(s, "--edit")) a->mode = "edit";
        else if (!strcmp(s, "--live-preview")) { a->mode = "edit"; live_link_request_host(); }   /* the preview end of a live link */
        else if (!strcmp(s, "--player")) a->mode = "player";
        else if (!strcmp(s, "--autoplay")) a->mode = "autoplay";
        else if (!strcmp(s, "--home")) a->mode = "home";
        else if (!strcmp(s, "--home-shot")) a->mode = "home-shot";
        else if (!strcmp(s, "--player-shot")) a->mode = "player-shot";
        else if (!strcmp(s, "--render-frame")) a->mode = "render-frame";
        else if (!strcmp(s, "--probe")) a->mode = "probe";
        else if (!strcmp(s, "--sysinfo")) a->mode = "sysinfo";
        else if (!strcmp(s, "--bench")) a->mode = "bench";
        else if (!strcmp(s, "--play-test")) a->mode = "play-test";
        else if (!strcmp(s, "--script-check")) a->mode = "script-check";
        else if (!strcmp(s, "--script-run")) a->mode = "script-run";
        else if (!strcmp(s, "--script-api-doc")) a->mode = "script-api-doc";
        else if (!strcmp(s, "--analyze-video")) a->mode = "analyze-video";
        else if (!strcmp(s, "--components")) a->mode = "components";
        else if (!strcmp(s, "--ocr-test")) a->mode = "ocr-test";
        else if (!strcmp(s, "--asr-test")) a->mode = "asr-test";
        else if (!strcmp(s, "--depth") && more) a->depth = argv[++i];
        else if (!strcmp(s, "--frames") && more) a->frames = atoi(argv[++i]);
        else if (!strcmp(s, "--events") && more) a->events = argv[++i];
        else if (!strcmp(s, "--report") && more) a->report = argv[++i];
        else if (!strcmp(s, "--decl")) a->decl = true;
        else if (!strcmp(s, "--guide")) a->guide = true;
        else if (!strcmp(s, "--json")) a->json = true;
        else if (!strcmp(s, "--ui-gallery")) a->mode = "ui-gallery";
        else if (!strcmp(s, "--ui-shot")) a->mode = "ui-shot";
        else if (!strcmp(s, "--editor-shot")) a->mode = "editor-shot";
        else if (!strcmp(s, "--pack")) a->mode = "pack";
        else if (!strcmp(s, "--exec") && more) { a->mode = "exec"; a->script = argv[++i]; }
        else if (!strcmp(s, "--api-tools")) a->mode = "api-tools";
        else if (!strcmp(s, "--api-doc")) a->mode = "api-doc";
        else if (!strcmp(s, "--kiosk")) a->mode = "kiosk";
        else if (!strcmp(s, "--export")) a->mode = "export";
        else if (!strcmp(s, "--ai") && more) { a->mode = "ai"; a->prompt = argv[++i]; }
        else if (!strcmp(s, "--yes")) a->yes = true;
        else if (!strcmp(s, "--fps") && more) a->fps = atoi(argv[++i]);
        else if (!strcmp(s, "--codec") && more) a->codec = atoi(argv[++i]);
        else if (!strcmp(s, "--end") && more) a->end = atof(argv[++i]);
        else if (!strcmp(s, "--kiosk-child")) a->mode = "kiosk-child";
        else if (!strcmp(s, "--remote-pin") && more) a->remote_pin = argv[++i];
        else if (!strcmp(s, "--remote-port") && more) a->remote_port = atoi(argv[++i]);
        else if (!strcmp(s, "--sel") && more) a->sel = atoi(argv[++i]);
        else if (!strcmp(s, "--light")) a->light = true;
        else if (!strcmp(s, "--scale") && more) a->scale = (f32)atof(argv[++i]);
        else if (!strcmp(s, "--size") && more) sscanf(argv[++i], "%dx%d", &a->size[0], &a->size[1]);
        else if (!strcmp(s, "--window")) a->player.windowed = true;
        else if (!strcmp(s, "--no-audio")) a->player.audio = false;
        else if (!strcmp(s, "--no-loop")) a->no_loop = true;
        else if (!strcmp(s, "--stats")) a->player.show_stats = true;
        else if (!strcmp(s, "--gfx-debug")) a->gfx_debug = true;
        else if (!strcmp(s, "--sw-decode")) media_set_hw_allowed(false);
        else if (!strcmp(s, "--monitor") && more) a->player.monitor = atoi(argv[++i]);
        else if (!strcmp(s, "--audio-device") && more) a->player.audio_device = argv[++i];
        else if (!strcmp(s, "--exit-after") && more) a->player.exit_after = atof(argv[++i]);
        else if (!strcmp(s, "--time") && more) a->time = atof(argv[++i]);
        else if (!strcmp(s, "--out") && more) a->out = argv[++i];
        else if (!strcmp(s, "--warp")) render_frame_set_warp(true);    /* --render-frame with the corner correction applied */
        else if (!strcmp(s, "--div") && more) { int d = atoi(argv[++i]); a->div = d > 1 ? d : 1; }
        else if (!strcmp(s, "--fill") && more) a->fill_mode = parse_fill(argv[++i]);
        else if (!strcmp(s, "--split") && more) {
            if (sscanf(argv[++i], "%d,%d", &a->split[0], &a->split[1]) == 2) a->has_split = true;
        } else if (!strcmp(s, "--rect") && more) {
            int *r = a->player.rect;
            if (sscanf(argv[++i], "%d,%d,%d,%d", &r[0], &r[1], &r[2], &r[3]) == 4) a->player.use_custom_rect = true;
        } else if (s[0] != '-' && a->nfiles < (int)UW_ARRAY_COUNT(a->files)) {
            a->files[a->nfiles++] = argv[i];
        }
    }
    /* nothing asked for: a project file asks 编辑 / 播放 (or the remembered choice), a plain video plays,
       no file shows the start page */
    if (!a->mode) {
        a->opened_file = a->nfiles > 0;
        if (a->nfiles == 1 && uw_str_ends_with_ci(a->files[0], ".uwv")) a->mode = "open";
        else a->mode = a->nfiles ? "player" : "home";
    }
    if (!strcmp(a->mode, "player") && a->nfiles) a->opened_file = true;    /* --player <file> (right-click 全屏播放) */
}

static void *g_loaded_pkg;
static const char *g_loaded_path;

static UwProject *load_inputs(Args *a) {
    UwProject *p = NULL;
    if (a->nfiles == 1 && uw_str_ends_with_ci(a->files[0], ".json")) {
        void *data;
        size_t size;
        char err[256];
        if (uw_read_file(a->files[0], &data, &size)) {
            p = project_from_json((const char *)data, size, err, sizeof err);
            if (!p) UW_LOGE("%s", err);
            uw_free(data);
        }
    }
    if (!p && a->nfiles == 1 && uw_str_ends_with_ci(a->files[0], ".uwv")) {
        char err[256];
        p = player_load_project(a->files[0], &g_loaded_pkg, err, sizeof err);
        if (p) {
            package_set_asset_source((UwPackage *)g_loaded_pkg);
            g_loaded_path = a->files[0];
        } else {
            UW_LOGE("cannot open %s: %s", a->files[0], err);
            wchar_t *w = uw_utf8_to_wide(err);
            MessageBoxW(NULL, w, L"UltraWall Studio - 无法打开项目", MB_ICONERROR);
            uw_free(w);
        }
    }
    if (!p) p = project_from_files(a->files, a->nfiles);
    if (a->has_split) {
        p->split[0] = UW_CLAMP(a->split[0], 0, p->canvas_w);
        p->split[1] = UW_CLAMP(a->split[1], p->split[0], p->canvas_w);
    }
    if (a->fill_mode >= 0) {
        p->fill.mode = (UwFillMode)a->fill_mode;
        for (size_t i = 0; i < uw_vec_len(p->clips); i++) p->clips[i].fill.mode = (UwFillMode)a->fill_mode;
    }
    if (a->no_loop) p->loop = false;
    return p;
}

static void cli_progress(void *user, f32 frac, const char *what) {
    UW_UNUSED(user);
    static int last = -1;
    int pct = (int)(frac * 100);
    if (pct / 10 != last / 10) { printf("  %s %d%%\n", what, pct); fflush(stdout); last = pct; }
}

static int analyze_video_cli(Args *a) {
    VsClip *clips = NULL;
    char err[256] = { 0 };
    if (a->nfiles == 1 && (uw_str_ends_with_ci(a->files[0], ".uwv") || uw_str_ends_with_ci(a->files[0], ".json"))) {
        UwProject *p = NULL;
        void *pk = NULL;
        bool is_pkg = uw_str_ends_with_ci(a->files[0], ".uwv");
        if (is_pkg) p = player_load_project(a->files[0], &pk, err, sizeof err);
        else {
            void *data;
            size_t size;
            if (uw_read_file(a->files[0], &data, &size)) { p = project_from_json((const char *)data, size, err, sizeof err); uw_free(data); }
        }
        if (!p) { printf("cannot open %s: %s\n", a->files[0], err); return 1; }
        vs_clips_from_project(p, is_pkg ? a->files[0] : NULL, &clips);
        project_free(p);
        if (pk) package_close((UwPackage *)pk);
    } else {
        f64 t = 0;
        for (int i = 0; i < a->nfiles; i++) {
            VsClip c;
            if (!vs_clip_from_file(a->files[i], &c)) { printf("cannot read %s\n", a->files[i]); continue; }
            c.start = t;
            t += c.out - c.in;
            uw_vec_push(clips, c);
        }
    }
    int n = (int)uw_vec_len(clips);
    if (!n) { printf("no video to analyse\n"); return 1; }
    VsDepth depth = VS_STANDARD;
    if (a->depth && !strcmp(a->depth, "quick")) depth = VS_QUICK;
    if (a->depth && !strcmp(a->depth, "detailed")) depth = VS_DETAILED;
    VsResult *r = vs_analyze(clips, n, depth, false, cli_progress, NULL, NULL, err, sizeof err);
    if (!r) { printf("analysis failed: %s\n", err); uw_vec_free(clips); return 1; }
    const char *dir = a->out ? a->out : "analysis";
    uw_mkdirs(dir);
    char *js = vs_to_json(r);
    char *p1 = uw_path_join(dir, "dossier.json");
    uw_write_file(p1, js, strlen(js));
    char *sum = vs_summary_text(r);
    char *tab = sb_frame_table(r);
    char *txt = uw_fmt("%s- 画面编号与时间：%s\n", sum, tab);
    char *p2 = uw_path_join(dir, "summary.txt");
    uw_write_file(p2, txt, strlen(txt));
    VsReader *rd = vs_reader_new(clips, n);
    SbImage *imgs = NULL;
    f64 t0 = uw_time_now();
    int ni = sb_build(rd, r, dir, &imgs, cli_progress, NULL, NULL);
    f64 sb_s = uw_time_now() - t0;
    printf("%s", txt);
    printf("scan %.1f s (%d samples, %.1f fps), storyboards %.1f s: %d images", r->scan_seconds, r->nsamples, r->scan_fps, sb_s, ni);
    for (int i = 0; i < ni; i++) printf("%s %s %dx%d %zu KB", i ? "," : ":", imgs[i].name, imgs[i].w, imgs[i].h, imgs[i].len / 1024);
    printf("\n");
    sb_free(imgs);
    vs_reader_free(rd);
    uw_free(js); uw_free(p1); uw_free(p2); uw_free(sum); uw_free(tab); uw_free(txt);
    vs_free(r);
    uw_vec_free(clips);
    return 0;
}

static int components_cli(Args *a) {
    const char *verb = a->nfiles > 0 ? a->files[0] : "list";
    int target = -1;
    if (a->nfiles > 1)
        for (int c = 0; c < COMP_COUNT; c++) { CompView v; comp_view((CompId)c, &v); if (!strcmp(v.id, a->files[1])) target = c; }
    if (!strcmp(verb, "list")) {
        for (int c = 0; c < COMP_COUNT; c++) {
            CompView v;
            comp_view((CompId)c, &v);
            printf("%-8s %-8s %7.1f / %7.1f MB%s  %s\n", v.id, v.status == COMP_READY ? "ready" : v.status == COMP_PARTIAL ? "partial" : "missing",
                   v.installed_bytes / 1048576.0, v.total_bytes / 1048576.0, v.bundled ? " (bundled)" : "", v.title);
        }
        return 0;
    }
    if (target < 0) { printf("usage: --components list | install|verify|delete|import <runtime|asr|ocr> [path]\n"); return 1; }
    char err[256] = "";
    bool ok;
    f64 t0 = uw_time_now();
    if (!strcmp(verb, "install")) ok = comp_install_blocking((CompId)target, true, err, sizeof err);
    else if (!strcmp(verb, "verify")) ok = comp_verify_blocking((CompId)target, err, sizeof err);
    else if (!strcmp(verb, "delete")) ok = comp_delete((CompId)target, err, sizeof err);
    else if (!strcmp(verb, "import") && a->nfiles > 2) {
        ok = comp_import_start((CompId)target, a->files[2]);
        CompView v;
        do { uw_sleep_ms(100); comp_view((CompId)target, &v); } while (v.busy);
        ok = ok && v.last_ok;
        snprintf(err, sizeof err, "%s", v.message);
    } else { printf("unknown: %s\n", verb); return 1; }
    printf("%s %s: %s %s (%.1f s)\n", verb, a->files[1], ok ? "OK" : "FAILED", err, uw_time_now() - t0);
    return ok ? 0 : 1;
}

static int run(int argc, char **argv) {
    Args a;
    parse_args(argc, argv, &a);
    char *logdir_base = uw_localappdata_dir();
    char *logdir = uw_path_join(logdir_base, "logs");
    uw_log_init(logdir);
    uw_free(logdir);
    uw_free(logdir_base);
    UW_LOGI("%s %s starting (mode=%s)", UW_APP_NAME, UW_APP_VERSION, a.mode);

    uw_platform_init();
    diag_install_crash_handler();
    settings_load();
    int rc = 0;
    if (!strcmp(a.mode, "kiosk")) {
        rc = kiosk_guardian();
        uw_platform_shutdown();
        uw_log_shutdown();
        return rc;
    }
    if (!strcmp(a.mode, "probe")) {
        media_global_init();
        for (int i = 0; i < a.nfiles; i++) {
            MediaInfo mi;
            if (media_probe(a.files[i], NULL, &mi))
                printf("%s: %dx%d %.3ffps %s %s %dbit dur=%.3f audio=%s %dHz %dch rot=%d hdr=%d image=%d\n", a.files[i], mi.width,
                       mi.height, mi.fps, mi.vcodec, mi.pix_fmt, mi.bit_depth, mi.duration, mi.acodec, mi.audio_rate,
                       mi.audio_channels, mi.rotation, (int)mi.hdr, (int)mi.is_image);
            else { printf("%s: cannot open\n", a.files[i]); rc = 1; }
        }
        media_global_shutdown();
        uw_platform_shutdown();
        return rc;
    }
    if (!strcmp(a.mode, "ocr-test")) {
        /* --ocr-test <image | video> [--time t]: the local text recognition on one picture */
        media_global_init();
        u8 *px = NULL;
        int w = 0, h = 0;
        if (a.nfiles && uw_is_media_ext(a.files[0], UW_FILES_IMAGE)) image_load_rgba(a.files[0], &w, &h, &px);
        else if (a.nfiles) {
            VsClip c;
            if (vs_clip_from_file(a.files[0], &c)) { VsReader *rd = vs_reader_new(&c, 1); vs_reader_grab(rd, a.time, 1920, 1920, &px, &w, &h); vs_reader_free(rd); }
        }
        if (!px) { printf("cannot read picture\n"); rc = 1; }
        else {
            OcrLine *lines = NULL;
            char err[256];
            f64 t0 = uw_time_now();
            if (!ocr_run(px, w, h, &lines, err, sizeof err)) { printf("OCR failed: %s\n", err); rc = 1; }
            else {
                printf("%dx%d, %d lines in %.0f ms\n", w, h, (int)uw_vec_len(lines), (uw_time_now() - t0) * 1000);
                for (size_t i = 0; i < uw_vec_len(lines); i++)
                    printf("  [%.2f h=%3.0f %4.0f,%4.0f] %s\n", lines[i].conf, lines[i].h, lines[i].x, lines[i].y, lines[i].text);
            }
            uw_vec_free(lines);
            uw_free(px);
        }
        ocr_shutdown();
        media_global_shutdown();
        uw_platform_shutdown();
        uw_log_shutdown();
        return rc;
    }
    if (!strcmp(a.mode, "asr-test")) {
        /* --asr-test <video> [--out transcript.json]: the local speech recognition on one video's sound track */
        media_global_init();
        VsClip c;
        char err[256] = "";
        if (!a.nfiles || !vs_clip_from_file(a.files[0], &c)) { printf("cannot open the video\n"); rc = 1; }
        else if (!asr_available(err, sizeof err)) { printf("speech recognition unavailable: %s\n", err); rc = 1; }
        else {
            f64 t0 = uw_time_now();
            VsResult *r = vs_analyze(&c, 1, VS_QUICK, true, NULL, NULL, NULL, err, sizeof err);
            if (!r) { printf("scan failed: %s\n", err); rc = 1; }
            else {
                printf("scan %.1fs, audio %.1fs (%s)\n", uw_time_now() - t0, (f64)uw_vec_len(r->audio) / ASR_RATE, r->has_audio ? "has audio" : "no audio");
                AsrResult *ar = asr_run(r->audio, uw_vec_len(r->audio), NULL, NULL, NULL, err, sizeof err);
                if (!ar) { printf("ASR failed: %s\n", err); rc = 1; }
                else {
                    printf("%d lines, %.1fs of speech in %.1fs of audio, %d chars, language %s, took %.1fs (RTF %.3f); bgm %d applause %d laughter %d\n",
                           (int)uw_vec_len(ar->segs), ar->speech_seconds, ar->audio_seconds, ar->nchars, ar->language, ar->seconds,
                           ar->seconds / UW_MAX(ar->audio_seconds, 0.001), ar->n_bgm, ar->n_applause, ar->n_laughter);
                    for (size_t i = 0; i < uw_vec_len(ar->segs); i++)
                        printf("  [%6.1f-%6.1f %s %s %s] %s\n", ar->segs[i].t0, ar->segs[i].t1, ar->segs[i].lang, ar->segs[i].emotion, ar->segs[i].event, ar->segs[i].text);
                    if (a.out) { char *js = asr_to_json(ar); uw_write_file(a.out, js, strlen(js)); uw_free(js); }
                    char *pt = asr_prompt_text(ar, 6000);
                    printf("prompt text: %d bytes\n", (int)strlen(pt));
                    uw_free(pt);
                    asr_free(ar);
                }
                vs_free(r);
            }
        }
        media_global_shutdown();
        uw_platform_shutdown();
        uw_log_shutdown();
        return rc;
    }
    if (!strcmp(a.mode, "components")) {
        /* --components [list | install <id> | verify <id> | delete <id> | import <id> <folder or .tar.bz2>] */
        rc = components_cli(&a);
        comp_shutdown();
        uw_platform_shutdown();
        uw_log_shutdown();
        return rc;
    }
    if (!strcmp(a.mode, "analyze-video")) {
        /* --analyze-video <video... | project.uwv | project.json> [--out dir] [--depth quick|standard|detailed]:
           the local part of the video understanding (no network): dossier.json, summary.txt, storyboards */
        media_global_init();
        rc = analyze_video_cli(&a);
        media_global_shutdown();
        uw_platform_shutdown();
        uw_log_shutdown();
        return rc;
    }
    if (!gfx_init(a.gfx_debug)) {
        MessageBoxW(NULL, L"无法初始化 Direct3D 11，请更新显卡驱动。", L"UltraWall Studio", MB_ICONERROR);
        return 2;
    }
    media_global_init();

    char *exe_dir = uw_exe_dir();
    char *assets = uw_path_join(exe_dir, "assets");
    bool app_mode = !strcmp(a.mode, "edit") || !strcmp(a.mode, "home") || !strcmp(a.mode, "player") || !strcmp(a.mode, "open") ||
                    !strcmp(a.mode, "autoplay");
    bool ui_mode = !strcmp(a.mode, "ui-gallery") || !strcmp(a.mode, "ui-shot") || app_mode || !strcmp(a.mode, "editor-shot") ||
                   !strcmp(a.mode, "home-shot") || !strcmp(a.mode, "player-shot") ||
                   !strcmp(a.mode, "exec") || !strcmp(a.mode, "api-tools") || !strcmp(a.mode, "api-doc") || !strcmp(a.mode, "ai");
    if (!ui_mode) {
        /* the compositor renders wall text with the same font system / batch renderer as the UI */
        if (!font_init(assets) || !uidraw_init()) UW_LOGE("font / renderer init failed");
    }
    if (!strcmp(a.mode, "ui-gallery") || !strcmp(a.mode, "ui-shot")) {
        if (!ui_host_init(assets)) rc = 3;
        else if (!strcmp(a.mode, "ui-gallery")) rc = gallery_run();
        else rc = gallery_shot(a.size[0] > 0 ? a.size[0] : 1920, a.size[1] > 0 ? a.size[1] : 1080, a.scale > 0 ? a.scale : 1.0f,
                               !a.light, a.out ? a.out : "ui.png");
        ui_host_shutdown();
    } else if (app_mode) {
        if (!ui_host_init(assets)) rc = 3;
        else {
            /* the start page, the play mode and the editor take turns in this process: each runs until its window
               closes, and may have asked for another one (app_switch) */
            bool autoplay = !strcmp(a.mode, "autoplay");
            AppMode m = !strcmp(a.mode, "edit") ? APP_EDITOR : !strcmp(a.mode, "player") || autoplay ? APP_PLAYER : APP_HOME;
            bool open_file = !strcmp(a.mode, "open");     /* a .uwv opened directly */
            if (open_file) m = g_settings.file_open_mode == 1 ? APP_PLAYER : g_settings.file_open_mode == 2 ? APP_EDITOR : APP_HOME;
            else {
                if (m == APP_HOME && g_settings.start_mode == 1) m = APP_PLAYER;
                if (m == APP_HOME && g_settings.start_mode == 2) m = APP_EDITOR;
            }
            char path[260] = "";
            char *one[1] = { path };
            char **files = a.files;
            int nfiles = a.nfiles;
            bool first = true;
            bool opened = a.opened_file;      /* the file was opened directly: the play mode starts it right away */
            while (m != APP_QUIT) {
                UW_LOGI("mode: %s%s%s", m == APP_HOME ? "start page" : m == APP_PLAYER ? "play" : "edit", nfiles ? " " : "", nfiles ? files[0] : "");
                bool chooser = m == APP_HOME && first && open_file && nfiles;
                if (m == APP_HOME) rc = home_run(chooser ? files[0] : NULL);
                else if (m == APP_PLAYER && autoplay && first) rc = player_ui_autoplay();
                else if (m == APP_PLAYER) rc = player_ui_run(files, nfiles, opened);
                else rc = editor_run(nfiles ? files[0] : NULL);
                m = app_take_switch(path, sizeof path);
                files = one;
                nfiles = path[0] ? 1 : 0;
                opened = chooser && nfiles;          /* "全屏播放" chosen for the opened file */
                first = false;
            }
        }
        ui_host_shutdown();
    } else if (!strcmp(a.mode, "editor-shot") || !strcmp(a.mode, "home-shot") || !strcmp(a.mode, "player-shot")) {
        int sw = a.size[0] > 0 ? a.size[0] : 1920, sh = a.size[1] > 0 ? a.size[1] : 1080;
        f32 sc = a.scale > 0 ? a.scale : 1.0f;
        if (!ui_host_init(assets)) rc = 3;
        else if (!strcmp(a.mode, "home-shot")) rc = home_shot(sw, sh, sc, !a.light, a.out ? a.out : "home.png");
        else if (!strcmp(a.mode, "player-shot")) rc = player_ui_shot(a.files, a.nfiles, sw, sh, sc, !a.light, a.out ? a.out : "player.png");
        else rc = editor_shot(a.nfiles ? a.files[0] : NULL, sw, sh, sc, !a.light, a.out ? a.out : "editor.png", a.sel);
        ui_host_shutdown();
    } else if (!strcmp(a.mode, "exec") || !strcmp(a.mode, "api-tools") || !strcmp(a.mode, "api-doc")) {
        if (!ui_host_init(assets)) rc = 3;
        else {
            editor_init(a.nfiles ? load_inputs(&a) : NULL, NULL);
            if (!strcmp(a.mode, "exec")) {
                rc = api_run_script(a.script);
                if (a.out && uw_str_ends_with_ci(a.out, ".uwv")) {      /* tests: the result as a complete project file */
                    char err[512];
                    if (!package_save(a.out, E->proj, NULL, false, NULL, NULL, err, sizeof err)) printf("save %s failed: %s\n", a.out, err);
                } else if (a.out) {
                    char *js = project_to_json(E->proj, false);
                    uw_write_file(a.out, js, strlen(js));
                    free(js);
                }
                printf("script finished: %d failure(s)\n", rc);
            } else {
                char *s2 = !strcmp(a.mode, "api-tools") ? api_tools_json(0) : api_reference_markdown();
                if (a.out) uw_write_file(a.out, s2, strlen(s2)); else printf("%s\n", s2);
                free(s2);
            }
            editor_shutdown();
        }
        ui_host_shutdown();
    } else if (!strcmp(a.mode, "pack")) {
        UwProject *p = load_inputs(&a);
        char err[512];
        const char *out = a.out ? a.out : "project.uwv";
        bool ok = package_save(out, p, NULL, false, NULL, NULL, err, sizeof err);
        printf("%s: %s\n", out, ok ? "ok" : err);
        rc = ok ? 0 : 1;
        project_free(p);
    } else if (!strcmp(a.mode, "sysinfo")) {
        printf("D3D11 device: %s\n", g_gfx->adapter_name);
        diag_sysinfo();
    } else if (!strcmp(a.mode, "bench")) {
        UwProject *p = load_inputs(&a);
        rc = diag_bench(p, 300);
        project_free(p);
    } else if (!strcmp(a.mode, "script-check")) {
        /* --script-check <file.lua | project> [--json]: compile every script and list its parameters */
        rc = 0;
        UwStr out = { 0 };
        uw_str_append(&out, "[");
        int count = 0;
        for (int fi = 0; fi < a.nfiles; fi++) {
            const char *f = a.files[fi];
            UwProject *p = NULL;
            if (uw_str_ends_with_ci(f, ".lua")) {
                void *data;
                size_t size;
                if (!uw_read_file(f, &data, &size)) { printf("%s: cannot read\n", f); rc = 1; continue; }
                char *code = uw_strndup((const char *)data, size);
                uw_free(data);
                p = project_new();
                UwAsset as;
                memset(&as, 0, sizeof as);
                snprintf(as.id, UW_ID_LEN, "file");
                as.type = UW_ASSET_SCRIPT;
                as.name = uw_strdup(uw_path_filename(f));
                as.code = code;
                uw_vec_push(p->assets, as);
            } else {
                char *one[1] = { (char *)f };
                Args b = a;
                b.files[0] = one[0];
                b.nfiles = 1;
                p = load_inputs(&b);
            }
            for (size_t i = 0; p && i < uw_vec_len(p->assets); i++) {
                const UwAsset *as = &p->assets[i];
                if (as->type != UW_ASSET_SCRIPT) continue;
                ScriptInfo si;
                bool ok = interact_probe(as->code, as->name, &si);
                if (!ok) rc = 1;
                if (a.json) {
                    uw_str_appendf(&out, "%s\n {\"script\":\"%s\",\"ok\":%s,\"line\":%d,\"error\":", count++ ? "," : "", as->name, ok ? "true" : "false", si.error_line);
                    yyjson_mut_doc *jd = yyjson_mut_doc_new(NULL);
                    yyjson_mut_val *jv = yyjson_mut_strcpy(jd, si.error);
                    yyjson_mut_doc_set_root(jd, jv);
                    char *js = yyjson_mut_write(jd, 0, NULL);
                    uw_str_append(&out, js);
                    free(js);
                    yyjson_mut_doc_free(jd);
                    uw_str_appendf(&out, ",\"params\":%d}", (int)uw_vec_len(si.params));
                } else {
                    printf("%s: %s%s%s\n", as->name, ok ? "OK" : "错误 ", ok ? "" : si.error, ok && si.title[0] ? "" : "");
                    if (ok) {
                        if (si.title[0]) printf("  名称：%s  类型：%s\n", si.title, si.kind);
                        for (size_t k = 0; k < uw_vec_len(si.params); k++)
                            printf("  参数 %s (%s) 默认 %s  %s\n", si.params[k].name, si.params[k].type, si.params[k].def_json, si.params[k].label);
                    }
                }
                script_info_free(&si);
            }
            project_free(p);
        }
        if (a.json) { uw_str_append(&out, "\n]\n"); printf("%s", out.ptr); }
        uw_str_free(&out);
    } else if (!strcmp(a.mode, "script-run")) {
        /* --script-run <project> [--frames 600] [--events "0.5,tap,1200,540;2,event,next"] [--out shot.png] [--div 4] [--report r.json] */
        UwProject *p = load_inputs(&a);
        char *report = NULL;
        rc = interact_test_run(p, a.frames > 0 ? a.frames : 600, a.events, a.out, a.div > 1 ? a.div : 4, &report);
        if (report) {
            if (a.report) uw_write_file(a.report, report, strlen(report));
            else printf("%s\n", report);
            uw_free(report);
        }
        project_free(p);
    } else if (!strcmp(a.mode, "script-api-doc")) {
        /* --script-api-doc [--decl | --guide] [--out file]: the script API as Markdown, uw.d.lua declarations (--decl) or
           the self-contained guide for AI assistants (--guide) */
        char *s2 = a.guide ? interact_ai_guide() : a.decl ? interact_api_luadecl() : interact_api_markdown();
        if (a.out) uw_write_file(a.out, s2, strlen(s2)); else printf("%s\n", s2);
        uw_free(s2);
    } else if (!strcmp(a.mode, "play-test")) {
        /* --play-test <project> [--time seek] [--end seconds]: the editor's seek / pause / play sequence, headless */
        UwProject *p = load_inputs(&a);
        rc = diag_playtest(p, a.time, a.end > 0 ? a.end : 2.0);
        project_free(p);
    } else if (!strcmp(a.mode, "render-frame")) {
        UwProject *p = load_inputs(&a);
        rc = render_frame_to_png(p, a.time, a.out ? a.out : "frame.png", a.div);
        project_free(p);
    } else if (!strcmp(a.mode, "ai")) {
        /* headless agent run: UW_AI_KEY env var supplies the key for tests */
        if (!ui_host_init(assets)) rc = 3;
        else {
            editor_init(a.nfiles ? load_inputs(&a) : NULL, NULL);
            ai_init(assets);
            ai_sessions_init(false);   /* memory only: like the editor, there is a current session (rename_ai_session works) but nothing is written */
            rc = ai_run_headless(a.prompt, a.yes ? 1 : 0);
            /* let the canvas catch up, then optional outputs */
            if (a.out) {
                char *js = project_to_json(E->proj, false);
                uw_write_file(a.out, js, strlen(js));
                free(js);
            }
            ai_shutdown();
            editor_shutdown();
        }
        ui_host_shutdown();
    } else if (!strcmp(a.mode, "export")) {
        UwProject *p = load_inputs(&a);
        ExportOptions eo;
        memset(&eo, 0, sizeof eo);
        snprintf(eo.path, sizeof eo.path, "%s", a.out ? a.out : "export.mp4");
        eo.fps = a.fps ? a.fps : 30;
        eo.width = p->canvas_w / a.div;
        eo.height = p->canvas_h / a.div;
        eo.codec = a.codec;
        eo.start = a.time;
        eo.end = a.end;
        eo.audio = true;
        rc = export_run_blocking(p, &eo);
        project_free(p);
    } else if (!strcmp(a.mode, "kiosk-child")) {
        rc = kiosk_child();
    } else if (!strcmp(a.mode, "play")) {
        if (a.remote_pin) remote_start(a.remote_port ? a.remote_port : 8686, a.remote_pin);
        UwProject *p = load_inputs(&a);
        a.player.project_path = g_loaded_path;
        a.player.package = g_loaded_pkg;
        rc = player_run(p, &a.player);
        remote_stop();
        project_free(p);
    }

    if (!ui_mode) { uidraw_shutdown(); font_shutdown(); }
    uw_free(assets);
    uw_free(exe_dir);
    media_global_shutdown();
    gfx_shutdown();
    uw_platform_shutdown();
    UW_LOGI("exit rc=%d", rc);
    uw_log_shutdown();
    return rc;
}

int wmain(int argc, wchar_t **wargv) {
#ifndef UW_CONSOLE
    AttachConsole(ATTACH_PARENT_PROCESS);
#endif
    SetConsoleOutputCP(CP_UTF8);
    char **argv = (char **)uw_alloc(sizeof(char *) * (size_t)(argc + 1));
    for (int i = 0; i < argc; i++) argv[i] = uw_wide_to_utf8(wargv[i]);
    int rc = run(argc, argv);
    for (int i = 0; i < argc; i++) uw_free(argv[i]);
    uw_free(argv);
    return rc;
}
