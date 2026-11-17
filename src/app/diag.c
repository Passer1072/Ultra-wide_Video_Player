/* Diagnostics: GPU adapters/outputs listing and an offscreen composition benchmark. */
#include "diag.h"
#include "../gfx/gfx.h"
#include "../compose/compose.h"
#include "../engine/playback.h"
#include "../platform/window.h"
#include "../media/audio_out.h"
#include <dbghelp.h>

/* ---- crash dumps --------------------------------------------------------------------------------------------- */
typedef BOOL (WINAPI *MiniDumpWriteDumpFn)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE, PMINIDUMP_EXCEPTION_INFORMATION,
                                           PMINIDUMP_USER_STREAM_INFORMATION, PMINIDUMP_CALLBACK_INFORMATION);
static wchar_t g_dump_dir[MAX_PATH];

static LONG WINAPI crash_filter(EXCEPTION_POINTERS *ep) {
    static volatile LONG once;
    if (InterlockedExchange(&once, 1)) return EXCEPTION_CONTINUE_SEARCH;
    UW_LOGE("crash: exception 0x%08lx at %p", ep->ExceptionRecord->ExceptionCode, ep->ExceptionRecord->ExceptionAddress);
    HMODULE dh = LoadLibraryW(L"dbghelp.dll");
    MiniDumpWriteDumpFn fn = dh ? (MiniDumpWriteDumpFn)(void *)GetProcAddress(dh, "MiniDumpWriteDump") : NULL;
    if (fn && g_dump_dir[0]) {
        SYSTEMTIME st;
        GetLocalTime(&st);
        wchar_t path[MAX_PATH + 64];
        swprintf(path, UW_ARRAY_COUNT(path), L"%ls\\crash_%04d%02d%02d_%02d%02d%02d.dmp", g_dump_dir, st.wYear, st.wMonth, st.wDay, st.wHour,
                 st.wMinute, st.wSecond);
        HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (f != INVALID_HANDLE_VALUE) {
            MINIDUMP_EXCEPTION_INFORMATION mi = { GetCurrentThreadId(), ep, FALSE };
            fn(GetCurrentProcess(), GetCurrentProcessId(), f, (MINIDUMP_TYPE)(MiniDumpWithIndirectlyReferencedMemory | MiniDumpWithThreadInfo),
               &mi, NULL, NULL);
            CloseHandle(f);
            char *u = uw_wide_to_utf8(path);
            UW_LOGE("crash dump written: %s", u);
            uw_free(u);
        }
    }
    uw_log_shutdown();
    return EXCEPTION_CONTINUE_SEARCH;
}

void diag_install_crash_handler(void) {
    char *base = uw_localappdata_dir();
    char *logs = uw_path_join(base, "logs");
    uw_mkdirs(logs);
    wchar_t *w = uw_utf8_to_wide(logs);
    wcsncpy(g_dump_dir, w, MAX_PATH - 1);
    uw_free(w);
    uw_free(logs);
    uw_free(base);
    SetUnhandledExceptionFilter(crash_filter);
}

void diag_sysinfo(void) {
    IDXGIFactory1 *f = NULL;
    if (FAILED(CreateDXGIFactory1(&IID_IDXGIFactory1, (void **)&f))) return;
    printf("== GPU adapters ==\n");
    for (UINT i = 0;; i++) {
        IDXGIAdapter1 *a = NULL;
        if (IDXGIFactory1_EnumAdapters1(f, i, &a) == DXGI_ERROR_NOT_FOUND) break;
        DXGI_ADAPTER_DESC1 d;
        IDXGIAdapter1_GetDesc1(a, &d);
        char *name = uw_wide_to_utf8(d.Description);
        printf("[%u] %s  vram=%llu MB%s\n", i, name, (unsigned long long)(d.DedicatedVideoMemory >> 20),
               (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) ? " (software)" : "");
        uw_free(name);
        for (UINT o = 0;; o++) {
            IDXGIOutput *out = NULL;
            if (IDXGIAdapter1_EnumOutputs(a, o, &out) == DXGI_ERROR_NOT_FOUND) break;
            DXGI_OUTPUT_DESC od;
            IDXGIOutput_GetDesc(out, &od);
            char *dn = uw_wide_to_utf8(od.DeviceName);
            printf("     output %s  %ldx%ld at %ld,%ld\n", dn, od.DesktopCoordinates.right - od.DesktopCoordinates.left,
                   od.DesktopCoordinates.bottom - od.DesktopCoordinates.top, od.DesktopCoordinates.left, od.DesktopCoordinates.top);
            uw_free(dn);
            IDXGIOutput_Release(out);
        }
        IDXGIAdapter1_Release(a);
    }
    IDXGIFactory1_Release(f);
    printf("== Monitors ==\n");
    UwMonitor m[16];
    int n = uw_monitors(m, 16);
    int uw = uw_monitor_pick_ultrawide(m, n);
    for (int i = 0; i < n; i++)
        printf("[%d] %s %dx%d @%d,%d %dHz scale %.0f%%%s%s\n", i, m[i].name, m[i].w, m[i].h, m[i].x, m[i].y, m[i].refresh,
               m[i].dpi_scale * 100, m[i].primary ? " primary" : "", i == uw ? "  <- ultra-wide output" : "");
    printf("== Audio devices ==\n");
    UwAudioDevice ad[32];
    int na = audio_out_list(ad, 32);
    for (int i = 0; i < na; i++) printf("[%d] %s%s\n", i, ad[i].name, ad[i].is_default ? " (default)" : "");
}

/* The editor's transport sequence without a window: seek while paused, show the frame, play; then pause, wait and
   play again. Prints the state four times a second and what playback waits for. Returns 1 when it stayed stuck in
   "buffering" at the end of either run. */
int diag_playtest(UwProject *proj, f64 seek_t, f64 seconds) {
    Composer *comp = composer_create();
    Playback *pb = playback_create(proj, true, NULL);
    GfxTarget canvas = { 0 };
    gfx_target_ensure(&canvas, proj->canvas_w, proj->canvas_h, UW_CANVAS_FORMAT, false);
    int stuck = 0;
    playback_seek(pb, seek_t);
    for (int phase = 0; phase < 2; phase++) {
        /* paused at the playhead, composing like the editor does (frames get consumed) */
        f64 t_end = uw_time_now() + (phase == 0 ? 1.5 : 0.7);
        while (uw_time_now() < t_end) {
            playback_update(pb);
            ComposeFrame cf;
            playback_compose_input(pb, &cf);
            composer_render(comp, &cf, &canvas);
            uw_sleep_ms(16);
        }
        PlaybackStatus st0;
        playback_status(pb, &st0);
        printf("playtest: %s at %.2f s\n", phase == 0 ? "play" : "pause, then play again", st0.time);
        playback_play(pb);
        f64 t0 = uw_time_now(), next_print = t0;
        PlaybackStatus st;
        memset(&st, 0, sizeof st);
        while (uw_time_now() - t0 < seconds) {
            playback_update(pb);
            ComposeFrame cf;
            playback_compose_input(pb, &cf);
            composer_render(comp, &cf, &canvas);
            playback_status(pb, &st);
            if (uw_time_now() >= next_print) {
                char why[400];
                int nb = st.waiting ? playback_debug_blockers(pb, why, sizeof why) : 0;
                printf("  +%.2fs  time %.2f  %s%s%s\n", uw_time_now() - t0, st.time, st.waiting ? "BUFFERING" : "playing", nb ? "  waiting for: " : "", nb ? why : "");
                next_print += 0.25;
            }
            uw_sleep_ms(16);
        }
        if (st.waiting) { stuck = 1; printf("playtest: STUCK in buffering\n"); }
        playback_pause(pb);
    }
    printf("playtest: %s\n", stuck ? "FAILED" : "ok");
    gfx_target_release(&canvas);
    playback_destroy(pb);
    composer_destroy(comp);
    return stuck;
}

int diag_bench(UwProject *proj, int frames) {
    Composer *comp = composer_create();
    Playback *pb = playback_create(proj, false, NULL);
    playback_seek(pb, 1.0);
    GfxTarget canvas = { 0 };
    gfx_target_ensure(&canvas, proj->canvas_w, proj->canvas_h, UW_CANVAS_FORMAT, true);
    GfxTarget out = { 0 };
    gfx_target_ensure(&out, 1920, 270, DXGI_FORMAT_B8G8R8A8_UNORM, false);
    f64 deadline = uw_time_now() + 10;
    while (!playback_all_ready(pb) && uw_time_now() < deadline) { playback_update(pb); uw_sleep_ms(2); }
    playback_play(pb);

    D3D11_QUERY_DESC qd = { D3D11_QUERY_EVENT, 0 };
    ID3D11Query *q = NULL;
    ID3D11Device_CreateQuery(g_gfx->dev, &qd, &q);
    f64 total = 0, worst = 0;
    int done = 0;
    f64 *samples = (f64 *)uw_alloc(sizeof(f64) * (size_t)frames);
    f64 t_start = uw_time_now();
    for (int i = 0; i < frames; i++) {
        f64 t0 = uw_time_now();
        playback_update(pb);
        ComposeFrame cf;
        playback_compose_input(pb, &cf);
        composer_render(comp, &cf, &canvas);
        UwRect r = { 0, 0, 1920, 270 };
        composer_present(&canvas, out.rtv, out.w, out.h, r, true);
        ID3D11DeviceContext_End(g_gfx->ctx, (ID3D11Asynchronous *)q);
        while (ID3D11DeviceContext_GetData(g_gfx->ctx, (ID3D11Asynchronous *)q, NULL, 0, 0) == S_FALSE) { /* spin */ }
        f64 ms = (uw_time_now() - t0) * 1000.0;
        samples[i] = ms;
        if (i >= 30) { total += ms; if (ms > worst) worst = ms; done++; }
        /* pace to roughly 60 Hz so decoders keep up like in real playback */
        f64 target = t_start + (i + 1) / 60.0;
        while (uw_time_now() < target) uw_sleep_ms(1);
    }
    int n = frames - 30;
    f64 *s2 = samples + 30;
    for (int a = 0; a < n; a++)
        for (int b = a + 1; b < n; b++)
            if (s2[b] < s2[a]) { f64 t = s2[a]; s2[a] = s2[b]; s2[b] = t; }
    printf("bench: %d frames after warm-up, canvas %dx%d: avg %.2f  p50 %.2f  p95 %.2f  p99 %.2f  max %.2f ms\n", done,
           canvas.w, canvas.h, total / UW_MAX(done, 1), s2[n / 2], s2[n * 95 / 100], s2[n * 99 / 100], worst);
    uw_free(samples);
    if (q) ID3D11Query_Release(q);
    gfx_target_release(&out);
    gfx_target_release(&canvas);
    playback_destroy(pb);
    composer_destroy(comp);
    return 0;
}
