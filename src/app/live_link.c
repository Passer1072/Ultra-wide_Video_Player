#include "live_link.h"
#include "editor.h"
#include "editor_ui.h"
#include "settings.h"
#include "venue_adjust.h"
#include "../base/thread.h"
#include "../project/package.h"
#include "../project/project_json.h"
#include "../ui/ui.h"
#include "yyjson.h"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <bcrypt.h>

#define BEACON_PORT (LIVE_LINK_PORT + 1)
#define PROTO 2          /* 2: the state carries the true corners and the corner correction */
#define GEO_N 18
#define MAX_MSG (64u << 20)
#define CHUNK (256u << 10)

enum { M_HELLO = 1, M_WELCOME, M_DENY, M_PKG_BEGIN, M_PKG_DATA, M_PKG_END, M_PROJECT, M_STATE, M_BYE };

typedef struct Msg {
    u32   type;
    char *data;          /* uw_alloc; for a file job: the path */
    u32   len;
    bool  file;          /* send this file as PKG_BEGIN / DATA / END */
} Msg;

typedef struct LinkState {
    bool playing, adjust, pattern;
    f64  t;
    int  geo[GEO_N];     /* canvas w, h, split 0, split 1, safe margin, side area width, corner 0, corner 1, corner lock,
                            correction: on, eye distance, eye height, strength x2, range in x2, range out x2 (reals x 1000) */
} LinkState;

static struct {
    bool   wsa, host, host_wanted, dialog;
    SOCKET listen_s, s, beacon_s, find_s;
    UwThread *accept_th, *read_th, *write_th;
    volatile i32 quit, alive, connected_net;
    UwMutex mu;
    UwCond  cv;
    Msg    *out, *in;                 /* vecs, under mu */
    volatile i64 sent, send_total, got, got_total;
    /* main thread */
    bool   connected, welcomed, have_project, info;
    char   peer[64], peer_name[64], code[8], status[200];
    char   ip_in[64], code_in[16];
    LinkState last;
    f64    last_state_t, last_check_t, last_beacon_t, connect_t;
    u32    content_hash, asset_hash;
    bool   want_full;
    int    session;
    struct { char ip[48], name[64]; f64 seen; } found[8];
    int    nfound;
} L = { .listen_s = INVALID_SOCKET, .s = INVALID_SOCKET, .beacon_s = INVALID_SOCKET, .find_s = INVALID_SOCKET };

/* ---- sockets -------------------------------------------------------------------------------------------------------- */
static bool wsa_up(void) {
    if (L.wsa) return true;
    WSADATA w;
    L.wsa = WSAStartup(MAKEWORD(2, 2), &w) == 0;
    return L.wsa;
}

static bool send_all(SOCKET s, const void *p, size_t n) {
    const char *c = (const char *)p;
    while (n) {
        int k = send(s, c, (int)UW_MIN(n, (size_t)1 << 20), 0);
        if (k <= 0) return false;
        c += k;
        n -= (size_t)k;
    }
    return true;
}

static bool recv_all(SOCKET s, void *p, size_t n) {
    char *c = (char *)p;
    while (n) {
        int k = recv(s, c, (int)UW_MIN(n, (size_t)1 << 20), 0);
        if (k <= 0) return false;
        c += k;
        n -= (size_t)k;
    }
    return true;
}

static bool send_frame(SOCKET s, u32 type, const void *data, u32 len) {
    u32 h[2] = { len, type };
    return send_all(s, h, sizeof h) && (!len || send_all(s, data, len));
}

static char *live_dir(void) {
    char *base = uw_localappdata_dir();
    char *d = uw_path_join(base, "live");
    uw_mkdirs(d);
    uw_free(base);
    return d;
}

static void push_in(u32 type, char *data, u32 len) {
    Msg m = { type, data, len, false };
    uw_mutex_lock(&L.mu);
    uw_vec_push(L.in, m);
    uw_mutex_unlock(&L.mu);
    ui_request_redraw();
}

static void queue(u32 type, const void *data, u32 len) {
    if (L.s == INVALID_SOCKET) return;
    Msg m = { type, NULL, len, false };
    if (len) { m.data = (char *)uw_alloc(len + 1); memcpy(m.data, data, len); m.data[len] = 0; }
    uw_mutex_lock(&L.mu);
    uw_vec_push(L.out, m);
    uw_cond_signal(&L.cv);
    uw_mutex_unlock(&L.mu);
}

static void queue_file(const char *path) {
    Msg m = { M_PKG_BEGIN, uw_strdup(path), 0, true };
    uw_mutex_lock(&L.mu);
    uw_vec_push(L.out, m);
    uw_cond_signal(&L.cv);
    uw_mutex_unlock(&L.mu);
}

static int write_main(void *u) {
    UW_UNUSED(u);
    SOCKET s = L.s;
    char *buf = (char *)uw_alloc(CHUNK);
    for (;;) {
        uw_mutex_lock(&L.mu);
        while (!uw_vec_len(L.out) && !L.quit && L.alive) uw_cond_wait_ms(&L.cv, &L.mu, 200);
        if (L.quit || !L.alive) { uw_mutex_unlock(&L.mu); break; }
        Msg m = L.out[0];
        uw_vec_remove(L.out, 0);
        uw_mutex_unlock(&L.mu);
        bool ok = true;
        if (m.file) {
            wchar_t *wp = uw_utf8_to_wide(m.data);
            HANDLE f = CreateFileW(wp, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
            uw_free(wp);
            LARGE_INTEGER sz = { 0 };
            if (f == INVALID_HANDLE_VALUE || !GetFileSizeEx(f, &sz)) ok = false;
            else {
                i64 total = sz.QuadPart;
                uw_atomic_store64(&L.send_total, total);
                uw_atomic_store64(&L.sent, 0);
                ok = send_frame(s, M_PKG_BEGIN, &total, sizeof total);
                DWORD n = 0;
                i64 done = 0;
                while (ok && !L.quit && ReadFile(f, buf, CHUNK, &n, NULL) && n > 0) {
                    ok = send_frame(s, M_PKG_DATA, buf, n);
                    done += n;
                    uw_atomic_store64(&L.sent, done);
                    if ((done & ((8 << 20) - 1)) < (i64)n) ui_request_redraw();
                }
                if (ok) ok = send_frame(s, M_PKG_END, NULL, 0);
                uw_atomic_store64(&L.send_total, 0);
                ui_request_redraw();
            }
            if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
        } else ok = send_frame(s, m.type, m.data, m.len);
        uw_free(m.data);
        if (!ok) break;
    }
    uw_free(buf);
    return 0;
}

static int read_main(void *u) {
    UW_UNUSED(u);
    SOCKET s = L.s;
    HANDLE f = INVALID_HANDLE_VALUE;
    char part[520] = "";
    char *buf = (char *)uw_alloc(CHUNK + 16);
    for (;;) {
        u32 h[2];
        if (!recv_all(s, h, sizeof h)) break;
        u32 len = h[0], type = h[1];
        if (len > MAX_MSG) break;
        if (type == M_PKG_BEGIN) {
            i64 total = 0;
            if (len != sizeof total || !recv_all(s, &total, sizeof total)) break;
            char *d = live_dir();
            snprintf(part, sizeof part, "%s\\incoming.part", d);
            uw_free(d);
            wchar_t *wp = uw_utf8_to_wide(part);
            if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
            f = CreateFileW(wp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
            uw_free(wp);
            uw_atomic_store64(&L.got_total, total);
            uw_atomic_store64(&L.got, 0);
            ui_request_redraw();
        } else if (type == M_PKG_DATA) {
            if (len > CHUNK || !recv_all(s, buf, len)) break;
            DWORD w = 0;
            if (f != INVALID_HANDLE_VALUE) WriteFile(f, buf, len, &w, NULL);
            i64 g = uw_atomic_load64(&L.got) + len;
            uw_atomic_store64(&L.got, g);
            if ((g & ((8 << 20) - 1)) < (i64)len) ui_request_redraw();
        } else if (type == M_PKG_END) {
            bool ok = f != INVALID_HANDLE_VALUE;
            if (ok) CloseHandle(f);
            f = INVALID_HANDLE_VALUE;
            uw_atomic_store64(&L.got_total, 0);
            push_in(M_PKG_END, ok ? uw_strdup(part) : NULL, 0);
        } else {
            char *data = (char *)uw_alloc(len + 1);
            if (len && !recv_all(s, data, len)) { uw_free(data); break; }
            data[len] = 0;
            push_in(type, data, len);
        }
    }
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    uw_free(buf);
    uw_atomic_store32(&L.alive, 0);
    uw_mutex_lock(&L.mu);
    uw_cond_broadcast(&L.cv);
    uw_mutex_unlock(&L.mu);
    ui_request_redraw();
    return 0;
}

static void start_io(SOCKET s) {
    BOOL nd = TRUE;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char *)&nd, sizeof nd);
    int big = 4 << 20;
    setsockopt(s, SOL_SOCKET, SO_SNDBUF, (const char *)&big, sizeof big);
    setsockopt(s, SOL_SOCKET, SO_RCVBUF, (const char *)&big, sizeof big);
    L.s = s;
    uw_atomic_store32(&L.alive, 1);
    L.read_th = uw_thread_start("uw-live-read", read_main, NULL);
    L.write_th = uw_thread_start("uw-live-write", write_main, NULL);
}

static void drop_connection(void) {
    if (L.s != INVALID_SOCKET) { shutdown(L.s, SD_BOTH); closesocket(L.s); }
    uw_atomic_store32(&L.alive, 0);
    uw_mutex_lock(&L.mu);
    uw_cond_broadcast(&L.cv);
    uw_mutex_unlock(&L.mu);
    if (L.read_th) { uw_thread_join(L.read_th); L.read_th = NULL; }
    if (L.write_th) { uw_thread_join(L.write_th); L.write_th = NULL; }
    L.s = INVALID_SOCKET;
    uw_mutex_lock(&L.mu);
    for (size_t i = 0; i < uw_vec_len(L.out); i++) uw_free(L.out[i].data);
    for (size_t i = 0; i < uw_vec_len(L.in); i++) uw_free(L.in[i].data);
    uw_vec_clear(L.out);
    uw_vec_clear(L.in);
    uw_mutex_unlock(&L.mu);
    L.connected = L.welcomed = false;
    uw_atomic_store32(&L.connected_net, 0);
    uw_atomic_store64(&L.send_total, 0);
    uw_atomic_store64(&L.got_total, 0);
}

/* preview end: one editing end at a time */
static int accept_main(void *u) {
    UW_UNUSED(u);
    while (!L.quit) {
        fd_set rs;
        FD_ZERO(&rs);
        FD_SET(L.listen_s, &rs);
        struct timeval tv = { 0, 250000 };
        if (select(0, &rs, NULL, NULL, &tv) <= 0) continue;
        struct sockaddr_in from;
        int fl = sizeof from;
        SOCKET c = accept(L.listen_s, (struct sockaddr *)&from, &fl);
        if (c == INVALID_SOCKET) continue;
        if (uw_atomic_load32(&L.connected_net)) {         /* busy */
            static const char busy[] = "预览端已经连接了另一台编辑端";
            send_frame(c, M_DENY, busy, (u32)sizeof busy - 1);
            shutdown(c, SD_SEND);
            closesocket(c);
            continue;
        }
        char ip[48] = "";
        inet_ntop(AF_INET, &from.sin_addr, ip, sizeof ip);
        uw_atomic_store32(&L.connected_net, 1);
        push_in(0, uw_strdup(ip), (u32)c);                /* type 0: a new socket, handled on the main thread */
    }
    return 0;
}

static void make_code(void) {
    u32 r = 0;
    if (BCryptGenRandom(NULL, (PUCHAR)&r, sizeof r, BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) r = (u32)(uw_time_now() * 1e6) ^ GetTickCount();
    snprintf(L.code, sizeof L.code, "%06u", r % 1000000u);
    const char *fixed = getenv("UW_LIVE_CODE");          /* tests */
    if (fixed && strlen(fixed) == 6) snprintf(L.code, sizeof L.code, "%s", fixed);
}

static int local_ips(char out[4][48]) {
    int n = 0;
    char host[256];
    if (!wsa_up() || gethostname(host, sizeof host) != 0) return 0;
    struct addrinfo hints = { 0 }, *res = NULL;
    hints.ai_family = AF_INET;
    if (getaddrinfo(host, NULL, &hints, &res) != 0) return 0;
    for (struct addrinfo *a = res; a && n < 4; a = a->ai_next) {
        struct sockaddr_in *sa = (struct sockaddr_in *)a->ai_addr;
        char ip[48];
        inet_ntop(AF_INET, &sa->sin_addr, ip, sizeof ip);
        if (!strncmp(ip, "127.", 4) || !strncmp(ip, "169.254.", 8)) continue;
        snprintf(out[n++], 48, "%s", ip);
    }
    freeaddrinfo(res);
    return n;
}

void live_link_request_host(void) { L.host_wanted = true; }
bool live_link_host_requested(void) { return L.host_wanted; }
bool live_link_is_host(void) { return L.host; }
bool live_link_connected(void) { return L.connected && L.welcomed; }
bool live_link_wants_frame(void) { return L.host || L.s != INVALID_SOCKET; }

bool live_link_host_start(void) {
    L.host_wanted = false;
    if (L.host) return true;
    if (!wsa_up()) return false;
    live_link_disconnect();
    L.listen_s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    struct sockaddr_in a = { 0 };
    a.sin_family = AF_INET;
    a.sin_port = htons(LIVE_LINK_PORT);
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    if (L.listen_s == INVALID_SOCKET || bind(L.listen_s, (struct sockaddr *)&a, sizeof a) != 0 || listen(L.listen_s, 2) != 0) {
        UW_LOGE("live link: cannot listen on port %d (%d)", LIVE_LINK_PORT, WSAGetLastError());
        if (L.listen_s != INVALID_SOCKET) closesocket(L.listen_s);
        L.listen_s = INVALID_SOCKET;
        ui_toast(UI_TOAST_ERROR, "无法启动预览端：端口 %d 被占用（是否已经开着一个预览端？）", LIVE_LINK_PORT);
        return false;
    }
    L.beacon_s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    BOOL bc = TRUE;
    if (L.beacon_s != INVALID_SOCKET) setsockopt(L.beacon_s, SOL_SOCKET, SO_BROADCAST, (const char *)&bc, sizeof bc);
    make_code();
    L.quit = 0;
    L.host = true;
    L.info = true;
    L.have_project = false;
    L.accept_th = uw_thread_start("uw-live-accept", accept_main, NULL);
    /* yesterday's sessions */
    char *d = live_dir();
    wchar_t *pat = uw_utf8_to_wide(ui_fmt("%s\\session_*.uwv", d));
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            char *nm = uw_wide_to_utf8(fd.cFileName);
            wchar_t *fp = uw_utf8_to_wide(ui_fmt("%s\\%s", d, nm));
            DeleteFileW(fp);
            uw_free(fp);
            uw_free(nm);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    uw_free(pat);
    uw_free(d);
    venue_adjust_present(false);
    UW_LOGI("live link: preview end listening on port %d", LIVE_LINK_PORT);
    return true;
}

void live_link_disconnect(void) {
    if (L.s != INVALID_SOCKET) send_frame(L.s, M_BYE, NULL, 0);
    drop_connection();
    snprintf(L.status, sizeof L.status, "未连接");
}

void live_link_shutdown(void) {
    uw_atomic_store32(&L.quit, 1);
    drop_connection();
    if (L.listen_s != INVALID_SOCKET) { closesocket(L.listen_s); L.listen_s = INVALID_SOCKET; }
    if (L.accept_th) { uw_thread_join(L.accept_th); L.accept_th = NULL; }
    if (L.beacon_s != INVALID_SOCKET) { closesocket(L.beacon_s); L.beacon_s = INVALID_SOCKET; }
    if (L.find_s != INVALID_SOCKET) { closesocket(L.find_s); L.find_s = INVALID_SOCKET; }
    L.host = false;
}

/* ---- editing end: connect ------------------------------------------------------------------------------------------- */
static bool connect_to(const char *ip, const char *code) {
    if (!wsa_up()) return false;
    live_link_disconnect();
    struct sockaddr_in a = { 0 };
    a.sin_family = AF_INET;
    a.sin_port = htons(LIVE_LINK_PORT);
    if (inet_pton(AF_INET, ip, &a.sin_addr) != 1) { snprintf(L.status, sizeof L.status, "地址格式不对，应为 192.168.1.20 这样的 IP 地址"); return false; }
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);
    connect(s, (struct sockaddr *)&a, sizeof a);
    fd_set ws, es;
    FD_ZERO(&ws); FD_SET(s, &ws);
    FD_ZERO(&es); FD_SET(s, &es);
    struct timeval tv = { 2, 500000 };
    bool ok = select(0, NULL, &ws, &es, &tv) > 0 && FD_ISSET(s, &ws);
    nb = 0;
    ioctlsocket(s, FIONBIO, &nb);
    if (!ok) {
        closesocket(s);
        snprintf(L.status, sizeof L.status, "连接不上 %s：请确认展示机已进入预览端模式、两台电脑在同一个局域网，并且展示机的防火墙允许 UltraWall 联网", ip);
        return false;
    }
    start_io(s);
    L.connected = true;
    L.welcomed = false;
    L.connect_t = uw_time_now();
    snprintf(L.peer, sizeof L.peer, "%s", ip);
    char host[128] = "编辑端";
    DWORD hn = sizeof host;
    wchar_t wh[128];
    DWORD wn = 128;
    if (GetComputerNameW(wh, &wn)) { char *u8 = uw_wide_to_utf8(wh); snprintf(host, sizeof host, "%s", u8); uw_free(u8); }
    UW_UNUSED(hn);
    char hello[300];
    int n = snprintf(hello, sizeof hello, "{\"proto\":%d,\"code\":\"%s\",\"name\":\"%s\"}", PROTO, code, host);
    queue(M_HELLO, hello, (u32)n);
    snprintf(L.status, sizeof L.status, "正在连接 %s …", ip);
    return true;
}

bool live_link_connect(const char *ip, const char *code) { return connect_to(ip, code); }

/* ---- state ------------------------------------------------------------------------------------------------------------ */
static void geo_get(const UwProject *p, int g[GEO_N]) {
    g[0] = p->canvas_w; g[1] = p->canvas_h; g[2] = p->split[0]; g[3] = p->split[1];
    g[4] = p->safe_margin; g[5] = p->bar_width;
    g[6] = p->corner[0]; g[7] = p->corner[1]; g[8] = p->corner_lock;
    g[9] = p->warp.on;
    g[10] = (int)lroundf(p->warp.eye_dist * 1000.0f);
    g[11] = (int)lroundf(p->warp.eye_y * 1000.0f);
    for (int i = 0; i < 2; i++) {
        g[12 + i] = (int)lroundf(p->warp.strength[i] * 1000.0f);
        g[14 + i] = (int)lroundf(p->warp.range_in[i]);
        g[16 + i] = (int)lroundf(p->warp.range_out[i]);
    }
}

static LinkState gather(void) {
    const UwProject *p = E->proj;
    LinkState s = { 0 };
    s.playing = editor_playing();
    s.t = editor_time();
    s.adjust = venue_adjust_active();
    s.pattern = venue_adjust_pattern();
    geo_get(p, s.geo);
    return s;
}

static void send_state(const LinkState *s) {
    char b[640];
    int n = snprintf(b, sizeof b, "{\"playing\":%s,\"t\":%.3f,\"adjust\":%s,\"pattern\":%s,\"geo\":[", s->playing ? "true" : "false", s->t,
                     s->adjust ? "true" : "false", s->pattern ? "true" : "false");
    for (int i = 0; i < GEO_N; i++) n += snprintf(b + n, sizeof b - (size_t)n, "%s%d", i ? "," : "", s->geo[i]);
    n += snprintf(b + n, sizeof b - (size_t)n, "]}");
    queue(M_STATE, b, (u32)n);
}

static void set_geo(const int g[GEO_N]) {
    UwProject *p = E->proj;
    if (g[0] < 640 || g[1] < 240) return;
    p->corner[0] = UW_CLAMP(g[6], 0, g[0]);
    p->corner[1] = UW_CLAMP(g[7], 0, g[0]);
    p->corner_lock = g[8] != 0;
    if (g[10] > 0) {
        p->warp.on = g[9] != 0;
        p->warp.eye_dist = g[10] / 1000.0f;
        p->warp.eye_y = g[11] / 1000.0f;
        for (int i = 0; i < 2; i++) {
            p->warp.strength[i] = g[12 + i] / 1000.0f;
            p->warp.range_in[i] = (f32)g[14 + i];
            p->warp.range_out[i] = (f32)g[16 + i];
        }
    }
    p->canvas_w = UW_CLAMP(g[0], 640, 32768);
    p->canvas_h = UW_CLAMP(g[1], 240, 8192);
    p->split[0] = UW_CLAMP(g[2], 0, p->canvas_w);
    p->split[1] = UW_CLAMP(g[3], p->split[0], p->canvas_w);
    p->safe_margin = UW_CLAMP(g[4], 0, p->canvas_h / 3);
    p->bar_width = UW_MAX(g[5], 0);
}

static void apply_state(const char *json, size_t len) {
    yyjson_doc *d = yyjson_read(json, len, 0);
    if (!d) return;
    yyjson_val *r = yyjson_doc_get_root(d), *geo = yyjson_obj_get(r, "geo");
    LinkState s = gather();
    bool playing = yyjson_get_bool(yyjson_obj_get(r, "playing")), pattern = yyjson_get_bool(yyjson_obj_get(r, "pattern"));
    f64 t = yyjson_get_num(yyjson_obj_get(r, "t"));
    int g[GEO_N];
    bool have_geo = yyjson_arr_size(geo) == GEO_N;
    for (int i = 0; i < GEO_N && have_geo; i++) g[i] = (int)yyjson_get_int(yyjson_arr_get(geo, (size_t)i));
    if (L.host) {
        bool adjust = yyjson_get_bool(yyjson_obj_get(r, "adjust"));
        venue_adjust_present(adjust);
        venue_adjust_set_pattern(adjust && pattern);
        if (have_geo && L.have_project) set_geo(g);
        if (L.have_project) {
            if (s.playing != playing) editor_toggle_play();
            f64 drift = fabs(editor_time() - t);
            if (drift > (playing ? 0.35 : 0.02)) editor_seek(t);
        }
    } else {
        /* from the preview end: what its adjustment page changed */
        if (venue_adjust_active()) {
            if (have_geo) set_geo(g);
            venue_adjust_set_pattern(pattern);
        }
        if (s.playing != playing) editor_toggle_play();
    }
    yyjson_doc_free(d);
    L.last = gather();
    ui_request_redraw();
}

/* the project without the venue geometry (that part travels in the state, both ways) */
static u32 project_content_hash(void) {
    UwProject *p = E->proj;
    int keep[6] = { p->canvas_w, p->canvas_h, p->split[0], p->split[1], p->safe_margin, p->bar_width };
    int kc[2] = { p->corner[0], p->corner[1] };
    bool kl = p->corner_lock;
    UwWarp kw = p->warp;
    p->canvas_w = 7680; p->canvas_h = 1080; p->split[0] = 1920; p->split[1] = 5760; p->safe_margin = 0; p->bar_width = 0;
    p->corner[0] = p->corner[1] = 0;
    p->corner_lock = false;
    project_defaults_warp(&p->warp);
    int ksc = p->scene_cur;                      /* which scene is being edited is not a change of the project */
    if (project_scene_count(p)) project_scene_activate(p, 0);
    char *js = project_to_json(p, true);
    if (project_scene_count(p)) project_scene_activate(p, ksc);
    p->canvas_w = keep[0]; p->canvas_h = keep[1]; p->split[0] = keep[2]; p->split[1] = keep[3]; p->safe_margin = keep[4]; p->bar_width = keep[5];
    p->corner[0] = kc[0]; p->corner[1] = kc[1];
    p->corner_lock = kl;
    p->warp = kw;
    u32 h = js ? uw_hash_str(js) : 0;
    free(js);
    return h;
}

static u32 project_asset_hash(void) {
    const UwProject *p = E->proj;
    u32 h = 2166136261u;
    for (size_t i = 0; i < uw_vec_len(p->assets); i++) {
        const UwAsset *a = &p->assets[i];
        if (a->type == UW_ASSET_SCRIPT) continue;       /* scripts are text inside the project */
        h = uw_hash_bytes(a->id, strlen(a->id), h);
        if (a->src_path) h = uw_hash_bytes(a->src_path, strlen(a->src_path), h);
    }
    return h;
}

/* everything: the project as one package with its media */
static void send_full(void) {
    char *d = live_dir();
    char path[520], err[300] = "";
    snprintf(path, sizeof path, "%s\\outgoing.uwv", d);
    uw_free(d);
    UwProject *cp = project_clone(E->proj);
    snprintf(L.status, sizeof L.status, "正在打包项目…");
    bool ok = cp && package_save(path, cp, (UwPackage *)E->package, true, NULL, NULL, err, sizeof err);
    if (cp) project_free(cp);
    if (!ok) { snprintf(L.status, sizeof L.status, "打包项目失败：%s", err); ui_toast(UI_TOAST_ERROR, "联调预览：打包项目失败 %s", err); return; }
    queue_file(path);
    L.content_hash = project_content_hash();
    L.asset_hash = project_asset_hash();
    L.last = gather();
    send_state(&L.last);
    L.want_full = false;
}

static void host_load_package(const char *part) {
    char *d = live_dir();
    char path[520];
    snprintf(path, sizeof path, "%s\\session_%d.uwv", d, ++L.session);
    uw_free(d);
    wchar_t *a = uw_utf8_to_wide(part), *b = uw_utf8_to_wide(path);
    bool ok = MoveFileExW(a, b, MOVEFILE_REPLACE_EXISTING) != 0;
    uw_free(a);
    uw_free(b);
    f64 t = editor_time();
    if (ok && editor_open(path)) {
        L.have_project = true;
        L.info = false;
        E->dirty = false;
        editor_seek(t);
        venue_adjust_present(L.last.adjust);
        snprintf(L.status, sizeof L.status, "已同步项目");
    } else snprintf(L.status, sizeof L.status, "接收项目失败");
}

static void host_load_json(const char *json, size_t len) {
    if (!L.have_project) return;
    char err[300] = "";
    UwProject *p = project_from_json(json, len, err, sizeof err);
    if (!p) { UW_LOGW("live link: bad project update: %s", err); return; }
    int g[GEO_N];
    geo_get(E->proj, g);
    /* blobs and sizes come from the package this end already has */
    for (size_t i = 0; i < uw_vec_len(p->assets); i++) {
        UwAsset *na = &p->assets[i];
        const UwAsset *oa = project_find_asset(E->proj, na->id);
        if (!oa || !oa->blob) continue;
        uw_free(na->blob);
        na->blob = uw_strdup(oa->blob);
        na->size = oa->size;
        na->crc = oa->crc;
    }
    editor_replace_project(p, true);
    set_geo(g);                       /* the geometry being tried stays (it arrives with the state) */
    E->dirty = false;
}

static void handle(Msg *m) {
    switch (m->type) {
    case 0: {                         /* preview end: a socket was accepted */
        if (L.s != INVALID_SOCKET) drop_connection();
        uw_atomic_store32(&L.connected_net, 1);
        start_io((SOCKET)m->len);
        L.connected = true;
        L.welcomed = false;
        L.connect_t = uw_time_now();
        snprintf(L.peer, sizeof L.peer, "%s", m->data ? m->data : "");
        break;
    }
    case M_HELLO: {
        if (!L.host) break;
        yyjson_doc *d = yyjson_read(m->data, m->len, 0);
        yyjson_val *r = d ? yyjson_doc_get_root(d) : NULL;
        const char *code = yyjson_get_str(yyjson_obj_get(r, "code")), *name = yyjson_get_str(yyjson_obj_get(r, "name"));
        int proto = (int)yyjson_get_int(yyjson_obj_get(r, "proto"));
        const char *deny = proto != PROTO ? "两端的软件版本不一致，请升级到同一个版本" : (!code || strcmp(code, L.code)) ? "配对码不对" : NULL;
        if (deny) {
            send_frame(L.s, M_DENY, deny, (u32)strlen(deny));
            UW_LOGW("live link: refused %s (%s)", L.peer, deny);
            if (d) yyjson_doc_free(d);
            drop_connection();
            return;
        }
        snprintf(L.peer_name, sizeof L.peer_name, "%s", name ? name : "编辑端");
        if (d) yyjson_doc_free(d);
        L.welcomed = true;
        wchar_t wh[128];
        DWORD wn = 128;
        char host[128] = "展示机";
        if (GetComputerNameW(wh, &wn)) { char *u8 = uw_wide_to_utf8(wh); snprintf(host, sizeof host, "%s", u8); uw_free(u8); }
        char w[200];
        int n = snprintf(w, sizeof w, "{\"name\":\"%s\"}", host);
        queue(M_WELCOME, w, (u32)n);
        snprintf(L.status, sizeof L.status, "已连接编辑端 %s，正在接收项目…", L.peer_name);
        UW_LOGI("live link: editing end %s (%s) connected", L.peer_name, L.peer);
        break;
    }
    case M_WELCOME: {
        if (L.host) break;
        yyjson_doc *d = yyjson_read(m->data, m->len, 0);
        const char *name = d ? yyjson_get_str(yyjson_obj_get(yyjson_doc_get_root(d), "name")) : NULL;
        snprintf(L.peer_name, sizeof L.peer_name, "%s", name ? name : "展示机");
        if (d) yyjson_doc_free(d);
        L.welcomed = true;
        L.want_full = true;
        snprintf(g_settings.live_peer, sizeof g_settings.live_peer, "%s", L.peer);
        settings_save();
        ui_toast(UI_TOAST_SUCCESS, "已连接预览端 %s，正在同步项目", L.peer_name);
        UW_LOGI("live link: connected to preview end %s (%s)", L.peer_name, L.peer);
        break;
    }
    case M_DENY:
        snprintf(L.status, sizeof L.status, "预览端拒绝了连接：%s", m->data ? m->data : "");
        ui_toast(UI_TOAST_ERROR, "联调预览：%s", m->data ? m->data : "连接被拒绝");
        drop_connection();
        return;
    case M_PKG_END:
        if (L.host && m->data) host_load_package(m->data);
        break;
    case M_PROJECT:
        if (L.host) host_load_json(m->data, m->len);
        break;
    case M_STATE:
        if (L.welcomed) apply_state(m->data, m->len);
        break;
    case M_BYE:
        drop_connection();
        return;
    default: break;
    }
}

static bool state_differs(const LinkState *a, const LinkState *b) {
    return a->playing != b->playing || a->adjust != b->adjust || a->pattern != b->pattern || memcmp(a->geo, b->geo, sizeof a->geo);
}

void live_link_update(f64 now) {
    if (!L.host && L.s == INVALID_SOCKET && !L.dialog) return;
    now = uw_time_now();             /* the caller's clock may be a scripted one (offscreen tests); timeouts need the real one */
    /* messages from the network threads */
    for (;;) {
        uw_mutex_lock(&L.mu);
        if (!uw_vec_len(L.in)) { uw_mutex_unlock(&L.mu); break; }
        Msg m = L.in[0];
        uw_vec_remove(L.in, 0);
        uw_mutex_unlock(&L.mu);
        handle(&m);
        uw_free(m.data);
    }
    /* the connection ended */
    if (L.connected && !uw_atomic_load32(&L.alive)) {
        bool was = L.welcomed;
        drop_connection();
        if (L.host) { snprintf(L.status, sizeof L.status, "编辑端已断开，等待重新连接"); L.info = true; venue_adjust_present(false); }
        else {
            snprintf(L.status, sizeof L.status, was ? "与预览端的连接断开了" : "没有连上预览端");
            if (was) ui_toast(UI_TOAST_INFO, "联调预览：与预览端的连接断开了");
        }
    }
    if (L.connected && !L.welcomed && now - L.connect_t > 6) {      /* nobody answered the greeting */
        drop_connection();
        snprintf(L.status, sizeof L.status, "对方没有回应，连接已取消");
    }
    if (L.host) {
        /* say "here I am" so the editing end can list this machine */
        if (L.beacon_s != INVALID_SOCKET && now - L.last_beacon_t > 1.0) {
            L.last_beacon_t = now;
            wchar_t wh[128];
            DWORD wn = 128;
            char host[128] = "展示机", b[200];
            if (GetComputerNameW(wh, &wn)) { char *u8 = uw_wide_to_utf8(wh); snprintf(host, sizeof host, "%s", u8); uw_free(u8); }
            int n = snprintf(b, sizeof b, "UWLL%d %s", PROTO, host);
            struct sockaddr_in to = { 0 };
            to.sin_family = AF_INET;
            to.sin_port = htons(BEACON_PORT);
            to.sin_addr.s_addr = htonl(INADDR_BROADCAST);
            sendto(L.beacon_s, b, n, 0, (struct sockaddr *)&to, sizeof to);
        }
        if (L.welcomed && L.have_project) {
            LinkState s = gather();
            s.adjust = L.last.adjust;
            if (s.playing != L.last.playing || s.pattern != L.last.pattern || memcmp(s.geo, L.last.geo, sizeof s.geo)) { send_state(&s); L.last = s; }
        }
        return;
    }
    if (!L.welcomed) return;
    /* editing end */
    if (L.want_full) { send_full(); return; }
    {   /* tests (UW_LIVE_TEST_EDIT): an edit a few seconds after connecting, to see it arrive on the preview end */
        static bool done;
        if (!done && getenv("UW_LIVE_TEST_EDIT") && now - L.connect_t > 4) {
            done = true;
            UwWallBg *bg = &E->proj->walls[UW_WALL_LEFT].bg;
            bg->type = UW_BG_GRADIENT;
            bg->c1 = uw_hex(0xB91C1C, 1);
            bg->c2 = uw_hex(0x450A0A, 1);
            editor_changed(false);
            editor_commit();
        }
    }
    LinkState s = gather();
    bool time_due = now - L.last_state_t > 0.25 && (s.playing || fabs(s.t - L.last.t) > 0.005);
    if (state_differs(&s, &L.last) || time_due) { send_state(&s); L.last = s; L.last_state_t = now; }
    if (now - L.last_check_t > 0.3 && !ui_mouse()->down[0]) {      /* an edit: after the gesture, not on every mouse move */
        L.last_check_t = now;
        u32 ah = project_asset_hash();
        if (ah != L.asset_hash) { send_full(); return; }      /* new media: the package again */
        u32 ch = project_content_hash();
        if (ch != L.content_hash) {
            UW_LOGI("live link: sending the edited project");
            char *js = project_to_json(E->proj, true);
            if (js) queue(M_PROJECT, js, (u32)strlen(js));
            free(js);
            L.content_hash = ch;
        }
    }
    i64 total = uw_atomic_load64(&L.send_total);
    if (total > 0) snprintf(L.status, sizeof L.status, "正在把项目和素材发送到预览端… %.0f / %.0f MB", (f64)uw_atomic_load64(&L.sent) / 1048576.0, (f64)total / 1048576.0);
    else snprintf(L.status, sizeof L.status, "已连接 %s（%s）· 修改和播放会实时显示在预览端", L.peer_name, L.peer);
    ui_request_redraw_at(now + 0.1);
}

/* ---- editing end: dialog ---------------------------------------------------------------------------------------------- */
static void find_poll(f64 now) {
    if (L.find_s == INVALID_SOCKET) {
        if (!wsa_up()) return;
        L.find_s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        BOOL re = TRUE;
        setsockopt(L.find_s, SOL_SOCKET, SO_REUSEADDR, (const char *)&re, sizeof re);
        struct sockaddr_in a = { 0 };
        a.sin_family = AF_INET;
        a.sin_port = htons(BEACON_PORT);
        a.sin_addr.s_addr = htonl(INADDR_ANY);
        u_long nb = 1;
        if (bind(L.find_s, (struct sockaddr *)&a, sizeof a) != 0 || ioctlsocket(L.find_s, FIONBIO, &nb) != 0) { closesocket(L.find_s); L.find_s = INVALID_SOCKET; return; }
    }
    for (int k = 0; k < 16; k++) {
        char b[256];
        struct sockaddr_in from;
        int fl = sizeof from;
        int n = recvfrom(L.find_s, b, sizeof b - 1, 0, (struct sockaddr *)&from, &fl);
        if (n <= 0) break;
        b[n] = 0;
        char tag[16];
        snprintf(tag, sizeof tag, "UWLL%d ", PROTO);
        if (strncmp(b, tag, strlen(tag))) continue;
        char ip[48];
        inet_ntop(AF_INET, &from.sin_addr, ip, sizeof ip);
        int at = -1;
        for (int i = 0; i < L.nfound; i++) if (!strcmp(L.found[i].ip, ip)) at = i;
        if (at < 0 && L.nfound < 8) at = L.nfound++;
        if (at < 0) continue;
        snprintf(L.found[at].ip, sizeof L.found[at].ip, "%s", ip);
        snprintf(L.found[at].name, sizeof L.found[at].name, "%s", b + strlen(tag));
        L.found[at].seen = now;
    }
    for (int i = 0; i < L.nfound;) {
        if (now - L.found[i].seen > 4) { L.found[i] = L.found[L.nfound - 1]; L.nfound--; }
        else i++;
    }
}

void live_link_open_dialog(void) {
    if (!L.ip_in[0]) snprintf(L.ip_in, sizeof L.ip_in, "%s", g_settings.live_peer);
    if (!L.status[0]) snprintf(L.status, sizeof L.status, "未连接");
    L.dialog = true;
    ui_modal_open("live-link");
}

void live_link_dialog(void) {
    if (!ui_modal_begin("live-link", "联调预览（局域网）", 560)) {
        if (L.dialog) { L.dialog = false; if (L.find_s != INVALID_SOCKET) { closesocket(L.find_s); L.find_s = INVALID_SOCKET; } L.nfound = 0; }
        return;
    }
    f64 now = ui_time();
    bool on = live_link_connected();
    CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .childGap = (uint16_t)ui_dp(8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        ui_icon(ICON_CAST, 16, on ? g_theme.success : g_theme.text3);
        CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT } } }) { ui_paragraph("ll-status", L.status, FONT_MEDIUM, UI_FS_BODY, on ? g_theme.text : g_theme.text2, 1.3f); }
        ui_help("ll-help", "在展厅的展示机上也打开 UltraWall，进入「预览端模式」（启动参数 --live-preview，或这个窗口下面的按钮）。\n"
                           "连接后，这台电脑上的编辑、播放和全屏场地调整页，会实时显示在展示机的大屏上；在展示机上拖动场地调整页的边界线和数值，这里也会跟着变。\n"
                           "第一次连接会把项目和素材发送过去（大视频需要一些时间），之后只发送改动；加入新素材时会重新发送一次。\n"
                           "只在同一个局域网内使用。展示机第一次进入预览端模式时，Windows 防火墙会询问是否允许联网，请选择允许。");
    }
    i64 total = uw_atomic_load64(&L.send_total);
    if (total > 0) { ui_spacer_px(6); ui_progress((f32)((f64)uw_atomic_load64(&L.sent) / (f64)total)); }
    ui_spacer_px(10);
    if (!L.connected) {
        find_poll(now);
        ui_text("局域网里找到的预览端", FONT_MEDIUM, UI_FS_LABEL, g_theme.text2);
        ui_spacer_px(4);
        if (!L.nfound) ui_text("正在查找…（没有出现时，可以在下面直接填展示机屏幕上显示的地址）", FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
        for (int i = 0; i < L.nfound; i++) {
            CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .childGap = (uint16_t)ui_dp(8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER }, .padding = UI_PAD(0, 0, 2, 2) } }) {
                ui_icon(ICON_MONITOR_PLAY, 15, g_theme.accent);
                ui_text(ui_fmt("%s · %s", L.found[i].name, L.found[i].ip), FONT_REGULAR, UI_FS_BODY, g_theme.text);
                ui_spacer();
                if (ui_button_sized(ui_fmt("ll-pick-%d", i), NULL, "选择", UI_BTN_SECONDARY, 0, 26)) snprintf(L.ip_in, sizeof L.ip_in, "%s", L.found[i].ip);
            }
        }
        ui_spacer_px(10);
        CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT }, .childGap = (uint16_t)ui_dp(8), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
            ui_text("地址", FONT_MEDIUM, UI_FS_LABEL, g_theme.text2);
            CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(190)), UI_FIT } } }) { ui_text_input("ll-ip", L.ip_in, sizeof L.ip_in, "192.168.1.20"); }
            ui_text("配对码", FONT_MEDIUM, UI_FS_LABEL, g_theme.text2);
            CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(110)), UI_FIT } } }) { ui_text_input("ll-code", L.code_in, sizeof L.code_in, "6 位数字"); }
            ui_help("ll-code-help", "地址和配对码显示在展示机的预览端等待页面上。配对码每次进入预览端模式都会更换。");
        }
        ui_request_redraw_at(now + 0.5);
    }
    ui_modal_footer(); {
        if (!L.connected && ui_button("ll-host", ICON_MONITOR_PLAY, "把这台电脑作为预览端", UI_BTN_GHOST)) {
            if (editor_confirm_discard()) {
                ui_modal_close();
                L.dialog = false;
                editor_new();
                live_link_host_start();
            }
        }
        ui_spacer();
        if (ui_button("ll-close", NULL, "关闭", UI_BTN_SECONDARY)) ui_modal_close();
        if (L.connected) {
            if (on && ui_button("ll-resync", ICON_REFRESH_CW, "重新发送项目", UI_BTN_SECONDARY)) L.want_full = true;
            if (ui_button("ll-off", NULL, "断开", UI_BTN_DANGER)) live_link_disconnect();
        } else if (ui_button("ll-go", ICON_CAST, "连接", UI_BTN_PRIMARY)) {
            if (!L.ip_in[0] || !L.code_in[0]) snprintf(L.status, sizeof L.status, "请填写展示机的地址和配对码");
            else connect_to(L.ip_in, L.code_in);
        }
    }
    ui_modal_end();
}

/* ---- preview end: waiting card ------------------------------------------------------------------------------------- */
void live_link_host_overlay(int w, int h) {
    if (!L.host) return;
    if (!ui_want_keyboard()) {
        if (ui_key_pressed('I')) { ui_consume_key('I'); L.info = !L.info; }
        if (ui_key_pressed(VK_ESCAPE) && !L.info) { ui_consume_key(VK_ESCAPE); L.info = true; }
        if (ui_key_pressed(VK_SPACE) && L.have_project && !venue_adjust_pattern()) { ui_consume_key(VK_SPACE); editor_toggle_play(); }
    }
    i64 total = uw_atomic_load64(&L.got_total);
    if (!L.info && total <= 0) return;
    char ips[4][48];
    int nip = local_ips(ips);
    f32 cw = ui_dp(460);
    CLAY({ .floating = { .attachTo = CLAY_ATTACH_TO_ROOT, .zIndex = 60, .offset = { ((f32)w - cw) * 0.5f, (f32)h * 0.5f - ui_dp(170) } },
           .layout = { .sizing = { CLAY_SIZING_FIXED(cw), UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(8), .padding = UI_PAD(22, 22, 18, 18),
                       .childAlignment = { .x = CLAY_ALIGN_X_CENTER } },
           .backgroundColor = ui_cola(g_theme.panel, 0.95f), .cornerRadius = UI_RADIUS_ALL(14), .border = { ui_col(g_theme.border_strong), { 1, 1, 1, 1, 0 } } }) {
        ui_icon(ICON_MONITOR_PLAY, 30, g_theme.accent);
        ui_text("联调预览端", FONT_SEMIBOLD, UI_FS_H2, g_theme.text);
        if (total > 0) {
            ui_text(ui_fmt("正在接收项目和素材… %.0f / %.0f MB", (f64)uw_atomic_load64(&L.got) / 1048576.0, (f64)total / 1048576.0), FONT_REGULAR, UI_FS_BODY, g_theme.text2);
            CLAY({ .layout = { .sizing = { UI_GROW_X, UI_FIT } } }) { ui_progress((f32)((f64)uw_atomic_load64(&L.got) / (f64)total)); }
        } else if (live_link_connected()) {
            ui_text(ui_fmt("已连接编辑端 %s（%s）", L.peer_name, L.peer), FONT_REGULAR, UI_FS_BODY, g_theme.success);
            ui_text(L.have_project ? "按 I 隐藏这张卡片" : "正在等待项目…", FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
        } else {
            ui_text("在编辑端打开「文件 › 联调预览」，填入下面的地址和配对码", FONT_REGULAR, UI_FS_BODY, g_theme.text2);
            ui_spacer_px(4);
            ui_text("配对码", FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
            ui_text(L.code, FONT_SEMIBOLD, 40, g_theme.accent);
            ui_text("本机地址", FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
            if (!nip) ui_text("没有找到局域网地址，请检查网络连接", FONT_REGULAR, UI_FS_BODY, g_theme.warning);
            for (int i = 0; i < nip; i++) ui_text(ips[i], FONT_SEMIBOLD, 20, g_theme.text);
            if (L.status[0] && strcmp(L.status, "未连接")) ui_text(L.status, FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
        }
        ui_spacer_px(6);
        CLAY({ .layout = { .childGap = (uint16_t)ui_dp(8) } }) {
            if (ui_button("ll-h-quit", NULL, "退出预览端", UI_BTN_SECONDARY)) {
                live_link_shutdown();
                E->dirty = false;
                if (E->win) uw_window_close(E->win);
            }
            if (L.have_project && ui_button("ll-h-hide", NULL, "隐藏 (I)", UI_BTN_GHOST)) L.info = false;
        }
    }
}
