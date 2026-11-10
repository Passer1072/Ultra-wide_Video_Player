#include "debug_overlay.h"
#include "editor.h"
#include "ui_host.h"
#include "../ui/ui.h"
#include "../ui/ui_draw.h"
#include "../gfx/gfx.h"
#include "../engine/playback.h"
#include "../media/audio_out.h"
#ifdef UW_HAS_AI
#include "../ai/agent.h"
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <psapi.h>

#define MAX_SRC 16
extern const void *UI_SHADOW_LG;

/* ---- per-second rates ------------------------------------------------------------------------------------------ */
typedef struct SrcRate { const void *src; i64 dec0, shown0, us0; f64 dec_fps, shown_fps, dec_busy; bool seen; } SrcRate;

static struct {
    bool open;
    f64  t0;
    SrcRate rates[MAX_SRC];
    i64  compose0;
    f64  compose_rate;
    f64  cpu_pct;
    u64  cpu0;
    f64  mem_mb, gpu_mb;
    f64  next_redraw;
} D;

static SrcRate *rate_for(const void *src) {
    for (int i = 0; i < MAX_SRC; i++) if (D.rates[i].src == src) return &D.rates[i];
    for (int i = 0; i < MAX_SRC; i++) if (!D.rates[i].src) { memset(&D.rates[i], 0, sizeof D.rates[i]); D.rates[i].src = src; return &D.rates[i]; }
    return NULL;
}

static u64 process_cpu_100ns(void) {
    FILETIME c, e, k, u;
    if (!GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u)) return 0;
    return ((u64)k.dwHighDateTime << 32 | k.dwLowDateTime) + ((u64)u.dwHighDateTime << 32 | u.dwLowDateTime);
}

void debug_tick(f64 now) {
    if (D.t0 == 0) { D.t0 = now; D.cpu0 = process_cpu_100ns(); return; }
    f64 dt = now - D.t0;
    if (dt < 1.0) return;
    /* video sources */
    PlaybackSourceDebug src[MAX_SRC];
    int n = E && E->pb ? playback_debug_sources(E->pb, src, MAX_SRC) : 0;
    for (int i = 0; i < MAX_SRC; i++) D.rates[i].seen = false;
    for (int i = 0; i < n; i++) {
        SrcRate *r = rate_for(src[i].src);
        if (!r) continue;
        if (r->dec0 || r->shown0 || r->us0) {
            r->dec_fps = (f64)(src[i].st.decoded - r->dec0) / dt;
            r->shown_fps = (f64)(src[i].shown - r->shown0) / dt;
            r->dec_busy = (f64)(src[i].st.decode_us - r->us0) / (dt * 1e6);
        }
        r->dec0 = src[i].st.decoded;
        r->shown0 = src[i].shown;
        r->us0 = src[i].st.decode_us;
        r->seen = true;
    }
    for (int i = 0; i < MAX_SRC; i++) if (D.rates[i].src && !D.rates[i].seen) D.rates[i].src = NULL;
    /* composition */
    f64 cpu, gpu;
    i64 cnt;
    editor_debug_compose(&cpu, &gpu, &cnt);
    D.compose_rate = (f64)(cnt - D.compose0) / dt;
    D.compose0 = cnt;
    /* process */
    u64 c = process_cpu_100ns();
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    D.cpu_pct = (f64)(c - D.cpu0) / 1e7 / dt * 100.0 / UW_MAX(1, (int)si.dwNumberOfProcessors);
    D.cpu0 = c;
    PROCESS_MEMORY_COUNTERS pmc;
    D.mem_mb = K32GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof pmc) ? (f64)pmc.WorkingSetSize / (1024.0 * 1024.0) : -1;
    D.gpu_mb = gfx_gpu_memory_mb();
    D.t0 = now;
}

void debug_overlay_toggle(void) { D.open = !D.open; ui_request_redraw(); }
void debug_overlay_set(bool on) { D.open = on; ui_request_redraw(); }
bool debug_overlay_open(void) { return D.open; }

/* ---- shared formatting ------------------------------------------------------------------------------------------- */
static const char *present_mode(const UiHostStats *hs) {
    return hs->gdi_present ? "GDI 复制（显示器接在另一块显卡上，CPU 回读）" : "DXGI 交换链（垂直同步）";
}

#ifdef UW_HAS_AI
static const char *ai_state_name(void) {
    static const char *n[] = { "空闲", "等待回复", "执行工具", "等待用户批准" };
    int s = (int)ai_state();
    return s >= 0 && s < 4 ? n[s] : "?";
}
#endif

/* ---- JSON (get_debug_stats) ---------------------------------------------------------------------------------- */
void debug_stats_json(yyjson_mut_doc *d, yyjson_mut_val *o) {
    const UiHostStats *hs = ui_host_stats();
    yyjson_mut_val *ui = yyjson_mut_obj(d);
    yyjson_mut_obj_add_real(d, ui, "fps", hs->fps);
    yyjson_mut_obj_add_real(d, ui, "frame_interval_ms_avg", hs->interval_ms_avg);
    yyjson_mut_obj_add_real(d, ui, "frame_interval_ms_max", hs->interval_ms_max);
    yyjson_mut_obj_add_real(d, ui, "frame_work_ms_avg", hs->work_ms_avg);
    yyjson_mut_obj_add_real(d, ui, "frame_work_ms_max", hs->work_ms_max);
    yyjson_mut_obj_add_real(d, ui, "update_ms", hs->before_ms);
    yyjson_mut_obj_add_real(d, ui, "layout_ms", hs->build_ms);
    yyjson_mut_obj_add_real(d, ui, "draw_ms", hs->render_ms);
    yyjson_mut_obj_add_real(d, ui, "present_ms", hs->present_ms);
    yyjson_mut_obj_add_str(d, ui, "present_mode", hs->gdi_present ? "gdi" : "dxgi");
    yyjson_mut_obj_add_int(d, ui, "frames", hs->frames);
    yyjson_mut_obj_add_bool(d, ui, "continuous", ui_host_continuous());
    yyjson_mut_obj_add_val(d, o, "ui", ui);
    f64 cpu, gpu;
    i64 cnt;
    editor_debug_compose(&cpu, &gpu, &cnt);
    yyjson_mut_val *cv = yyjson_mut_obj(d);
    yyjson_mut_obj_add_real(d, cv, "composes_per_sec", D.compose_rate);
    yyjson_mut_obj_add_real(d, cv, "cpu_ms", cpu);
    yyjson_mut_obj_add_real(d, cv, "gpu_ms", gpu);
    if (E) yyjson_mut_obj_add_strcpy(d, cv, "size", ui_fmt("%dx%d", E->proj->canvas_w, E->proj->canvas_h));
    yyjson_mut_obj_add_val(d, o, "canvas", cv);
    yyjson_mut_val *va = yyjson_mut_arr(d);
    PlaybackSourceDebug src[MAX_SRC];
    int n = E && E->pb ? playback_debug_sources(E->pb, src, MAX_SRC) : 0;
    for (int i = 0; i < n; i++) {
        SrcRate *r = rate_for(src[i].src);
        yyjson_mut_val *s = yyjson_mut_obj(d);
        yyjson_mut_obj_add_strcpy(d, s, "role", src[i].role);
        yyjson_mut_obj_add_strcpy(d, s, "file", src[i].file);
        yyjson_mut_obj_add_strcpy(d, s, "codec", src[i].info.vcodec);
        yyjson_mut_obj_add_strcpy(d, s, "pix_fmt", src[i].info.pix_fmt);
        yyjson_mut_obj_add_int(d, s, "width", src[i].info.width);
        yyjson_mut_obj_add_int(d, s, "height", src[i].info.height);
        yyjson_mut_obj_add_real(d, s, "source_fps", src[i].info.fps);
        yyjson_mut_obj_add_bool(d, s, "hardware_decode", src[i].st.hw);
        yyjson_mut_obj_add_real(d, s, "decode_fps", r ? r->dec_fps : 0);
        yyjson_mut_obj_add_real(d, s, "display_fps", r ? r->shown_fps : 0);
        yyjson_mut_obj_add_real(d, s, "decoder_busy", r ? r->dec_busy : 0);
        yyjson_mut_obj_add_int(d, s, "queued_frames", src[i].st.queued_frames);
        yyjson_mut_obj_add_int(d, s, "audio_buffer_ms", src[i].st.audio_ms);
        yyjson_mut_obj_add_int(d, s, "decode_errors", src[i].st.dropped);
        yyjson_mut_arr_append(va, s);
    }
    yyjson_mut_obj_add_val(d, o, "videos", va);
    if (E && E->pb) {
        PlaybackStatus ps;
        playback_status(E->pb, &ps);
        yyjson_mut_val *pv = yyjson_mut_obj(d);
        yyjson_mut_obj_add_real(d, pv, "time", ps.time);
        yyjson_mut_obj_add_real(d, pv, "duration", ps.duration);
        yyjson_mut_obj_add_bool(d, pv, "playing", ps.playing);
        yyjson_mut_obj_add_bool(d, pv, "waiting", ps.waiting);
        yyjson_mut_obj_add_str(d, pv, "clock", ps.audio_clock ? "audio" : "system");
        yyjson_mut_obj_add_val(d, o, "playback", pv);
    }
    yyjson_mut_val *rv = yyjson_mut_obj(d);
    yyjson_mut_obj_add_real(d, rv, "process_cpu_percent", D.cpu_pct);
    yyjson_mut_obj_add_real(d, rv, "working_set_mb", D.mem_mb);
    yyjson_mut_obj_add_real(d, rv, "gpu_memory_mb", D.gpu_mb);
    yyjson_mut_obj_add_strcpy(d, rv, "gpu", g_gfx ? g_gfx->adapter_name : "");
    yyjson_mut_obj_add_strcpy(d, rv, "audio_device", audio_out_active() ? audio_out_device_name() : "");
    yyjson_mut_obj_add_val(d, o, "resources", rv);
}

/* ---- overlay ------------------------------------------------------------------------------------------------- */
static void graph_draw(UwRect r, void *u) {
    UW_UNUSED(u);
    const UiHostStats *hs = ui_host_stats();
    uidraw_rect(r, ui_alpha(g_theme.bg, 0.6f), ui_radius(ui_dp(4)));
    f32 top = 50.0f;                                    /* ms at the top edge */
    f32 y60 = r.y + r.h - r.h * (16.7f / top), y30 = r.y + r.h - r.h * (33.3f / top);
    uidraw_rect((UwRect){ r.x, y60, r.w, 1 }, ui_alpha(g_theme.success, 0.5f), ui_radius(0));
    uidraw_rect((UwRect){ r.x, y30, r.w, 1 }, ui_alpha(g_theme.warning, 0.5f), ui_radius(0));
    int n = UI_HOST_HIST;
    f32 bw = r.w / (f32)n;
    for (int i = 0; i < n; i++) {
        int k = (hs->hist_head + i) % n;
        f32 iv = hs->hist_interval[k], wk = hs->hist_work[k];
        if (iv <= 0 && wk <= 0) continue;
        f32 hi = UW_MIN(iv, top) / top * r.h, hw = UW_MIN(wk, top) / top * r.h;
        UwColor ci = iv > 33.4f ? g_theme.danger : iv > 17.5f ? g_theme.warning : g_theme.accent;
        uidraw_rect((UwRect){ r.x + i * bw, r.y + r.h - hi, UW_MAX(bw - 0.5f, 1.0f), hi }, ui_alpha(ci, 0.35f), ui_radius(0));
        uidraw_rect((UwRect){ r.x + i * bw, r.y + r.h - hw, UW_MAX(bw - 0.5f, 1.0f), hw }, ui_alpha(g_theme.text, 0.75f), ui_radius(0));
    }
}

static void row(const char *k, const char *v) {
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(8) } }) {
        CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(64)), UI_FIT } } }) { ui_text(k, FONT_REGULAR, UI_FS_SMALL, g_theme.text3); }
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT } } }) {
            ui_paragraph(ui_fmt("dbg-%s-%u", k, uw_hash_str(v) & 0xFFFF), v, FONT_REGULAR, UI_FS_SMALL, g_theme.text, 1.3f);
        }
    }
}

static void heading(const char *t) {
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .padding = UI_PAD(0, 0, 4, 0) } }) {
        ui_text(t, FONT_SEMIBOLD, UI_FS_SMALL, g_theme.dark ? g_theme.accent_hover : g_theme.accent);
    }
}

void debug_overlay_build(void) {
    if (!D.open) return;
    /* refresh the numbers twice a second without forcing continuous rendering */
    if (ui_time() >= D.next_redraw - 1e-3) D.next_redraw = ui_time() + 0.5;
    ui_request_redraw_at(D.next_redraw);
    const UiHostStats *hs = ui_host_stats();
    Clay__OpenElement();
    Clay_ElementDeclaration dd;
    memset(&dd, 0, sizeof dd);
    dd.id = CLAY_ID("debug-overlay");
    dd.floating.attachTo = CLAY_ATTACH_TO_ROOT;
    dd.floating.offset = (Clay_Vector2){ ui_dp(12), ui_dp(52) };
    dd.floating.zIndex = 120;
    dd.layout.sizing = (Clay_Sizing){ CLAY_SIZING_FIXED(ui_dp(400)), CLAY_SIZING_FIT(0) };
    dd.layout.layoutDirection = CLAY_TOP_TO_BOTTOM;
    dd.layout.padding = UI_PAD(12, 12, 8, 10);
    dd.layout.childGap = (uint16_t)ui_dp(4);
    dd.backgroundColor = ui_col(ui_alpha(g_theme.panel, 0.95f));
    dd.cornerRadius = UI_RADIUS_ALL(10);
    dd.border = (Clay_BorderElementConfig){ ui_col(g_theme.border_strong), { 1, 1, 1, 1, 0 } };
    dd.userData = (void *)UI_SHADOW_LG;
    Clay__ConfigureOpenElement(dd);
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        ui_icon(ICON_ACTIVITY, 13, g_theme.accent);
        ui_text("调试信息", FONT_SEMIBOLD, UI_FS_LABEL, g_theme.text);
        ui_text("F12", FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
        ui_spacer();
        bool cont = ui_host_continuous();
        if (ui_checkbox("dbg-cont", &cont, "持续刷新")) ui_host_set_continuous(cont);
        if (ui_icon_button_sized("dbg-close", ICON_X, "关闭 (F12)", false, 22, 13)) D.open = false;
    }
    heading("界面");
    row("帧率", ui_fmt("%.1f fps · 帧间隔 平均 %.1f ms / 最长 %.1f ms%s", hs->fps, hs->interval_ms_avg, hs->interval_ms_max,
                       ui_host_continuous() ? "" : "（按需渲染：空闲时帧率低是正常的，勾选“持续刷新”可测满帧）"));
    row("每帧耗时", ui_fmt("平均 %.2f ms，最长 %.2f ms：更新 %.2f · 布局 %.2f · 绘制 %.2f · 呈现 %.2f", hs->work_ms_avg, hs->work_ms_max,
                          hs->before_ms, hs->build_ms, hs->render_ms, hs->present_ms));
    row("呈现", ui_fmt("%s · %d×%d · 缩放 %.0f%%", present_mode(hs), hs->width, hs->height, ui_scale() * 100));
    ui_custom(CLAY_ID("dbg-graph"), (Clay_Sizing){ CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_dp(54)) }, graph_draw, NULL);
    ui_text("白：每帧 CPU 耗时 · 彩：帧间隔 · 绿线 16.7 ms (60 fps) · 黄线 33.3 ms", FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
    f64 cpu, gpu;
    i64 cnt;
    editor_debug_compose(&cpu, &gpu, &cnt);
    heading("画布合成");
    row("合成", ui_fmt("%.1f 次/秒 · CPU 提交 %.2f ms · GPU %s · 画布 %d×%d", D.compose_rate, cpu, gpu >= 0 ? ui_fmt("%.2f ms", gpu) : "--",
                       E ? E->proj->canvas_w : 0, E ? E->proj->canvas_h : 0));
    heading("视频");
    PlaybackSourceDebug src[MAX_SRC];
    int n = E && E->pb ? playback_debug_sources(E->pb, src, MAX_SRC) : 0;
    if (!n) row("", "没有打开的视频或音频");
    for (int i = 0; i < n; i++) {
        SrcRate *r = rate_for(src[i].src);
        const MediaInfo *mi = &src[i].info;
        if (mi->has_video)
            row(src[i].role, ui_fmt("%s\n%s %d×%d %.2f fps %s · %s · 解码 %.1f fps (忙 %.0f%%) · 显示 %.1f fps · 队列 %d 帧 · 音频缓冲 %d ms%s",
                                    src[i].file, mi->vcodec, mi->width, mi->height, mi->fps, mi->pix_fmt, src[i].st.hw ? "硬解 D3D11VA" : "软解",
                                    r ? r->dec_fps : 0, r ? r->dec_busy * 100 : 0, r ? r->shown_fps : 0, src[i].st.queued_frames, src[i].st.audio_ms,
                                    src[i].st.dropped ? ui_fmt(" · 解码错误 %d", src[i].st.dropped) : ""));
        else row(src[i].role, ui_fmt("%s\n%s · 音频缓冲 %d ms", src[i].file, mi->acodec, src[i].st.audio_ms));
    }
    if (E && E->pb) {
        PlaybackStatus ps;
        playback_status(E->pb, &ps);
        heading("播放");
        row("状态", ui_fmt("%.2f / %.2f s · %s · 时钟：%s · 音量 %.0f%%%s", ps.time, ps.duration, ps.waiting ? "缓冲中" : ps.playing ? "播放中" : "暂停",
                           ps.audio_clock ? "音频" : "系统", ps.volume * 100, ps.muted ? "（静音）" : ""));
    }
    heading("资源");
    row("进程", ui_fmt("CPU %.1f%% · 内存 %.0f MB · 显存 %s", D.cpu_pct, D.mem_mb, D.gpu_mb >= 0 ? ui_fmt("%.0f MB", D.gpu_mb) : "--"));
    row("设备", ui_fmt("%s%s", g_gfx ? g_gfx->adapter_name : "", audio_out_active() ? ui_fmt(" · %s", audio_out_device_name()) : ""));
#ifdef UW_HAS_AI
    row("AI", ai_state_name());
#endif
    Clay__CloseElement();
}
