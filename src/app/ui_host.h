/* Hosts a full-window UI: window + swapchain + UI frame loop, or an offscreen screenshot. */
#ifndef UW_UI_HOST_H
#define UW_UI_HOST_H

#include "../ui/ui.h"

typedef struct UiHostCallbacks {
    void (*build)(void *user, UwWindow *win, int w, int h);      /* declare the UI (inside ui_begin/end) */
    bool (*wants_frame)(void *user);                                /* continuous rendering (e.g. playback)  */
    void (*on_event)(void *user, const UwEvent *e);                 /* raw events (optional)                 */
    bool (*on_close)(void *user);                                   /* return false to veto closing          */
    void (*before_ui)(void *user, f64 now);                         /* per-frame update before layout        */
    void *user;
} UiHostCallbacks;

bool ui_host_init(const char *assets_dir);
void ui_host_shutdown(void);
int  ui_host_run(const char *title, const UiHostCallbacks *cb, int min_w, int min_h);
/* Same with a start size in dp (centred on the primary display); 0 = the default 80 % of the work area. */
int  ui_host_run_sized(const char *title, const UiHostCallbacks *cb, int min_w, int min_h, int w_dp, int h_dp);
int  ui_host_shot(const UiHostCallbacks *cb, int w, int h, f32 scale, const char *out_png);
UwWindow *ui_host_window(void);
/* The next frame the window draws, as RGBA (our own window only, nothing else on the screen). Main thread.
   request: false when there is no window (command line). take: true once, the caller frees the pixels. */
bool ui_host_capture_request(void);
bool ui_host_capture_take(u8 **rgba, int *w, int *h);

/* Frame statistics (debug overlay / get_debug_stats). Averages cover the last second. */
#define UI_HOST_HIST 240
typedef struct UiHostStats {
    f64  fps;                              /* frames presented in the last second (rendering is on demand) */
    f64  interval_ms_avg, interval_ms_max; /* time between presented frames */
    f64  work_ms_avg, work_ms_max;         /* CPU time of one frame (all phases) */
    f64  before_ms, build_ms, render_ms, present_ms;
    f32  hist_work[UI_HOST_HIST];          /* ms per frame, ring */
    f32  hist_interval[UI_HOST_HIST];
    int  hist_head;
    i64  frames;
    bool gdi_present;                      /* window on a display of another adapter (CPU copy path) */
    int  width, height;
} UiHostStats;
const UiHostStats *ui_host_stats(void);
/* Keep rendering every frame (measure the maximum frame rate); off = on-demand rendering. */
void ui_host_set_continuous(bool on);
bool ui_host_continuous(void);

#endif
