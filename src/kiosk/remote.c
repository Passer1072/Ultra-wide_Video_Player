/* Minimal HTTP/1.1 server for the LAN remote control (phone / tablet browser). */
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <windows.h>
#include "kiosk.h"
#include "../app/player_app.h"
#include "../app/settings.h"
#include "../base/thread.h"
#include "yyjson.h"

static UwThread *g_thread;
static volatile i32 g_quit;
static SOCKET g_listen = INVALID_SOCKET;
static int g_port;
static char g_pin[16];

typedef struct FailEntry { u32 ip; int count; f64 until; } FailEntry;
static FailEntry g_fail[32];

bool remote_running(void) { return g_thread != NULL; }
int remote_port(void) { return g_port; }

static bool is_virtual_adapter(const IP_ADAPTER_ADDRESSES *a) {
    static const wchar_t *k_virtual[] = { L"VMware", L"VirtualBox", L"Hyper-V", L"vEthernet", L"Virtual", L"TAP-", L"WSL", L"Npcap", L"ZeroTier", L"Tailscale", L"Loopback" };
    for (int i = 0; i < (int)UW_ARRAY_COUNT(k_virtual); i++) {
        if (a->Description && wcsstr(a->Description, k_virtual[i])) return true;
        if (a->FriendlyName && wcsstr(a->FriendlyName, k_virtual[i])) return true;
    }
    return false;
}

/* Picks the address a phone on the same router can reach: an adapter that is up, has a default
 * gateway, is not a VM/VPN virtual adapter, and sits in a private range. Wired beats Wi-Fi. */
void remote_lan_ip(char *out, size_t n) {
    out[0] = 0;
    const ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER | GAA_FLAG_INCLUDE_GATEWAYS;
    ULONG sz = 32768;
    IP_ADAPTER_ADDRESSES *aa = (IP_ADAPTER_ADDRESSES *)uw_alloc(sz);
    if (GetAdaptersAddresses(AF_INET, flags, NULL, aa, &sz) == ERROR_BUFFER_OVERFLOW) {
        uw_free(aa);
        aa = (IP_ADAPTER_ADDRESSES *)uw_alloc(sz);
        if (GetAdaptersAddresses(AF_INET, flags, NULL, aa, &sz) != NO_ERROR) { uw_free(aa); return; }
    }
    int best = -1000;
    for (IP_ADAPTER_ADDRESSES *a = aa; a; a = a->Next) {
        if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
        int base = 0;
        if (a->FirstGatewayAddress) base += 100;
        if (is_virtual_adapter(a)) base -= 200;
        if (a->IfType == IF_TYPE_ETHERNET_CSMACD) base += 5;
        else if (a->IfType == IF_TYPE_IEEE80211) base += 3;
        for (IP_ADAPTER_UNICAST_ADDRESS *u = a->FirstUnicastAddress; u; u = u->Next) {
            struct sockaddr_in *sin = (struct sockaddr_in *)u->Address.lpSockaddr;
            u8 *b = (u8 *)&sin->sin_addr;
            if (b[0] == 169 && b[1] == 254) continue;          /* link-local */
            if (b[0] == 127) continue;
            int score = base;
            if (b[0] == 192 && b[1] == 168) score += 20;
            else if (b[0] == 10 || (b[0] == 172 && b[1] >= 16 && b[1] < 32)) score += 15;
            if (score > best) {
                best = score;
                snprintf(out, n, "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
            }
        }
    }
    uw_free(aa);
}

static void send_all(SOCKET s, const char *data, int n) {
    while (n > 0) {
        int k = send(s, data, n, 0);
        if (k <= 0) return;
        data += k;
        n -= k;
    }
}

static void respond(SOCKET s, int code, const char *ctype, const char *body, int blen) {
    const char *status = code == 200 ? "OK" : code == 401 ? "Unauthorized" : code == 404 ? "Not Found" : code == 429 ? "Too Many Requests" : "Bad Request";
    char hdr[512];
    int h = snprintf(hdr, sizeof hdr,
                     "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %d\r\nCache-Control: no-store\r\n"
                     "X-Content-Type-Options: nosniff\r\nConnection: close\r\n\r\n",
                     code, status, ctype, blen);
    send_all(s, hdr, h);
    if (blen > 0) send_all(s, body, blen);
}

static void respond_json(SOCKET s, int code, const char *json) { respond(s, code, "application/json; charset=utf-8", json, (int)strlen(json)); }

static FailEntry *fail_slot(u32 ip) {
    for (int i = 0; i < 32; i++) if (g_fail[i].ip == ip) return &g_fail[i];
    for (int i = 0; i < 32; i++) if (!g_fail[i].ip || g_fail[i].until < uw_time_now() - 600) { memset(&g_fail[i], 0, sizeof g_fail[i]); g_fail[i].ip = ip; return &g_fail[i]; }
    return &g_fail[0];
}

static bool in_library(const char *path) {
    const char *lib = g_settings.library_dir;
    if (!path || !path[0]) return false;
    if (strstr(path, "..")) return false;
    if (!uw_str_ends_with_ci(path, ".uwv")) return false;
    if (!uw_stricmp(path, g_settings.kiosk_project)) return true;
    size_t n = strlen(lib);
    return n > 0 && _strnicmp(path, lib, n) == 0;
}

static char *status_json(void) {
    PlayerStatus st;
    player_get_status(&st);
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_obj_add_bool(d, o, "ok", true);
    yyjson_mut_obj_add_bool(d, o, "playing", st.playing);
    yyjson_mut_obj_add_bool(d, o, "standby", st.standby);
    yyjson_mut_obj_add_bool(d, o, "muted", st.muted);
    yyjson_mut_obj_add_bool(d, o, "test_pattern", st.test_pattern);
    yyjson_mut_obj_add_real(d, o, "time", st.time);
    yyjson_mut_obj_add_real(d, o, "duration", st.duration);
    yyjson_mut_obj_add_int(d, o, "clip", st.clip_index);
    yyjson_mut_obj_add_int(d, o, "clips", st.clip_count);
    yyjson_mut_obj_add_real(d, o, "volume", st.volume);
    yyjson_mut_obj_add_real(d, o, "fps", st.fps);
    yyjson_mut_obj_add_strcpy(d, o, "title", st.title);
    yyjson_mut_obj_add_strcpy(d, o, "project", st.project);
    yyjson_mut_obj_add_bool(d, o, "schedule_enabled", g_settings.sched_enabled);
    yyjson_mut_obj_add_bool(d, o, "interactive", st.interactive);
    yyjson_mut_val *btns = yyjson_mut_arr(d);
    for (int i = 0; i < st.nbuttons; i++) {
        yyjson_mut_val *b = yyjson_mut_obj(d);
        yyjson_mut_obj_add_strcpy(d, b, "id", st.buttons[i].id);
        yyjson_mut_obj_add_strcpy(d, b, "label", st.buttons[i].label);
        yyjson_mut_obj_add_strcpy(d, b, "group", st.buttons[i].group);
        yyjson_mut_arr_append(btns, b);
    }
    yyjson_mut_obj_add_val(d, o, "buttons", btns);
    yyjson_mut_obj_add_bool(d, o, "schedule_paused", kiosk_schedule_override());
    /* library */
    yyjson_mut_val *arr = yyjson_mut_arr(d);
    if (g_settings.library_dir[0]) {
        wchar_t pat[MAX_PATH];
        wchar_t *dir = uw_utf8_to_wide(g_settings.library_dir);
        swprintf(pat, MAX_PATH, L"%s\\*.uwv", dir);
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW(pat, &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                char *nm = uw_wide_to_utf8(fd.cFileName);
                char *full = uw_path_join(g_settings.library_dir, nm);
                yyjson_mut_val *it = yyjson_mut_obj(d);
                yyjson_mut_obj_add_strcpy(d, it, "name", nm);
                yyjson_mut_obj_add_strcpy(d, it, "path", full);
                yyjson_mut_arr_append(arr, it);
                uw_free(full);
                uw_free(nm);
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
        uw_free(dir);
    }
    yyjson_mut_obj_add_val(d, o, "library", arr);
    yyjson_mut_doc_set_root(d, o);
    char *s = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    return s;
}

static void handle_cmd(SOCKET s, const char *body) {
    yyjson_doc *d = yyjson_read(body, strlen(body), 0);
    yyjson_val *r = yyjson_doc_get_root(d);
    const char *cmd = yyjson_get_str(yyjson_obj_get(r, "cmd"));
    yyjson_val *vv = yyjson_obj_get(r, "value");
    f64 v = yyjson_is_num(vv) ? yyjson_get_num(vv) : (yyjson_is_bool(vv) ? (yyjson_get_bool(vv) ? 1 : 0) : 0);
    const char *proj = yyjson_get_str(yyjson_obj_get(r, "project"));
    bool ok = true;
    if (!cmd) ok = false;
    else if (!strcmp(cmd, "play")) player_post(PCMD_PLAY, 0, NULL);
    else if (!strcmp(cmd, "pause")) player_post(PCMD_PAUSE, 0, NULL);
    else if (!strcmp(cmd, "toggle")) player_post(PCMD_TOGGLE, 0, NULL);
    else if (!strcmp(cmd, "next")) player_post(PCMD_NEXT, 0, NULL);
    else if (!strcmp(cmd, "prev")) player_post(PCMD_PREV, 0, NULL);
    else if (!strcmp(cmd, "seek")) player_post(PCMD_SEEK, v, NULL);
    else if (!strcmp(cmd, "volume")) player_post(PCMD_VOLUME, UW_CLAMP(v, 0, 2), NULL);
    else if (!strcmp(cmd, "mute")) player_post(PCMD_MUTE, v, NULL);
    else if (!strcmp(cmd, "standby")) player_post(PCMD_STANDBY, 0, NULL);
    else if (!strcmp(cmd, "wake")) player_post(PCMD_WAKE, 0, NULL);
    else if (!strcmp(cmd, "test_pattern")) player_post(PCMD_TEST_PATTERN, v, NULL);
    else if (!strcmp(cmd, "schedule_pause")) kiosk_set_schedule_override(v > 0.5);
    else if (!strcmp(cmd, "event")) {
        /* a button of the interactive scripts: only names the scripts declared are accepted */
        const char *name = yyjson_get_str(yyjson_obj_get(r, "name"));
        PlayerStatus st;
        player_get_status(&st);
        ok = false;
        for (int i = 0; name && i < st.nbuttons; i++) if (!strcmp(st.buttons[i].id, name)) ok = true;
        if (ok) player_post(PCMD_EVENT, 0, name);
    }
    else if (!strcmp(cmd, "load")) { if (in_library(proj)) player_post(PCMD_LOAD_PROJECT, 0, proj); else ok = false; }
    else ok = false;
    yyjson_doc_free(d);
    respond_json(s, ok ? 200 : 400, ok ? "{\"ok\":true}" : "{\"ok\":false,\"error\":\"invalid command\"}");
}

static void serve_page(SOCKET s) {
    char *dir = uw_exe_dir();
    char *p = uw_path_join(dir, "assets\\remote\\index.html");
    void *data;
    size_t size;
    if (uw_read_file(p, &data, &size)) { respond(s, 200, "text/html; charset=utf-8", (const char *)data, (int)size); uw_free(data); }
    else respond(s, 404, "text/plain", "remote page missing", 19);
    uw_free(p);
    uw_free(dir);
}

static void handle_client(SOCKET c, u32 ip) {
    DWORD to = 3000;
    setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, (const char *)&to, sizeof to);
    char buf[16384];
    int len = 0;
    char *hdr_end = NULL;
    while (len < (int)sizeof buf - 1) {
        int k = recv(c, buf + len, (int)sizeof buf - 1 - len, 0);
        if (k <= 0) break;
        len += k;
        buf[len] = 0;
        hdr_end = strstr(buf, "\r\n\r\n");
        if (hdr_end) {
            char *cl = strstr(buf, "Content-Length:");
            if (!cl) cl = strstr(buf, "content-length:");
            int need = cl ? atoi(cl + 15) : 0;
            int have = len - (int)(hdr_end + 4 - buf);
            if (have >= need) break;
        }
    }
    if (!hdr_end) return;
    char method[8] = { 0 }, url[512] = { 0 };
    sscanf(buf, "%7s %511s", method, url);
    char *q = strchr(url, '?');
    char query[256] = { 0 };
    if (q) { snprintf(query, sizeof query, "%s", q + 1); *q = 0; }
    if (!strcmp(url, "/") || !strcmp(url, "/index.html")) { serve_page(c); return; }
    if (strncmp(url, "/api/", 5) != 0) { respond(c, 404, "text/plain", "not found", 9); return; }
    /* auth */
    FailEntry *fe = fail_slot(ip);
    if (fe->until > uw_time_now()) { respond_json(c, 429, "{\"ok\":false,\"error\":\"too many attempts\"}"); return; }
    char pin[32] = { 0 };
    char *ph = strstr(buf, "X-Pin:");
    if (!ph) ph = strstr(buf, "x-pin:");
    if (ph) sscanf(ph + 6, " %31[^\r\n]", pin);
    if (!pin[0]) { char *pq = strstr(query, "pin="); if (pq) sscanf(pq + 4, "%31[^&]", pin); }
    if (!g_pin[0] || strcmp(pin, g_pin) != 0) {
        if (++fe->count >= 5) { fe->until = uw_time_now() + 60; fe->count = 0; }
        respond_json(c, 401, "{\"ok\":false,\"error\":\"PIN 错误\"}");
        return;
    }
    fe->count = 0;
    if (!strcmp(url, "/api/status")) { char *s = status_json(); respond_json(c, 200, s); free(s); }
    else if (!strcmp(url, "/api/cmd") && !strcmp(method, "POST")) handle_cmd(c, hdr_end + 4);
    else respond(c, 404, "text/plain", "not found", 9);
}

static int server_main(void *u) {
    UW_UNUSED(u);
    while (!g_quit) {
        fd_set rs;
        FD_ZERO(&rs);
        FD_SET(g_listen, &rs);
        struct timeval tv = { 0, 250000 };
        if (select(0, &rs, NULL, NULL, &tv) <= 0) continue;
        struct sockaddr_in from;
        int fl = sizeof from;
        SOCKET c = accept(g_listen, (struct sockaddr *)&from, &fl);
        if (c == INVALID_SOCKET) continue;
        handle_client(c, from.sin_addr.s_addr);
        shutdown(c, SD_SEND);
        closesocket(c);
    }
    return 0;
}

bool remote_start(int port, const char *pin) {
    if (g_thread) return true;
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return false;
    g_listen = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (g_listen == INVALID_SOCKET) return false;
    BOOL ex = TRUE;
    setsockopt(g_listen, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&ex, sizeof ex);
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((u_short)port);
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(g_listen, (struct sockaddr *)&a, sizeof a) != 0 || listen(g_listen, 8) != 0) {
        UW_LOGE("remote: cannot listen on port %d (%d)", port, WSAGetLastError());
        closesocket(g_listen);
        g_listen = INVALID_SOCKET;
        return false;
    }
    g_port = port;
    snprintf(g_pin, sizeof g_pin, "%s", pin ? pin : "");
    g_quit = 0;
    g_thread = uw_thread_start("uw-remote", server_main, NULL);
    char ip[64];
    remote_lan_ip(ip, sizeof ip);
    UW_LOGI("remote: listening on http://%s:%d/", ip[0] ? ip : "0.0.0.0", port);
    return g_thread != NULL;
}

void remote_stop(void) {
    if (!g_thread) return;
    g_quit = 1;
    uw_thread_join(g_thread);
    g_thread = NULL;
    closesocket(g_listen);
    g_listen = INVALID_SOCKET;
    WSACleanup();
}
