/* Export dialog: options -> background job stepped from the editor frame loop -> progress / result. */
#include "editor.h"
#include "editor_ui.h"
#include "../export/export.h"
#include "../project/project_json.h"
#include "../platform/dialogs.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>

static struct {
    ExportOptions opt;
    bool opt_init;
    int  fps_idx, codec;
    int  format;             /* 0 mp4 1 mov 2 mkv 3 webm */
    int  size_idx;           /* 0 full 1 half 2 quarter 3 custom width */
    f32  custom_w;
    bool custom_range;
    f32  range[2];
    f32  bitrate;
    /* job */
    ExportJob *job;
    UwProject *snapshot;     /* the job renders a frozen copy, editing can continue */
    bool finished, failed;
    char error[512];
    char path[260];
    f64  t_start, t_total;
} X;

static const int k_fps[] = { 25, 30, 50, 60 };

static void init_opts(void) {
    if (X.opt_init) return;
    memset(&X.opt, 0, sizeof X.opt);
    X.fps_idx = 1;
    X.codec = UW_EXP_HEVC;
    X.format = 0;
    X.size_idx = 0;
    X.custom_w = 3840;
    X.opt.audio = true;
    X.bitrate = 0;
    X.opt_init = true;
}

static const char *k_ext[] = { "mp4", "mov", "mkv", "webm" };
static const UwFileKind k_kind[] = { UW_FILES_EXPORT, UW_FILES_EXPORT_MOV, UW_FILES_EXPORT_MKV, UW_FILES_EXPORT_WEBM };

static void out_size(int *w, int *h) {
    UwProject *p = E->proj;
    f32 k = X.size_idx == 1 ? 0.5f : X.size_idx == 2 ? 0.25f : X.size_idx == 3 ? UW_CLAMP(X.custom_w, 320.0f, (f32)p->canvas_w) / p->canvas_w : 1.0f;
    *w = ((int)lroundf(p->canvas_w * k)) & ~1;
    *h = ((int)lroundf(p->canvas_h * k)) & ~1;
}

static char *default_name(void) {
    const char *base = E->path ? uw_path_filename(E->path) : (E->proj->title && E->proj->title[0] ? E->proj->title : "超宽画面");
    char *n = uw_strdup(base);
    char *dot = strrchr(n, '.');
    if (dot && E->path) *dot = 0;
    int w, h;
    out_size(&w, &h);
    char *r = uw_fmt("%s_%dx%d.%s", n, w, h, k_ext[UW_CLAMP(X.format, 0, 3)]);
    uw_free(n);
    return r;
}

bool editor_export_running(void) { return X.job && !X.finished; }

bool editor_export_start(const ExportOptions *o, char *err, size_t errn) {
    if (editor_export_running()) { snprintf(err, errn, "已有导出任务正在进行"); return false; }
    if (!uw_vec_len(E->proj->clips) && project_timeline_duration(E->proj) <= 0) { snprintf(err, errn, "时间轴为空，请先在播放列表中加入视频"); return false; }
    if (X.job) { export_free(X.job); X.job = NULL; }
    if (X.snapshot) { project_free(X.snapshot); X.snapshot = NULL; }
    X.snapshot = project_clone(E->proj);
    X.job = export_start(X.snapshot, o, err, errn);
    if (!X.job) { project_free(X.snapshot); X.snapshot = NULL; return false; }
    snprintf(X.path, sizeof X.path, "%s", o->path);
    X.finished = X.failed = false;
    X.error[0] = 0;
    X.t_start = uw_time_now();
    UW_LOGI("export: started %s (%d fps, codec %d, %.1f..%.1f)", o->path, o->fps, o->codec, o->start, o->end);
    ui_modal_open("export");
    return true;
}

void editor_export_cancel(void) {
    if (editor_export_running()) export_cancel(X.job);
}

void editor_export_tick(void) {
    if (!editor_export_running()) return;
    /* ~45 ms of encoding per UI frame keeps the editor responsive */
    if (!export_step(X.job, 0.045)) {
        X.finished = true;
        X.failed = export_failed(X.job);
        snprintf(X.error, sizeof X.error, "%s", X.failed ? export_error(X.job) : "");
        X.t_total = uw_time_now() - X.t_start;
        export_free(X.job);
        X.job = NULL;
        project_free(X.snapshot);
        X.snapshot = NULL;
        if (X.failed) ui_toast(UI_TOAST_ERROR, "导出失败：%s", X.error);
        else ui_toast(UI_TOAST_SUCCESS, "导出完成：%s", uw_path_filename(X.path));
        editor_status(X.failed ? "导出失败" : "导出完成 %s", X.failed ? "" : X.path);
    }
    ui_request_redraw();
}

void editor_export_info(EditorExportInfo *info) {
    memset(info, 0, sizeof *info);
    info->running = editor_export_running();
    info->finished = X.finished;
    info->failed = X.failed;
    snprintf(info->path, sizeof info->path, "%s", X.path);
    snprintf(info->error, sizeof info->error, "%s", X.error);
    if (info->running) {
        info->progress = export_progress(X.job);
        info->eta = export_eta(X.job);
        snprintf(info->status, sizeof info->status, "%s", export_status(X.job));
    } else if (X.finished) {
        info->progress = X.failed ? 0 : 1;
        info->elapsed = X.t_total;
    }
}

void editor_export_open(void) {
    init_opts();
    ui_modal_open("export");
}

static void reveal(const char *path) {
    char *arg = uw_fmt("/select,\"%s\"", path);
    wchar_t *w = uw_utf8_to_wide(arg);
    ShellExecuteW(NULL, L"open", L"explorer.exe", w, NULL, SW_SHOWNORMAL);
    uw_free(w);
    uw_free(arg);
}

static void fmt_dur(f64 s, char *out, size_t n) {
    int t = (int)(s + 0.5);
    if (t >= 3600) snprintf(out, n, "%d:%02d:%02d", t / 3600, (t / 60) % 60, t % 60);
    else snprintf(out, n, "%d:%02d", t / 60, t % 60);
}

typedef struct ExportPreset { const char *name, *desc; int format, codec, size; } ExportPreset;
static const ExportPreset k_presets[] = {
    { "展厅母版", "HEVC · 原尺寸，画质最好，用于本软件或专业播放器", 0, UW_EXP_HEVC, 0 },
    { "通用 MP4", "H.264 · 任何播放器 / 电脑都能直接打开", 0, UW_EXP_H264, 1 },
    { "剪辑母版", "ProRes 422 HQ · MOV，导入 Pr / AE / 达芬奇继续剪辑", 1, UW_EXP_PRORES, 0 },
    { "网页 WebM", "VP9 · 网页、在线展示", 3, UW_EXP_VP9, 2 },
};

/* codec choices per container */
static const int k_fmt_codecs[4][3] = { { UW_EXP_HEVC, UW_EXP_H264, UW_EXP_AV1 }, { UW_EXP_PRORES, UW_EXP_H264, UW_EXP_HEVC },
                                        { UW_EXP_HEVC, UW_EXP_H264, UW_EXP_AV1 }, { UW_EXP_VP9, UW_EXP_AV1, -1 } };
static const char *codec_label(int c) {
    switch (c) {
    case UW_EXP_HEVC: return "HEVC (H.265)";
    case UW_EXP_H264: return "H.264 兼容";
    case UW_EXP_AV1: return "AV1";
    case UW_EXP_PRORES: return "ProRes 422 HQ";
    case UW_EXP_VP9: return "VP9";
    default: return "";
    }
}

static void options_view(void) {
    UwProject *p = E->proj;
    f64 dur = project_timeline_duration(p);
    /* one-click presets */
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(8) } }) {
        for (int i = 0; i < (int)UW_ARRAY_COUNT(k_presets); i++) {
            const ExportPreset *pr = &k_presets[i];
            bool sel = X.format == pr->format && X.codec == pr->codec && X.size_idx == pr->size;
            Clay_ElementId id = ui_idi("ex-pre", i);
            UiState st = ui_interact(id, true);
            if (st.clicked) { X.format = pr->format; X.codec = pr->codec; X.size_idx = pr->size; }
            CLAY({ .id = id, .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .padding = UI_PAD(10, 10, 8, 8), .childGap = (uint16_t)ui_dp(3) },
                   .backgroundColor = ui_col(sel ? g_theme.accent_soft : ui_mix(g_theme.panel2, g_theme.panel3, st.hover_t)), .cornerRadius = UI_RADIUS_ALL(9),
                   .border = { ui_cola(g_theme.accent, sel ? 0.7f : 0), { 1, 1, 1, 1, 0 } } }) {
                ui_text(pr->name, FONT_SEMIBOLD, UI_FS_LABEL, g_theme.text);
                ui_paragraph(ui_fmt("ex-pre-d-%d", i), pr->desc, FONT_REGULAR, 11.0f, g_theme.text3, 1.35f);
            }
        }
    }
    static const char *fmts[] = { "MP4", "MOV", "MKV", "WebM" };
    ui_prop_begin("格式");
    if (ui_segmented("ex-fmt", &X.format, fmts, NULL, 4)) X.codec = k_fmt_codecs[X.format][0];
    ui_prop_end();
    const char *cl[3];
    int cmap[3], nc = 0, cur = 0;
    for (int i = 0; i < 3; i++) {
        int c = k_fmt_codecs[X.format][i];
        if (c < 0) continue;
        if (c == X.codec) cur = nc;
        cmap[nc] = c;
        cl[nc++] = codec_label(c);
    }
    ui_prop_begin("编码");
    if (ui_segmented("ex-codec", &cur, cl, NULL, nc)) X.codec = cmap[cur];
    ui_prop_end();
    if (X.codec != cmap[cur]) X.codec = cmap[cur];
    int ow, oh;
    out_size(&ow, &oh);
    static const char *sizes[] = { "原尺寸", "一半", "四分之一", "自定义" };
    ui_prop_begin("尺寸");
    ui_segmented("ex-size", &X.size_idx, sizes, NULL, 4);
    ui_prop_end();
    if (X.size_idx == 3) {
        ui_prop_begin("宽度");
        ui_drag_float("ex-cw", &X.custom_w, 8, 320, (f32)p->canvas_w, "%.0f px");
        ui_prop_end();
    }
    ui_prop_begin("输出");
    ui_text(ui_fmt("%d × %d · %s · %s", ow, oh, fmts[X.format], codec_label(X.codec)), FONT_MEDIUM, UI_FS_BODY, g_theme.text);
    ui_prop_end();
    static const char *fps[] = { "25", "30", "50", "60" };
    ui_prop_begin("帧率");
    ui_segmented("ex-fps", &X.fps_idx, fps, NULL, 4);
    ui_prop_end();
    if (X.codec != UW_EXP_PRORES) {
        ui_prop_begin("码率");
        ui_drag_float("ex-br", &X.bitrate, 0.5f, 0, 400, X.bitrate <= 0 ? "自动" : "%.0f Mbps");
        ui_prop_end();
    }
    static const char *ranges[] = { "整条时间轴", "自定义范围" };
    int rr = X.custom_range ? 1 : 0;
    ui_prop_begin("范围");
    if (ui_segmented("ex-range", &rr, ranges, NULL, 2)) {
        X.custom_range = rr == 1;
        if (X.custom_range && X.range[1] <= X.range[0]) { X.range[0] = 0; X.range[1] = (f32)dur; }
    }
    ui_prop_end();
    if (X.custom_range) {
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(6) } }) {
            ui_drag_float("ex-r0", &X.range[0], 0.05f, 0, (f32)dur, "开始 %.1f 秒");
            ui_drag_float("ex-r1", &X.range[1], 0.05f, 0, (f32)dur, "结束 %.1f 秒");
        }
    }
    ui_prop_begin("声音");
    ui_toggle("ex-audio", &X.opt.audio);
    ui_prop_end();
    f64 len = X.custom_range ? UW_MAX(0.0, (f64)X.range[1] - X.range[0]) : dur;
    char d[32];
    fmt_dur(len, d, sizeof d);
    f64 px = (f64)ow * oh * k_fps[X.fps_idx];
    f64 mbps = X.codec == UW_EXP_PRORES ? px * 0.000106 * 8 / 8 : X.bitrate > 0 ? X.bitrate : px / 1.0e6 * 0.22 * (X.codec == UW_EXP_AV1 ? 0.7 : 1.0);
    const char *note = X.codec == UW_EXP_H264 && ow > 4096 ? "提示：超过 4096 像素宽的 H.264 由系统编码器完成，速度较慢；部分电视、手机无法播放这么宽的 H.264，可选择「一半」尺寸。"
                     : X.codec == UW_EXP_HEVC ? "提示：Windows 自带「电影和电视」播放 HEVC 需要安装 HEVC 扩展；PotPlayer、VLC 及本软件可直接播放。需要任何电脑都能打开时请选「通用 MP4」。"
                     : X.codec == UW_EXP_PRORES ? "提示：ProRes 是剪辑用的高画质格式，文件很大（约每分钟数 GB），适合交给剪辑软件继续制作。"
                     : X.codec == UW_EXP_VP9 ? "提示：VP9 为软件编码，导出速度较慢，适合网页播放。" : "";
    ui_paragraph("ex-info", ui_fmt("时长 %s · %lld 帧 · 预计文件约 %.0f MB。导出时可以继续编辑（导出的是开始时的项目状态）。%s",
                                   d, (long long)ceil(len * k_fps[X.fps_idx]), len * mbps / 8.0, note),
                 FONT_REGULAR, UI_FS_SMALL, g_theme.text3, 1.45f);
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(8), .padding = UI_PAD(0, 0, 6, 0) } }) {
        ui_spacer();
        if (ui_button("ex-cancel", NULL, "取消", UI_BTN_SECONDARY)) ui_modal_close();
        if (ui_button("ex-go", ICON_DOWNLOAD, "选择位置并导出", UI_BTN_PRIMARY)) {
            char *def = default_name();
            char *path = uw_dialog_save(E->win ? uw_window_hwnd(E->win) : NULL, "导出视频", k_kind[UW_CLAMP(X.format, 0, 3)], def);
            uw_free(def);
            if (path) {
                ExportOptions o = X.opt;
                snprintf(o.path, sizeof o.path, "%s", path);
                o.fps = k_fps[X.fps_idx];
                o.codec = X.codec;
                o.width = ow;
                o.height = oh;
                o.bitrate_mbps = (int)X.bitrate;
                o.start = X.custom_range ? X.range[0] : 0;
                o.end = X.custom_range ? X.range[1] : 0;
                char err[256];
                if (!editor_export_start(&o, err, sizeof err)) ui_toast(UI_TOAST_ERROR, "无法导出：%s", err);
                uw_free(path);
            }
        }
    }
}

static void progress_view(void) {
    EditorExportInfo in;
    editor_export_info(&in);
    ui_text(uw_path_filename(in.path), FONT_SEMIBOLD, UI_FS_BODY, g_theme.text);
    if (in.running) {
        ui_progress(in.progress);
        char eta[32];
        fmt_dur(in.eta, eta, sizeof eta);
        ui_text(ui_fmt("%.1f%% · %s · 剩余约 %s", in.progress * 100, in.status, in.eta > 0 ? eta : "计算中"), FONT_REGULAR, UI_FS_SMALL, g_theme.text2);
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(8), .padding = UI_PAD(0, 0, 6, 0) } }) {
            ui_spacer();
            if (ui_button("ex-hide", NULL, "后台导出", UI_BTN_SECONDARY)) ui_modal_close();
            if (ui_button("ex-stop", ICON_SQUARE, "取消导出", UI_BTN_DANGER)) editor_export_cancel();
        }
    } else {
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .padding = UI_PAD(10, 10, 8, 8), .childGap = (uint16_t)ui_dp(8) },
               .backgroundColor = ui_col(in.failed ? g_theme.danger_soft : ui_alpha(g_theme.success, 0.12f)), .cornerRadius = UI_RADIUS_ALL(8) }) {
            ui_icon(in.failed ? ICON_CIRCLE_X : ICON_CIRCLE_CHECK, 14, in.failed ? g_theme.danger : g_theme.success);
            char t[32];
            fmt_dur(in.elapsed, t, sizeof t);
            ui_paragraph("ex-result", in.failed ? ui_fmt("导出失败：%s", in.error) : ui_fmt("导出完成，用时 %s。", t), FONT_REGULAR, UI_FS_SMALL, g_theme.text2, 1.4f);
        }
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(8), .padding = UI_PAD(0, 0, 6, 0) } }) {
            ui_spacer();
            if (!in.failed && ui_button("ex-reveal", ICON_FOLDER_OPEN, "打开所在文件夹", UI_BTN_SECONDARY)) reveal(in.path);
            if (ui_button("ex-again", NULL, in.failed ? "返回设置" : "再导出一个", UI_BTN_SECONDARY)) { X.finished = false; X.path[0] = 0; }
            if (ui_button("ex-done", ICON_CHECK, "完成", UI_BTN_PRIMARY)) { X.finished = false; X.path[0] = 0; ui_modal_close(); }
        }
    }
}

void editor_export_dialog(void) {
    if (!ui_modal_begin("export", "导出视频", 640)) return;
    init_opts();
    if (editor_export_running() || X.finished) progress_view();
    else options_view();
    ui_modal_end();
}

void editor_export_shutdown(void) {
    if (X.job) { export_cancel(X.job); export_step(X.job, 0); export_free(X.job); X.job = NULL; }
    if (X.snapshot) { project_free(X.snapshot); X.snapshot = NULL; }
}
