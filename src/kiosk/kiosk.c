#include "kiosk.h"
#include "../app/settings.h"
#include "../app/player_app.h"
#include "../project/package.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <time.h>

extern void (*g_player_tick_hook)(void);

static volatile LONG g_override;
void kiosk_set_schedule_override(bool on) { InterlockedExchange(&g_override, on ? 1 : 0); }
bool kiosk_schedule_override(void) { return InterlockedCompareExchange(&g_override, 0, 0) != 0; }

/* ---- guardian ------------------------------------------------------------------------------- */
int kiosk_guardian(void) {
    wchar_t exe[MAX_PATH], cmd[MAX_PATH + 64];
    GetModuleFileNameW(NULL, exe, MAX_PATH);
    swprintf(cmd, MAX_PATH + 64, L"\"%s\" --kiosk-child", exe);
    /* a single guardian per user session */
    HANDLE mutex = CreateMutexW(NULL, TRUE, L"Local\\UltraWallKioskGuardian");
    if (GetLastError() == ERROR_ALREADY_EXISTS) { UW_LOGW("kiosk: guardian already running"); return 0; }
    int crashes = 0;
    f64 window_start = uw_time_now();
    for (;;) {
        STARTUPINFOW si = { sizeof si };
        PROCESS_INFORMATION pi;
        if (!CreateProcessW(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
            UW_LOGE("kiosk: cannot start player (%lu)", GetLastError());
            uw_sleep_ms(5000);
            continue;
        }
        UW_LOGI("kiosk: player started (pid %lu)", pi.dwProcessId);
        WaitForSingleObject(pi.hProcess, INFINITE);
        DWORD code = 0;
        GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        if (code == 0) { UW_LOGI("kiosk: player exited normally"); break; }
        UW_LOGW("kiosk: player exited with 0x%08lx - restarting", code);
        f64 now = uw_time_now();
        if (now - window_start > 60) { window_start = now; crashes = 0; }
        if (++crashes > 8) { UW_LOGE("kiosk: too many crashes, backing off 30 s"); uw_sleep_ms(30000); crashes = 0; }
        else uw_sleep_ms(2000);
    }
    if (mutex) { ReleaseMutex(mutex); CloseHandle(mutex); }
    return 0;
}

/* ---- schedule ---------------------------------------------------------------------------------- */
static int g_last_rule = -2;
static SchedAction g_last_action;
static char g_last_project[260];
static f64 g_last_check;

static void tick(void) {
    f64 now = uw_time_now();
    if (now - g_last_check < 1.0) return;
    g_last_check = now;
    if (!g_settings.sched_enabled || kiosk_schedule_override()) return;
    time_t tt = time(NULL);
    struct tm lt;
    localtime_s(&lt, &tt);
    int wd = (lt.tm_wday + 6) % 7;     /* Monday = 0 */
    int mins = lt.tm_hour * 60 + lt.tm_min;
    SchedAction act;
    const char *proj;
    int rule = sched_evaluate(&g_settings, wd, mins, &act, &proj);
    if (rule == g_last_rule && act == g_last_action && !strcmp(proj ? proj : "", g_last_project)) return;
    g_last_rule = rule;
    g_last_action = act;
    snprintf(g_last_project, sizeof g_last_project, "%s", proj ? proj : "");
    UW_LOGI("schedule: rule %d -> %s %s", rule, act == SCHED_PLAY ? "play" : "standby", g_last_project);
    if (act == SCHED_STANDBY) player_post(PCMD_STANDBY, 0, NULL);
    else {
        if (g_last_project[0]) player_post(PCMD_LOAD_PROJECT, 0, g_last_project);
        player_post(PCMD_WAKE, 0, NULL);
    }
}

static LONG WINAPI crash_filter(EXCEPTION_POINTERS *ep) {
    UW_LOGE("kiosk: unhandled exception 0x%08lx at %p - exiting for restart", ep->ExceptionRecord->ExceptionCode, ep->ExceptionRecord->ExceptionAddress);
    uw_log_shutdown();
    ExitProcess(3);
}

static void find_library_project(char *out, size_t n) {
    out[0] = 0;
    if (!g_settings.library_dir[0]) return;
    wchar_t pat[MAX_PATH];
    wchar_t *dir = uw_utf8_to_wide(g_settings.library_dir);
    swprintf(pat, MAX_PATH, L"%s\\*.uwv", dir);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        char *nm = uw_wide_to_utf8(fd.cFileName);
        char *full = uw_path_join(g_settings.library_dir, nm);
        snprintf(out, n, "%s", full);
        uw_free(full);
        uw_free(nm);
        FindClose(h);
    }
    uw_free(dir);
}

int kiosk_child(void) {
    SetUnhandledExceptionFilter(crash_filter);
    settings_load();
    char path[260];
    snprintf(path, sizeof path, "%s", g_settings.kiosk_project);
    if (!path[0] || !uw_file_exists(path)) find_library_project(path, sizeof path);
    UwProject *proj = NULL;
    void *pkg = NULL;
    if (path[0]) {
        char err[256];
        proj = player_load_project(path, &pkg, err, sizeof err);
        if (!proj) UW_LOGE("kiosk: cannot load %s: %s", path, err);
    }
    bool empty = proj == NULL;
    if (!proj) proj = project_new();
    if (pkg) package_set_asset_source((UwPackage *)pkg);
    if (g_settings.remote_enabled && g_settings.remote_pin[0]) remote_start(g_settings.remote_port, g_settings.remote_pin);
    g_player_tick_hook = tick;
    PlayerOptions o;
    memset(&o, 0, sizeof o);
    o.monitor = g_settings.monitor;
    o.use_custom_rect = g_settings.custom_rect;
    memcpy(o.rect, g_settings.rect, sizeof o.rect);
    o.audio = true;
    o.audio_device = g_settings.audio_device[0] ? g_settings.audio_device : NULL;
    o.project_path = path[0] ? path : NULL;
    o.package = pkg;
    o.kiosk = true;
    if (empty) player_post(PCMD_STANDBY, 0, NULL);
    int rc = player_run(proj, &o);
    g_player_tick_hook = NULL;
    remote_stop();
    project_free(proj);
    if (pkg) package_close((UwPackage *)pkg);
    return rc;
}
