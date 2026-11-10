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
int  ui_host_shot(const UiHostCallbacks *cb, int w, int h, f32 scale, const char *out_png);
UwWindow *ui_host_window(void);

#endif
