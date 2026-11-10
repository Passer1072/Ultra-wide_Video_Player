/* Diagnostics: GPU adapters/outputs listing and an offscreen composition benchmark. */
#include "diag.h"
#include "../gfx/gfx.h"
#include "../compose/compose.h"
#include "../engine/playback.h"
#include "../platform/window.h"
#include "../media/audio_out.h"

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
