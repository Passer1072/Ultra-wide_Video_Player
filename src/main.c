/*
 * UltraWall Studio entry point.
 *
 *   UltraWall.exe                         editor
 *   UltraWall.exe show.uwv                fullscreen playback (one click)
 *   UltraWall.exe --play <file...>        play project or media files
 *   UltraWall.exe --render-frame <file> --time 12.5 --out f.png
 *   UltraWall.exe --probe <file>
 *
 * Common options: --window  --monitor N  --rect x,y,w,h  --split a,b  --fill blur|mirror|edge|color|gradient|none
 *                 --no-audio  --no-loop  --stats  --exit-after S  --gfx-debug  --div N
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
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
        else if (!strcmp(s, "--render-frame")) a->mode = "render-frame";
        else if (!strcmp(s, "--probe")) a->mode = "probe";
        else if (!strcmp(s, "--sysinfo")) a->mode = "sysinfo";
        else if (!strcmp(s, "--bench")) a->mode = "bench";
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
    if (!a->mode) a->mode = a->nfiles ? "play" : "edit";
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
    if (!gfx_init(a.gfx_debug)) {
        MessageBoxW(NULL, L"无法初始化 Direct3D 11，请更新显卡驱动。", L"UltraWall Studio", MB_ICONERROR);
        return 2;
    }
    media_global_init();

    char *exe_dir = uw_exe_dir();
    char *assets = uw_path_join(exe_dir, "assets");
    bool ui_mode = !strcmp(a.mode, "ui-gallery") || !strcmp(a.mode, "ui-shot") || !strcmp(a.mode, "edit") || !strcmp(a.mode, "editor-shot") ||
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
    } else if (!strcmp(a.mode, "edit") || !strcmp(a.mode, "editor-shot")) {
        if (!ui_host_init(assets)) rc = 3;
        else if (!strcmp(a.mode, "edit")) rc = editor_run(a.nfiles ? a.files[0] : NULL);
        else rc = editor_shot(a.nfiles ? a.files[0] : NULL, a.size[0] > 0 ? a.size[0] : 1920, a.size[1] > 0 ? a.size[1] : 1080,
                              a.scale > 0 ? a.scale : 1.0f, !a.light, a.out ? a.out : "editor.png", a.sel);
        ui_host_shutdown();
    } else if (!strcmp(a.mode, "exec") || !strcmp(a.mode, "api-tools") || !strcmp(a.mode, "api-doc")) {
        if (!ui_host_init(assets)) rc = 3;
        else {
            editor_init(a.nfiles ? load_inputs(&a) : NULL, NULL);
            if (!strcmp(a.mode, "exec")) {
                rc = api_run_script(a.script);
                if (a.out) {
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
