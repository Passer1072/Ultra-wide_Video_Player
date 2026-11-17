#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>
#pragma comment(lib, "shell32.lib")
#include "base.h"

/* ---- memory ----------------------------------------------------------- */
void *uw_alloc(size_t size) {
    void *p = calloc(1, size ? size : 1);
    if (!p) { fprintf(stderr, "out of memory (%zu bytes)\n", size); abort(); }
    return p;
}
void *uw_realloc(void *p, size_t size) {
    void *q = realloc(p, size ? size : 1);
    if (!q) { fprintf(stderr, "out of memory (%zu bytes)\n", size); abort(); }
    return q;
}
void uw_free(void *p) { free(p); }
char *uw_strdup(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s);
    char *d = (char *)uw_alloc(n + 1);
    memcpy(d, s, n);
    return d;
}
char *uw_strndup(const char *s, size_t n) {
    char *d = (char *)uw_alloc(n + 1);
    memcpy(d, s, n);
    return d;
}

void uw__vec_reserve(void **v, size_t n, size_t elem) {
    size_t cap = uw_vec_cap(*v);
    if (n <= cap) return;
    size_t ncap = cap ? cap * 2 : 8;
    while (ncap < n) ncap *= 2;
    UwVecHdr *h = *v ? uw_vec_hdr(*v) : NULL;
    size_t len = h ? h->len : 0;
    h = (UwVecHdr *)uw_realloc(h, sizeof(UwVecHdr) + ncap * elem);
    h->len = len;
    h->cap = ncap;
    *v = (char *)h + sizeof(UwVecHdr);
}
void uw__vec_grow(void **v, size_t add, size_t elem) {
    uw__vec_reserve(v, uw_vec_len(*v) + add, elem);
}
void uw__vec_remove(void *v, size_t i, size_t elem) {
    UwVecHdr *h = uw_vec_hdr(v);
    if (i >= h->len) return;
    memmove((char *)v + i * elem, (char *)v + (i + 1) * elem, (h->len - i - 1) * elem);
    h->len--;
}

/* ---- strings ---------------------------------------------------------- */
void uw_str_appendn(UwStr *s, const char *text, size_t n) {
    if (s->len + n + 1 > s->cap) {
        size_t nc = s->cap ? s->cap * 2 : 64;
        while (nc < s->len + n + 1) nc *= 2;
        s->ptr = (char *)uw_realloc(s->ptr, nc);
        s->cap = nc;
    }
    memcpy(s->ptr + s->len, text, n);
    s->len += n;
    s->ptr[s->len] = 0;
}
void uw_str_append(UwStr *s, const char *text) { uw_str_appendn(s, text, strlen(text)); }
void uw_str_appendf(UwStr *s, const char *fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if ((size_t)n < sizeof buf) { uw_str_appendn(s, buf, (size_t)n); return; }
    char *big = (char *)uw_alloc((size_t)n + 1);
    va_start(ap, fmt);
    vsnprintf(big, (size_t)n + 1, fmt, ap);
    va_end(ap);
    uw_str_appendn(s, big, (size_t)n);
    uw_free(big);
}
void uw_str_free(UwStr *s) { uw_free(s->ptr); s->ptr = NULL; s->len = s->cap = 0; }

char *uw_fmt(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    char *out = (char *)uw_alloc((size_t)(n < 0 ? 0 : n) + 1);
    va_start(ap, fmt);
    vsnprintf(out, (size_t)n + 1, fmt, ap);
    va_end(ap);
    return out;
}

int uw_stricmp(const char *a, const char *b) { return _stricmp(a, b); }

bool uw_str_ends_with_ci(const char *s, const char *suffix) {
    size_t a = strlen(s), b = strlen(suffix);
    return a >= b && _stricmp(s + a - b, suffix) == 0;
}

wchar_t *uw_utf8_to_wide(const char *s) {
    if (!s) s = "";
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    wchar_t *w = (wchar_t *)uw_alloc(sizeof(wchar_t) * (size_t)(n > 0 ? n : 1));
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    return w;
}
char *uw_wide_to_utf8(const wchar_t *w) {
    if (!w) w = L"";
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    char *s = (char *)uw_alloc((size_t)(n > 0 ? n : 1));
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w, -1, s, n, NULL, NULL);
    return s;
}

int uw_utf8_decode(const char *s, u32 *cp) {
    const u8 *u = (const u8 *)s;
    if (u[0] < 0x80) { *cp = u[0]; return 1; }
    if ((u[0] & 0xE0) == 0xC0 && (u[1] & 0xC0) == 0x80) {
        *cp = ((u32)(u[0] & 0x1F) << 6) | (u[1] & 0x3F); return 2;
    }
    if ((u[0] & 0xF0) == 0xE0 && (u[1] & 0xC0) == 0x80 && (u[2] & 0xC0) == 0x80) {
        *cp = ((u32)(u[0] & 0x0F) << 12) | ((u32)(u[1] & 0x3F) << 6) | (u[2] & 0x3F); return 3;
    }
    if ((u[0] & 0xF8) == 0xF0 && (u[1] & 0xC0) == 0x80 && (u[2] & 0xC0) == 0x80 && (u[3] & 0xC0) == 0x80) {
        *cp = ((u32)(u[0] & 0x07) << 18) | ((u32)(u[1] & 0x3F) << 12) | ((u32)(u[2] & 0x3F) << 6) | (u[3] & 0x3F);
        return 4;
    }
    *cp = 0xFFFD;
    return 1;
}
int uw_utf8_encode(u32 cp, char out[4]) {
    if (cp < 0x80) { out[0] = (char)cp; return 1; }
    if (cp < 0x800) { out[0] = (char)(0xC0 | (cp >> 6)); out[1] = (char)(0x80 | (cp & 0x3F)); return 2; }
    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12)); out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F)); return 3;
    }
    out[0] = (char)(0xF0 | (cp >> 18)); out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F)); out[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

/* ---- files ------------------------------------------------------------ */
bool uw_dir_exists(const char *path) {
    wchar_t *w = uw_utf8_to_wide(path);
    DWORD a = GetFileAttributesW(w);
    uw_free(w);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

bool uw_file_exists(const char *path) {
    wchar_t *w = uw_utf8_to_wide(path);
    DWORD a = GetFileAttributesW(w);
    uw_free(w);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

i64 uw_file_size(const char *path) {
    wchar_t *w = uw_utf8_to_wide(path);
    WIN32_FILE_ATTRIBUTE_DATA d;
    BOOL ok = GetFileAttributesExW(w, GetFileExInfoStandard, &d);
    uw_free(w);
    if (!ok) return -1;
    return ((i64)d.nFileSizeHigh << 32) | d.nFileSizeLow;
}

bool uw_read_file(const char *path, void **data, size_t *size) {
    *data = NULL; *size = 0;
    wchar_t *w = uw_utf8_to_wide(path);
    HANDLE h = CreateFileW(w, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    uw_free(w);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz;
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart > (1LL << 31)) { CloseHandle(h); return false; }
    char *buf = (char *)uw_alloc((size_t)sz.QuadPart + 1);
    DWORD got = 0;
    BOOL ok = ReadFile(h, buf, (DWORD)sz.QuadPart, &got, NULL);
    CloseHandle(h);
    if (!ok || got != (DWORD)sz.QuadPart) { uw_free(buf); return false; }
    *data = buf;
    *size = (size_t)sz.QuadPart;
    return true;
}

bool uw_write_file(const char *path, const void *data, size_t size) {
    wchar_t *w = uw_utf8_to_wide(path);
    HANDLE h = CreateFileW(w, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    uw_free(w);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD put = 0;
    BOOL ok = WriteFile(h, data, (DWORD)size, &put, NULL);
    CloseHandle(h);
    return ok && put == size;
}

char *uw_path_join(const char *a, const char *b) {
    size_t n = strlen(a);
    if (n && (a[n - 1] == '\\' || a[n - 1] == '/')) return uw_fmt("%s%s", a, b);
    return uw_fmt("%s\\%s", a, b);
}
const char *uw_path_filename(const char *path) {
    const char *p = path, *last = path;
    for (; *p; p++) if (*p == '\\' || *p == '/') last = p + 1;
    return last;
}
char *uw_path_dirname(const char *path) {
    const char *f = uw_path_filename(path);
    size_t n = (size_t)(f - path);
    while (n > 0 && (path[n - 1] == '\\' || path[n - 1] == '/')) n--;
    return uw_strndup(path, n);
}

char *uw_exe_dir(void) {
    wchar_t buf[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(NULL, buf, (DWORD)UW_ARRAY_COUNT(buf));
    if (!n) return uw_strdup(".");
    char *full = uw_wide_to_utf8(buf);
    char *dir = uw_path_dirname(full);
    uw_free(full);
    return dir;
}

bool uw_mkdirs(const char *path) {
    wchar_t *w = uw_utf8_to_wide(path);
    int r = SHCreateDirectoryExW(NULL, w, NULL);
    uw_free(w);
    return r == ERROR_SUCCESS || r == ERROR_ALREADY_EXISTS || r == ERROR_FILE_EXISTS;
}

static char *known_dir(const KNOWNFOLDERID *id) {
    PWSTR p = NULL;
    char *out = NULL;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_CREATE, NULL, &p))) {
        char *base = uw_wide_to_utf8(p);
        out = uw_path_join(base, "UltraWall");
        uw_free(base);
        uw_mkdirs(out);
    }
    if (p) CoTaskMemFree(p);
    return out ? out : uw_exe_dir();
}
char *uw_appdata_dir(void) { return known_dir(&FOLDERID_RoamingAppData); }

bool uw_shell_open(const wchar_t *file, const wchar_t *params) {
    if (getenv("UW_SHOT_MODE")) { UW_LOGI("shell open suppressed (offscreen run)"); return false; }
    return (INT_PTR)ShellExecuteW(NULL, L"open", file, params, NULL, SW_SHOWNORMAL) > 32;
}
char *uw_localappdata_dir(void) { return known_dir(&FOLDERID_LocalAppData); }

/* ---- time ------------------------------------------------------------- */
f64 uw_time_now(void) {
    static LARGE_INTEGER freq;
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return (f64)c.QuadPart / (f64)freq.QuadPart;
}
void uw_sleep_ms(u32 ms) { Sleep(ms); }

/* ---- logging ---------------------------------------------------------- */
static SRWLOCK g_log_lock = SRWLOCK_INIT;
static FILE *g_log_file;
static f64 g_log_t0;

void uw_log_init(const char *log_dir) {
    g_log_t0 = uw_time_now();
    if (!log_dir) return;
    uw_mkdirs(log_dir);
    SYSTEMTIME st;
    GetLocalTime(&st);
    char *name = uw_fmt("ultrawall-%04d%02d%02d.log", st.wYear, st.wMonth, st.wDay);
    char *path = uw_path_join(log_dir, name);
    wchar_t *w = uw_utf8_to_wide(path);
    g_log_file = _wfopen(w, L"ab");
    uw_free(w); uw_free(path); uw_free(name);
}
void uw_log_shutdown(void) {
    AcquireSRWLockExclusive(&g_log_lock);
    if (g_log_file) fclose(g_log_file);
    g_log_file = NULL;
    ReleaseSRWLockExclusive(&g_log_lock);
}
void uw_log(UwLogLevel lvl, const char *file, int line, const char *fmt, ...) {
    static const char *names[] = { "DBG", "INF", "WRN", "ERR" };
    char msg[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    SYSTEMTIME st;
    GetLocalTime(&st);
    char line_buf[2300];
    snprintf(line_buf, sizeof line_buf, "%02d:%02d:%02d.%03d [%s] %s (%s:%d)\n", st.wHour, st.wMinute,
             st.wSecond, st.wMilliseconds, names[lvl], msg, uw_path_filename(file), line);
    AcquireSRWLockExclusive(&g_log_lock);
    fputs(line_buf, stderr);
    if (g_log_file) { fputs(line_buf, g_log_file); fflush(g_log_file); }
    ReleaseSRWLockExclusive(&g_log_lock);
    wchar_t *w = uw_utf8_to_wide(line_buf);
    OutputDebugStringW(w);
    uw_free(w);
}

/* ---- hashing ---------------------------------------------------------- */
u32 uw_hash_bytes(const void *p, size_t n, u32 seed) {
    const u8 *b = (const u8 *)p;
    u32 h = 2166136261u ^ seed;
    for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 16777619u; }
    return h;
}
u32 uw_hash_str(const char *s) { return uw_hash_bytes(s, strlen(s), 0); }

static u32 g_crc_table[256];
static BOOL CALLBACK crc_init_once(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    UW_UNUSED(once); UW_UNUSED(param); UW_UNUSED(ctx);
    for (u32 i = 0; i < 256; i++) {
        u32 c = i;
        for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        g_crc_table[i] = c;
    }
    return TRUE;
}
u32 uw_crc32(u32 crc, const void *data, size_t n) {
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    InitOnceExecuteOnce(&once, crc_init_once, NULL, NULL);
    const u32 *table = g_crc_table;
    const u8 *b = (const u8 *)data;
    crc = ~crc;
    for (size_t i = 0; i < n; i++) crc = table[(crc ^ b[i]) & 255] ^ (crc >> 8);
    return ~crc;
}

void uw_utf8_cut(char *s) {
    size_t n = strlen(s), i = n;
    while (i > 0 && ((u8)s[i - 1] & 0xC0) == 0x80 && n - i < 3) i--;       /* continuation bytes */
    if (i == 0) return;
    u8 lead = (u8)s[i - 1];
    size_t need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
    if (need > 1 && n - (i - 1) < need) s[i - 1] = 0;
}
