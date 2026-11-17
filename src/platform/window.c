#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <imm.h>
#include <dwmapi.h>
#include <timeapi.h>
#include <objbase.h>
#include "window.h"

#define MAX_EVENTS 512

struct UwWindow {
    HWND hwnd;
    UwWindowDesc desc;
    UwEvent queue[MAX_EVENTS];
    int head, tail;
    char **drop_files;
    int ndrop;
    bool closed;
    bool tracking_leave;
    bool cursor_hidden;
    int cursor;
    f32 ime_x, ime_y, ime_h;
    wchar_t pending_high;
    UwHit nc_pressed;
    void (*redraw)(void *);
    void *redraw_user;
    bool in_size_move;
    int min_w, min_h;
    bool fullscreen;               /* borderless over a monitor */
    bool has_placement;            /* placement saved when fullscreen was entered */
    WINDOWPLACEMENT placement;
};

static const wchar_t *k_class = L"UltraWallWindow";

static void push(UwWindow *w, const UwEvent *e) {
    int next = (w->tail + 1) % MAX_EVENTS;
    if (next == w->head) return; /* full: drop */
    w->queue[w->tail] = *e;
    w->tail = next;
}

static int mods_now(void) {
    int m = 0;
    if (GetKeyState(VK_SHIFT) & 0x8000) m |= UW_MOD_SHIFT;
    if (GetKeyState(VK_CONTROL) & 0x8000) m |= UW_MOD_CTRL;
    if (GetKeyState(VK_MENU) & 0x8000) m |= UW_MOD_ALT;
    return m;
}

static UINT window_dpi(HWND h) {
    UINT d = GetDpiForWindow(h);
    return d ? d : 96;
}

static void emit_mouse(UwWindow *w, UwEventType t, f32 x, f32 y, int button, int clicks) {
    UwEvent e = { 0 };
    e.type = t;
    e.x = x;
    e.y = y;
    e.button = button;
    e.clicks = clicks;
    e.mods = mods_now();
    push(w, &e);
}

static LRESULT nc_hit_test(UwWindow *w, HWND h, LPARAM lp) {
    POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
    ScreenToClient(h, &pt);
    RECT rc;
    GetClientRect(h, &rc);
    if (w->fullscreen) return HTCLIENT;      /* no resize borders, no caption while fullscreen */
    if (!IsZoomed(h)) {
        int b = MulDiv(6, (int)window_dpi(h), 96);
        bool l = pt.x < b, r = pt.x >= rc.right - b, t = pt.y < b, bo = pt.y >= rc.bottom - b;
        if (t && l) return HTTOPLEFT;
        if (t && r) return HTTOPRIGHT;
        if (bo && l) return HTBOTTOMLEFT;
        if (bo && r) return HTBOTTOMRIGHT;
        if (t) return HTTOP;
        if (bo) return HTBOTTOM;
        if (l) return HTLEFT;
        if (r) return HTRIGHT;
    }
    if (w->desc.hit_test) {
        switch (w->desc.hit_test(w->desc.hit_user, (f32)pt.x, (f32)pt.y)) {
        case UW_HIT_CAPTION: return HTCAPTION;
        case UW_HIT_MINIMIZE: return HTMINBUTTON;
        case UW_HIT_MAXIMIZE: return HTMAXBUTTON;
        case UW_HIT_CLOSE: return HTCLOSE;
        default: break;
        }
    }
    return HTCLIENT;
}

static LRESULT CALLBACK wnd_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    UwWindow *w = (UwWindow *)GetWindowLongPtrW(h, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
        CREATESTRUCTW *cs = (CREATESTRUCTW *)lp;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
        return DefWindowProcW(h, msg, wp, lp);
    }
    if (!w) return DefWindowProcW(h, msg, wp, lp);
    UwEvent e = { 0 };
    switch (msg) {
    case WM_NCCALCSIZE:
        if (w->desc.custom_titlebar && wp) {
            NCCALCSIZE_PARAMS *p = (NCCALCSIZE_PARAMS *)lp;
            if (IsZoomed(h)) {
                UINT dpi = window_dpi(h);
                int fx = GetSystemMetricsForDpi(SM_CXFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
                int fy = GetSystemMetricsForDpi(SM_CYFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
                p->rgrc[0].left += fx;
                p->rgrc[0].right -= fx;
                p->rgrc[0].top += fy;
                p->rgrc[0].bottom -= fy;
            }
            return 0;
        }
        break;
    case WM_NCHITTEST:
        if (w->desc.custom_titlebar) return nc_hit_test(w, h, lp);
        break;
    case WM_NCMOUSEMOVE:
        if (w->desc.custom_titlebar) {
            POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            ScreenToClient(h, &pt);
            emit_mouse(w, UW_EV_MOUSE_MOVE, (f32)pt.x, (f32)pt.y, 0, 0);
            if (!w->tracking_leave) {
                TRACKMOUSEEVENT tme = { sizeof tme, TME_LEAVE | TME_NONCLIENT, h, 0 };
                TrackMouseEvent(&tme);
                w->tracking_leave = true;
            }
            if (wp == HTMINBUTTON || wp == HTMAXBUTTON || wp == HTCLOSE) return 0;
        }
        break;
    case WM_NCLBUTTONDOWN:
    case WM_NCLBUTTONDBLCLK:
        if (w->desc.custom_titlebar && (wp == HTMINBUTTON || wp == HTMAXBUTTON || wp == HTCLOSE)) {
            w->nc_pressed = wp == HTMINBUTTON ? UW_HIT_MINIMIZE : wp == HTMAXBUTTON ? UW_HIT_MAXIMIZE : UW_HIT_CLOSE;
            return 0;
        }
        break;
    case WM_NCLBUTTONUP:
        if (w->desc.custom_titlebar && (wp == HTMINBUTTON || wp == HTMAXBUTTON || wp == HTCLOSE)) {
            UwHit hit = wp == HTMINBUTTON ? UW_HIT_MINIMIZE : wp == HTMAXBUTTON ? UW_HIT_MAXIMIZE : UW_HIT_CLOSE;
            if (hit == w->nc_pressed) {
                if (hit == UW_HIT_MINIMIZE) ShowWindow(h, SW_MINIMIZE);
                else if (hit == UW_HIT_MAXIMIZE) ShowWindow(h, IsZoomed(h) ? SW_RESTORE : SW_MAXIMIZE);
                else PostMessageW(h, WM_CLOSE, 0, 0);
            }
            w->nc_pressed = UW_HIT_CLIENT;
            return 0;
        }
        break;
    case WM_NCMOUSELEAVE:
    case WM_MOUSELEAVE:
        w->tracking_leave = false;
        e.type = UW_EV_MOUSE_LEAVE;
        push(w, &e);
        return 0;
    case WM_GETMINMAXINFO: {
        MINMAXINFO *mm = (MINMAXINFO *)lp;
        UINT dpi = window_dpi(h);
        if (w->min_w) mm->ptMinTrackSize.x = MulDiv(w->min_w, (int)dpi, 96);
        if (w->min_h) mm->ptMinTrackSize.y = MulDiv(w->min_h, (int)dpi, 96);
        return 0;
    }
    case WM_ENTERSIZEMOVE: w->in_size_move = true; SetTimer(h, 1, 16, NULL); return 0;
    case WM_EXITSIZEMOVE: w->in_size_move = false; KillTimer(h, 1); return 0;
    case WM_TIMER:
        if (wp == 1 && w->in_size_move && w->redraw) w->redraw(w->redraw_user);
        return 0;
    case WM_SIZE:
        e.type = UW_EV_RESIZE;
        e.x = (f32)LOWORD(lp);
        e.y = (f32)HIWORD(lp);
        push(w, &e);
        if (w->in_size_move && w->redraw) w->redraw(w->redraw_user);
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(h, &ps);
        EndPaint(h, &ps);
        if (w->redraw) w->redraw(w->redraw_user);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_DPICHANGED: {
        RECT *r = (RECT *)lp;
        SetWindowPos(h, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        e.type = UW_EV_DPI_CHANGED;
        e.x = (f32)HIWORD(wp) / 96.0f;
        push(w, &e);
        return 0;
    }
    case WM_CLOSE:
        e.type = UW_EV_CLOSE;
        push(w, &e);
        return 0;
    case WM_DESTROY:
        w->closed = true;
        return 0;
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
        e.type = UW_EV_FOCUS;
        e.focused = msg == WM_SETFOCUS;
        push(w, &e);
        return 0;
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        e.type = UW_EV_KEY_DOWN;
        e.key = (int)wp;
        e.repeat = (lp & (1 << 30)) != 0;
        e.mods = mods_now();
        push(w, &e);
        if (msg == WM_SYSKEYDOWN && wp == VK_F4) break; /* keep Alt+F4 */
        if (msg == WM_SYSKEYDOWN) return 0;
        return 0;
    case WM_KEYUP:
    case WM_SYSKEYUP:
        e.type = UW_EV_KEY_UP;
        e.key = (int)wp;
        e.mods = mods_now();
        push(w, &e);
        return 0;
    case WM_CHAR: {
        wchar_t c = (wchar_t)wp;
        u32 cp = c;
        if (c >= 0xD800 && c <= 0xDBFF) { w->pending_high = c; return 0; }
        if (c >= 0xDC00 && c <= 0xDFFF) {
            if (!w->pending_high) return 0;
            cp = 0x10000 + (((u32)w->pending_high - 0xD800) << 10) + ((u32)c - 0xDC00);
            w->pending_high = 0;
        }
        if (cp < 32 || cp == 127) return 0;
        e.type = UW_EV_CHAR;
        e.codepoint = cp;
        e.mods = mods_now();
        push(w, &e);
        return 0;
    }
    case WM_IME_STARTCOMPOSITION: {
        HIMC imc = ImmGetContext(h);
        if (imc) {
            COMPOSITIONFORM cf = { CFS_POINT, { (LONG)w->ime_x, (LONG)w->ime_y }, { 0 } };
            ImmSetCompositionWindow(imc, &cf);
            CANDIDATEFORM cand = { 0, CFS_EXCLUDE, { (LONG)w->ime_x, (LONG)(w->ime_y) },
                                   { (LONG)w->ime_x, (LONG)w->ime_y, (LONG)w->ime_x + 1, (LONG)(w->ime_y + w->ime_h) } };
            ImmSetCandidateWindow(imc, &cand);
            ImmReleaseContext(h, imc);
        }
        break;
    }
    case WM_MOUSEMOVE:
        if (!w->tracking_leave) {
            TRACKMOUSEEVENT tme = { sizeof tme, TME_LEAVE, h, 0 };
            TrackMouseEvent(&tme);
            w->tracking_leave = true;
        }
        emit_mouse(w, UW_EV_MOUSE_MOVE, (f32)GET_X_LPARAM(lp), (f32)GET_Y_LPARAM(lp), 0, 0);
        return 0;
    case WM_LBUTTONDOWN: emit_mouse(w, UW_EV_MOUSE_DOWN, (f32)GET_X_LPARAM(lp), (f32)GET_Y_LPARAM(lp), UW_MOUSE_LEFT, 1); return 0;
    case WM_LBUTTONDBLCLK: emit_mouse(w, UW_EV_MOUSE_DOWN, (f32)GET_X_LPARAM(lp), (f32)GET_Y_LPARAM(lp), UW_MOUSE_LEFT, 2); return 0;
    case WM_LBUTTONUP: emit_mouse(w, UW_EV_MOUSE_UP, (f32)GET_X_LPARAM(lp), (f32)GET_Y_LPARAM(lp), UW_MOUSE_LEFT, 1); return 0;
    case WM_RBUTTONDOWN: emit_mouse(w, UW_EV_MOUSE_DOWN, (f32)GET_X_LPARAM(lp), (f32)GET_Y_LPARAM(lp), UW_MOUSE_RIGHT, 1); return 0;
    case WM_RBUTTONUP: emit_mouse(w, UW_EV_MOUSE_UP, (f32)GET_X_LPARAM(lp), (f32)GET_Y_LPARAM(lp), UW_MOUSE_RIGHT, 1); return 0;
    case WM_MBUTTONDOWN: emit_mouse(w, UW_EV_MOUSE_DOWN, (f32)GET_X_LPARAM(lp), (f32)GET_Y_LPARAM(lp), UW_MOUSE_MIDDLE, 1); return 0;
    case WM_MBUTTONUP: emit_mouse(w, UW_EV_MOUSE_UP, (f32)GET_X_LPARAM(lp), (f32)GET_Y_LPARAM(lp), UW_MOUSE_MIDDLE, 1); return 0;
    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ScreenToClient(h, &pt);
        e.type = UW_EV_MOUSE_WHEEL;
        e.x = (f32)pt.x;
        e.y = (f32)pt.y;
        f32 d = (f32)GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA;
        if (msg == WM_MOUSEWHEEL) e.wheel_y = d; else e.wheel_x = d;
        e.mods = mods_now();
        push(w, &e);
        return 0;
    }
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            if (w->cursor_hidden) { SetCursor(NULL); return TRUE; }
            static const LPCWSTR ids[] = { IDC_ARROW, IDC_IBEAM, IDC_HAND, IDC_SIZEWE, IDC_SIZENS, IDC_SIZEALL, IDC_WAIT, IDC_SIZENWSE, IDC_SIZENESW, IDC_NO };
            int c = UW_CLAMP(w->cursor, 0, (int)UW_ARRAY_COUNT(ids) - 1);
            SetCursor(LoadCursorW(NULL, ids[c]));
            return TRUE;
        }
        break;
    case WM_POINTERDOWN:
    case WM_POINTERUPDATE:
    case WM_POINTERUP:
    case WM_POINTERCAPTURECHANGED: {
        if (!w->desc.touch) break;
        UINT32 pid = GET_POINTERID_WPARAM(wp);
        POINTER_INPUT_TYPE pt = PT_POINTER;
        if (!GetPointerType(pid, &pt) || (pt != PT_TOUCH && pt != PT_PEN)) break;     /* the mouse stays a mouse */
        POINT p = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        if (msg != WM_POINTERCAPTURECHANGED) ScreenToClient(h, &p);
        e.type = UW_EV_TOUCH;
        e.key = (int)pid;
        e.button = msg == WM_POINTERDOWN ? 0 : msg == WM_POINTERUPDATE ? 1 : msg == WM_POINTERUP ? 2 : 3;
        e.x = (f32)p.x;
        e.y = (f32)p.y;
        push(w, &e);
        return 0;                               /* handled: no emulated mouse messages for this contact */
    }
    case WM_DROPFILES: {
        HDROP drop = (HDROP)wp;
        UINT n = DragQueryFileW(drop, 0xFFFFFFFF, NULL, 0);
        for (int i = 0; i < w->ndrop; i++) uw_free(w->drop_files[i]);
        uw_free(w->drop_files);
        w->drop_files = (char **)uw_alloc(sizeof(char *) * (n ? n : 1));
        w->ndrop = 0;
        for (UINT i = 0; i < n; i++) {
            UINT len = DragQueryFileW(drop, i, NULL, 0);
            wchar_t *buf = (wchar_t *)uw_alloc(sizeof(wchar_t) * (len + 1));
            DragQueryFileW(drop, i, buf, len + 1);
            w->drop_files[w->ndrop++] = uw_wide_to_utf8(buf);
            uw_free(buf);
        }
        POINT pt;
        DragQueryPoint(drop, &pt);
        DragFinish(drop);
        e.type = UW_EV_DROP_FILES;
        e.files = w->drop_files;
        e.nfiles = w->ndrop;
        e.x = (f32)pt.x;
        e.y = (f32)pt.y;
        push(w, &e);
        return 0;
    }
    default: break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

void uw_platform_init(void) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    timeBeginPeriod(1);
    WNDCLASSEXW wc = { sizeof wc };
    wc.style = CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(1));
    wc.hIconSm = wc.hIcon;
    wc.lpszClassName = k_class;
    wc.hbrBackground = NULL;
    RegisterClassExW(&wc);
}

void uw_platform_shutdown(void) {
    timeEndPeriod(1);
    CoUninitialize();
}

void uw_prevent_sleep(bool on) {
    SetThreadExecutionState(on ? (ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED) : ES_CONTINUOUS);
}

UwWindow *uw_window_create(const UwWindowDesc *d) {
    UwWindow *w = UW_NEW(UwWindow);
    w->desc = *d;
    w->min_w = d->min_w;
    w->min_h = d->min_h;
    DWORD style, ex = 0;
    if (d->borderless) style = WS_POPUP;
    else style = WS_OVERLAPPEDWINDOW;
    if (d->topmost) ex |= WS_EX_TOPMOST;
    if (d->accept_files) ex |= WS_EX_ACCEPTFILES;
    int x = d->x, y = d->y, ww = d->w, hh = d->h;
    if (ww <= 0 || hh <= 0) {
        RECT wa;
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
        ww = (int)((wa.right - wa.left) * 0.8);
        hh = (int)((wa.bottom - wa.top) * 0.8);
        x = wa.left + ((wa.right - wa.left) - ww) / 2;
        y = wa.top + ((wa.bottom - wa.top) - hh) / 2;
    }
    wchar_t *title = uw_utf8_to_wide(d->title ? d->title : UW_APP_NAME);
    w->fullscreen = d->borderless;
    w->hwnd = CreateWindowExW(ex, k_class, title, style, x, y, ww, hh, NULL, NULL, GetModuleHandleW(NULL), w);
    uw_free(title);
    if (!w->hwnd) { uw_free(w); return NULL; }
    if (d->custom_titlebar) {
        /* keep DWM shadow + rounded corners */
        MARGINS m = { 0, 0, 1, 0 };
        DwmExtendFrameIntoClientArea(w->hwnd, &m);
        SetWindowPos(w->hwnd, NULL, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER);
    }
    ShowWindow(w->hwnd, d->start_maximized ? SW_SHOWMAXIMIZED : SW_SHOW);
    UpdateWindow(w->hwnd);
    if (d->borderless) SetForegroundWindow(w->hwnd);
    return w;
}

void uw_window_destroy(UwWindow *w) {
    if (!w) return;
    if (w->hwnd) DestroyWindow(w->hwnd);
    for (int i = 0; i < w->ndrop; i++) uw_free(w->drop_files[i]);
    uw_free(w->drop_files);
    uw_free(w);
}

void *uw_window_hwnd(UwWindow *w) { return w->hwnd; }

bool uw_window_pump(UwWindow *w) {
    MSG m;
    while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    return !w->closed;
}

void uw_window_wait(UwWindow *w, int timeout_ms) {
    UW_UNUSED(w);
    MsgWaitForMultipleObjectsEx(0, NULL, timeout_ms < 0 ? INFINITE : (DWORD)timeout_ms, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
}

bool uw_window_poll(UwWindow *w, UwEvent *ev) {
    if (w->head == w->tail) return false;
    *ev = w->queue[w->head];
    w->head = (w->head + 1) % MAX_EVENTS;
    return true;
}

void uw_window_size(UwWindow *w, int *cw, int *ch) {
    RECT rc;
    GetClientRect(w->hwnd, &rc);
    *cw = rc.right - rc.left;
    *ch = rc.bottom - rc.top;
}

f32 uw_window_dpi_scale(UwWindow *w) { return (f32)window_dpi(w->hwnd) / 96.0f; }
bool uw_window_is_maximized(UwWindow *w) { return IsZoomed(w->hwnd) != 0; }
bool uw_window_is_minimized(UwWindow *w) { return IsIconic(w->hwnd) != 0; }
bool uw_window_has_focus(UwWindow *w) { return GetForegroundWindow() == w->hwnd; }

void uw_window_set_title(UwWindow *w, const char *utf8) {
    wchar_t *t = uw_utf8_to_wide(utf8);
    SetWindowTextW(w->hwnd, t);
    uw_free(t);
}

void uw_window_show_cursor(UwWindow *w, bool show) {
    w->cursor_hidden = !show;
    POINT p;
    GetCursorPos(&p);
    SetCursorPos(p.x, p.y); /* triggers WM_SETCURSOR */
}

void uw_window_set_cursor(UwWindow *w, int cursor) {
    if (w->cursor == cursor) return;
    w->cursor = cursor;
    POINT p;
    GetCursorPos(&p);
    if (WindowFromPoint(p) == w->hwnd) {
        static const LPCWSTR ids[] = { IDC_ARROW, IDC_IBEAM, IDC_HAND, IDC_SIZEWE, IDC_SIZENS, IDC_SIZEALL, IDC_WAIT, IDC_SIZENWSE, IDC_SIZENESW, IDC_NO };
        int c = UW_CLAMP(cursor, 0, (int)UW_ARRAY_COUNT(ids) - 1);
        if (!w->cursor_hidden) SetCursor(LoadCursorW(NULL, ids[c]));
    }
}

void uw_window_set_rect(UwWindow *w, int x, int y, int ww, int hh, bool borderless, bool topmost) {
    LONG_PTR style = GetWindowLongPtrW(w->hwnd, GWL_STYLE);
    style &= ~(LONG_PTR)(WS_POPUP | WS_OVERLAPPEDWINDOW);
    style |= borderless ? WS_POPUP : WS_OVERLAPPEDWINDOW;
    SetWindowLongPtrW(w->hwnd, GWL_STYLE, style | WS_VISIBLE);
    w->desc.borderless = borderless;
    w->fullscreen = borderless;
    SetWindowPos(w->hwnd, topmost ? HWND_TOPMOST : HWND_NOTOPMOST, x, y, ww, hh, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
}

void uw_window_get_rect(UwWindow *w, int *x, int *y, int *ww, int *hh) {
    RECT r;
    GetWindowRect(w->hwnd, &r);
    *x = r.left; *y = r.top; *ww = r.right - r.left; *hh = r.bottom - r.top;
}

static void fill_monitor(HMONITOR hm, UwMonitor *m);

bool uw_window_monitor(UwWindow *w, UwMonitor *out) {
    HMONITOR hm = MonitorFromWindow(w->hwnd, MONITOR_DEFAULTTONEAREST);
    if (!hm) return false;
    fill_monitor(hm, out);
    return out->w > 0;
}

bool uw_window_is_fullscreen(UwWindow *w) { return w->fullscreen; }

void uw_window_enter_fullscreen(UwWindow *w, const UwMonitor *m, bool topmost) {
    UwMonitor cur;
    if (!m) { if (!uw_window_monitor(w, &cur)) return; m = &cur; }
    if (!w->fullscreen) {
        w->placement.length = sizeof w->placement;
        w->has_placement = GetWindowPlacement(w->hwnd, &w->placement) != 0;
    }
    LONG_PTR style = GetWindowLongPtrW(w->hwnd, GWL_STYLE);
    style &= ~(LONG_PTR)(WS_POPUP | WS_OVERLAPPEDWINDOW | WS_MAXIMIZE);
    SetWindowLongPtrW(w->hwnd, GWL_STYLE, style | WS_POPUP | WS_VISIBLE);
    w->fullscreen = true;
    w->desc.borderless = true;
    SetWindowPos(w->hwnd, topmost ? HWND_TOPMOST : HWND_NOTOPMOST, m->x, m->y, m->w, m->h, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    SetForegroundWindow(w->hwnd);
}

void uw_window_exit_fullscreen(UwWindow *w, const int *fallback) {
    if (!w->fullscreen) return;
    LONG_PTR style = GetWindowLongPtrW(w->hwnd, GWL_STYLE);
    style &= ~(LONG_PTR)(WS_POPUP | WS_OVERLAPPEDWINDOW);
    SetWindowLongPtrW(w->hwnd, GWL_STYLE, style | WS_OVERLAPPEDWINDOW | WS_VISIBLE);
    w->fullscreen = false;
    w->desc.borderless = false;
    if (w->has_placement) {
        SetWindowPos(w->hwnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_FRAMECHANGED);
        SetWindowPlacement(w->hwnd, &w->placement);
        w->has_placement = false;
        return;
    }
    int x, y, ww, hh;
    if (fallback) { x = fallback[0]; y = fallback[1]; ww = fallback[2]; hh = fallback[3]; }
    else {
        UwMonitor m;
        if (!uw_window_monitor(w, &m)) return;
        ww = (int)(m.ww * 0.8); hh = (int)(m.wh * 0.8);
        x = m.wx + (m.ww - ww) / 2; y = m.wy + (m.wh - hh) / 2;
    }
    SetWindowPos(w->hwnd, HWND_NOTOPMOST, x, y, ww, hh, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
}

void uw_window_minimize(UwWindow *w) { ShowWindow(w->hwnd, SW_MINIMIZE); }
void uw_window_toggle_maximize(UwWindow *w) { ShowWindow(w->hwnd, IsZoomed(w->hwnd) ? SW_RESTORE : SW_MAXIMIZE); }
void uw_window_close(UwWindow *w) { PostMessageW(w->hwnd, WM_CLOSE, 0, 0); }

void uw_window_set_ime_pos(UwWindow *w, f32 x, f32 y, f32 line_h) {
    w->ime_x = x;
    w->ime_y = y;
    w->ime_h = line_h;
    HIMC imc = ImmGetContext(w->hwnd);
    if (imc) {
        COMPOSITIONFORM cf = { CFS_POINT, { (LONG)x, (LONG)y }, { 0 } };
        ImmSetCompositionWindow(imc, &cf);
        ImmReleaseContext(w->hwnd, imc);
    }
}

void uw_window_capture_mouse(UwWindow *w, bool capture) {
    if (capture) SetCapture(w->hwnd); else if (GetCapture() == w->hwnd) ReleaseCapture();
}

bool uw_key_down(int vk) { return (GetKeyState(vk) & 0x8000) != 0; }

void uw_window_set_redraw_cb(UwWindow *w, void (*fn)(void *), void *user) {
    w->redraw = fn;
    w->redraw_user = user;
}

void uw_window_get_mouse(UwWindow *w, f32 *x, f32 *y) {
    POINT p;
    GetCursorPos(&p);
    ScreenToClient(w->hwnd, &p);
    *x = (f32)p.x;
    *y = (f32)p.y;
}

char *uw_clipboard_get(void) {
    char *out = NULL;
    if (!OpenClipboard(NULL)) return NULL;
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    if (h) {
        const wchar_t *w = (const wchar_t *)GlobalLock(h);
        if (w) { out = uw_wide_to_utf8(w); GlobalUnlock(h); }
    }
    CloseClipboard();
    return out;
}

char **uw_clipboard_files(void) {
    if (!IsClipboardFormatAvailable(CF_HDROP) || !OpenClipboard(NULL)) return NULL;
    char **out = NULL;
    HDROP h = (HDROP)GetClipboardData(CF_HDROP);
    if (h) {
        UINT n = DragQueryFileW(h, 0xFFFFFFFF, NULL, 0);
        for (UINT i = 0; i < n && i < 64; i++) {
            wchar_t buf[MAX_PATH * 2];
            if (DragQueryFileW(h, i, buf, (UINT)UW_ARRAY_COUNT(buf))) uw_vec_push(out, uw_wide_to_utf8(buf));
        }
    }
    CloseClipboard();
    return out;
}

/* CF_DIB / CF_DIBV5: 24 or 32 bit, bottom-up or top-down */
bool uw_clipboard_image(u8 **rgba, int *w, int *h) {
    UINT fmt = IsClipboardFormatAvailable(CF_DIBV5) ? CF_DIBV5 : IsClipboardFormatAvailable(CF_DIB) ? CF_DIB : 0;
    if (!fmt || !OpenClipboard(NULL)) return false;
    bool ok = false;
    HANDLE hd = GetClipboardData(fmt);
    const BITMAPINFOHEADER *bi = hd ? (const BITMAPINFOHEADER *)GlobalLock(hd) : NULL;
    if (bi) {
        SIZE_T total = GlobalSize(hd);
        int W = bi->biWidth, H = bi->biHeight < 0 ? -bi->biHeight : bi->biHeight, bpp = bi->biBitCount;
        bool bottom_up = bi->biHeight > 0;
        size_t off = bi->biSize;
        if (bi->biCompression == BI_BITFIELDS && bi->biSize == sizeof(BITMAPINFOHEADER)) off += 12;
        if (bpp <= 8) off += (size_t)(bi->biClrUsed ? bi->biClrUsed : (1u << bpp)) * 4;
        size_t stride = ((size_t)W * bpp + 31) / 32 * 4;
        if (W > 0 && H > 0 && W <= 16384 && H <= 16384 && (bpp == 24 || bpp == 32) && off + stride * H <= total &&
            (bi->biCompression == BI_RGB || bi->biCompression == BI_BITFIELDS)) {
            const u8 *src = (const u8 *)bi + off;
            u8 *px = (u8 *)uw_alloc((size_t)W * H * 4);
            bool any_alpha = false;
            for (int y = 0; y < H; y++) {
                const u8 *row = src + stride * (size_t)(bottom_up ? H - 1 - y : y);
                u8 *d = px + (size_t)y * W * 4;
                for (int x = 0; x < W; x++) {
                    const u8 *s = row + (size_t)x * (bpp / 8);
                    d[x * 4 + 0] = s[2]; d[x * 4 + 1] = s[1]; d[x * 4 + 2] = s[0];
                    d[x * 4 + 3] = bpp == 32 ? s[3] : 255;
                    if (bpp == 32 && s[3]) any_alpha = true;
                }
            }
            if (bpp == 32 && !any_alpha) for (size_t i = 0; i < (size_t)W * H; i++) px[i * 4 + 3] = 255;   /* alpha unused: opaque */
            *rgba = px; *w = W; *h = H;
            ok = true;
        }
        GlobalUnlock(hd);
    }
    CloseClipboard();
    return ok;
}

void uw_clipboard_set(const char *utf8) {
    wchar_t *w = uw_utf8_to_wide(utf8);
    size_t n = (wcslen(w) + 1) * sizeof(wchar_t);
    if (OpenClipboard(NULL)) {
        EmptyClipboard();
        HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, n);
        if (g) {
            memcpy(GlobalLock(g), w, n);
            GlobalUnlock(g);
            SetClipboardData(CF_UNICODETEXT, g);
        }
        CloseClipboard();
    }
    uw_free(w);
}

/* ---- monitors ------------------------------------------------------------------- */
typedef struct MonCtx { UwMonitor *out; int max, n; } MonCtx;

static void fill_monitor(HMONITOR hm, UwMonitor *m) {
    memset(m, 0, sizeof *m);
    MONITORINFOEXW mi = { 0 };
    mi.cbSize = sizeof mi;
    if (!GetMonitorInfoW(hm, (MONITORINFO *)&mi)) return;
    char *name = uw_wide_to_utf8(mi.szDevice);
    snprintf(m->name, sizeof m->name, "%s", name);
    uw_free(name);
    m->x = mi.rcMonitor.left; m->y = mi.rcMonitor.top;
    m->w = mi.rcMonitor.right - mi.rcMonitor.left; m->h = mi.rcMonitor.bottom - mi.rcMonitor.top;
    m->wx = mi.rcWork.left; m->wy = mi.rcWork.top;
    m->ww = mi.rcWork.right - mi.rcWork.left; m->wh = mi.rcWork.bottom - mi.rcWork.top;
    m->primary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
    UINT dx = 96, dy = 96;
    GetDpiForMonitor(hm, MDT_EFFECTIVE_DPI, &dx, &dy);
    m->dpi_scale = (f32)dx / 96.0f;
    DEVMODEW dm = { 0 };
    dm.dmSize = sizeof dm;
    if (EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm)) m->refresh = (int)dm.dmDisplayFrequency;
}

static BOOL CALLBACK mon_cb(HMONITOR hm, HDC dc, LPRECT r, LPARAM lp) {
    UW_UNUSED(dc); UW_UNUSED(r);
    MonCtx *c = (MonCtx *)lp;
    if (c->n >= c->max) return FALSE;
    UwMonitor m;
    fill_monitor(hm, &m);
    if (m.w > 0) c->out[c->n++] = m;
    return TRUE;
}

int uw_monitors(UwMonitor *out, int max) {
    MonCtx c = { out, max, 0 };
    EnumDisplayMonitors(NULL, NULL, mon_cb, (LPARAM)&c);
    return c.n;
}

int uw_monitor_pick_ultrawide(const UwMonitor *m, int n) {
    for (int i = 0; i < n; i++) if (m[i].w == 7680 && m[i].h == 1080) return i;
    int best = -1;
    f32 best_ar = 3.0f;
    for (int i = 0; i < n; i++) {
        f32 ar = (f32)m[i].w / (f32)UW_MAX(m[i].h, 1);
        if (ar >= best_ar) { best_ar = ar; best = i; }
    }
    return best;
}
