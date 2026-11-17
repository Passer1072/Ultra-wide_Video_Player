/* Win32 window, input events, monitors. */
#ifndef UW_WINDOW_H
#define UW_WINDOW_H

#include "../base/base.h"

typedef enum UwEventType {
    UW_EV_NONE,
    UW_EV_KEY_DOWN,
    UW_EV_KEY_UP,
    UW_EV_CHAR,            /* text input (UTF-32 code point, after IME) */
    UW_EV_MOUSE_MOVE,
    UW_EV_MOUSE_DOWN,
    UW_EV_MOUSE_UP,
    UW_EV_MOUSE_WHEEL,
    UW_EV_MOUSE_LEAVE,
    UW_EV_RESIZE,
    UW_EV_CLOSE,
    UW_EV_DROP_FILES,
    UW_EV_DPI_CHANGED,
    UW_EV_FOCUS,
    UW_EV_IME_COMPOSITION, /* text = current composition string (UTF-8), empty when ended */
    UW_EV_TOUCH,           /* touch / pen contact (windows created with .touch): key = contact id, button = 0 down 1 move 2 up 3 cancel */
} UwEventType;

enum { UW_MOD_SHIFT = 1, UW_MOD_CTRL = 2, UW_MOD_ALT = 4 };
enum { UW_MOUSE_LEFT = 0, UW_MOUSE_RIGHT = 1, UW_MOUSE_MIDDLE = 2 };

typedef struct UwEvent {
    UwEventType type;
    int  key;              /* Win32 virtual-key code */
    bool repeat;
    u32  codepoint;
    f32  x, y;             /* client pixels */
    int  button;
    int  clicks;           /* 1 or 2 (double click) */
    f32  wheel_x, wheel_y; /* notches */
    int  mods;
    bool focused;
    char **files;          /* UTF-8 paths (owned by the window until the next poll) */
    int  nfiles;
    char text[256];
} UwEvent;

/* Hit-test regions for windows with a custom title bar. */
typedef enum UwHit { UW_HIT_CLIENT, UW_HIT_CAPTION, UW_HIT_MINIMIZE, UW_HIT_MAXIMIZE, UW_HIT_CLOSE } UwHit;
typedef UwHit (*UwHitTestFn)(void *user, f32 x, f32 y);

typedef struct UwWindowDesc {
    const char *title;
    int  x, y, w, h;          /* outer rect; w<=0 -> default size centered */
    bool borderless;          /* popup window covering x,y,w,h exactly     */
    bool topmost;
    bool custom_titlebar;     /* client area extends into the caption      */
    bool accept_files;
    UwHitTestFn hit_test;
    void *hit_user;
    bool start_maximized;
    int  min_w, min_h;
    bool touch;               /* deliver touch / pen as UW_EV_TOUCH (multi-touch) instead of emulated mouse clicks */
} UwWindowDesc;

typedef struct UwWindow UwWindow;

UwWindow *uw_window_create(const UwWindowDesc *d);
void      uw_window_destroy(UwWindow *w);
void     *uw_window_hwnd(UwWindow *w);
bool      uw_window_pump(UwWindow *w);                 /* process OS messages; false once closed */
void      uw_window_wait(UwWindow *w, int timeout_ms); /* sleep until input or timeout */
bool      uw_window_poll(UwWindow *w, UwEvent *ev);    /* next queued event */
void      uw_window_size(UwWindow *w, int *cw, int *ch);
f32       uw_window_dpi_scale(UwWindow *w);
bool      uw_window_is_maximized(UwWindow *w);
bool      uw_window_is_minimized(UwWindow *w);
bool      uw_window_has_focus(UwWindow *w);
void      uw_window_set_title(UwWindow *w, const char *utf8);
void      uw_window_show_cursor(UwWindow *w, bool show);
void      uw_window_set_cursor(UwWindow *w, int cursor);   /* 0 arrow 1 ibeam 2 hand 3 sizewe 4 sizens 5 sizeall 6 wait */
void      uw_window_set_rect(UwWindow *w, int x, int y, int ww, int hh, bool borderless, bool topmost);
void      uw_window_get_rect(UwWindow *w, int *x, int *y, int *ww, int *hh);   /* outer rect, screen px */
/* True fullscreen = borderless over a whole monitor (m == NULL: the one the window is on). Leaving it restores the
   placement the window had before; a window that was created borderless has none, then `fallback` (x, y, w, h) is
   used (NULL: 80 % of the work area). */
struct UwMonitor;
void      uw_window_enter_fullscreen(UwWindow *w, const struct UwMonitor *m, bool topmost);
void      uw_window_exit_fullscreen(UwWindow *w, const int *fallback);
bool      uw_window_is_fullscreen(UwWindow *w);
bool      uw_window_monitor(UwWindow *w, struct UwMonitor *out);               /* the monitor the window is on */
void      uw_window_minimize(UwWindow *w);
void      uw_window_toggle_maximize(UwWindow *w);
void      uw_window_close(UwWindow *w);
void      uw_window_set_ime_pos(UwWindow *w, f32 x, f32 y, f32 line_h);
void      uw_window_capture_mouse(UwWindow *w, bool capture);
bool      uw_key_down(int vk);
/* Called from inside the OS modal size/move loop so the app can keep rendering. */
void      uw_window_set_redraw_cb(UwWindow *w, void (*fn)(void *user), void *user);
void      uw_window_get_mouse(UwWindow *w, f32 *x, f32 *y);

/* Clipboard (UTF-8). */
char     *uw_clipboard_get(void);
void      uw_clipboard_set(const char *utf8);
/* files copied in Explorer (CF_HDROP): a vec of uw_alloc'ed UTF-8 paths, free with uw_free_paths; NULL when none */
char    **uw_clipboard_files(void);
/* a picture on the clipboard (screenshot, "copy image"): RGBA top-down, uw_free; false when none */
bool      uw_clipboard_image(u8 **rgba, int *w, int *h);

/* Monitors */
typedef struct UwMonitor {
    char name[64];
    int  x, y, w, h;
    int  wx, wy, ww, wh;      /* work area */
    bool primary;
    f32  dpi_scale;
    int  refresh;
} UwMonitor;
int uw_monitors(UwMonitor *out, int max);
int uw_monitor_pick_ultrawide(const UwMonitor *m, int n);   /* index of 7680x1080 / widest >= 3:1, or -1 */

void uw_platform_init(void);   /* DPI awareness, COM, timer resolution */
void uw_platform_shutdown(void);
void uw_prevent_sleep(bool on);

#endif
