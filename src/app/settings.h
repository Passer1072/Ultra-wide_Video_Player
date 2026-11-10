/* Application settings (per user, %APPDATA%\UltraWall\settings.json). Secrets are DPAPI-encrypted. */
#ifndef UW_SETTINGS_H
#define UW_SETTINGS_H

#include "../base/base.h"

#define MAX_RULES 32
#define MAX_PROVIDERS 16

typedef enum SchedAction { SCHED_PLAY, SCHED_STANDBY } SchedAction;

typedef struct SchedRule {
    bool enabled;
    u8   days;               /* bit 0 = Monday ... bit 6 = Sunday */
    int  start_min, end_min; /* minutes since midnight; end < start = overnight */
    SchedAction action;
    char project[260];
} SchedRule;

typedef struct AiProvider {
    char id[32];
    char name[64];
    char base_url[256];
    char api_key[256];       /* plain text in memory only; stored encrypted */
    char model[96];
    char models[16][96];     /* cached list from /models */
    int  nmodels;
    f32  temperature;
    int  max_tokens;
    bool supports_tools;
    bool supports_vision;
    bool reasoning;          /* model emits reasoning_content (thinking) */
    int  thinking;           /* 0 = provider default, 1 = force on, 2 = force off (DeepSeek "thinking" field) */
    char proxy[256];
    int  timeout_s;
} AiProvider;

typedef struct AppSettings {
    bool dark_theme;
    bool pro_mode;
    char recent[8][260];
    int  nrecent;
    /* output */
    int  monitor;            /* -1 auto */
    bool custom_rect;
    int  rect[4];
    char audio_device[256];
    bool hw_decode;
    /* kiosk */
    bool autostart;
    bool watchdog;
    char kiosk_project[260];
    char library_dir[260];
    /* schedule */
    bool sched_enabled;
    SchedAction sched_default;
    char sched_default_project[260];
    SchedRule rules[MAX_RULES];
    int  nrules;
    /* remote */
    bool remote_enabled;
    int  remote_port;
    char remote_pin[16];
    /* AI */
    AiProvider providers[MAX_PROVIDERS];
    int  nproviders;
    int  active_provider;
    char default_venue[64];  /* venue profile for new projects */
    int  ai_confirm_mode;    /* 0 auto, 1 confirm dangerous (default), 2 confirm every step */
    int  ai_max_steps;
} AppSettings;

extern AppSettings g_settings;

void settings_load(void);
bool settings_save(void);
void settings_add_recent(const char *path);
char *settings_dir(void);

/* System integration (current user) */
bool sys_set_autostart(bool on);
bool sys_get_autostart(void);
bool sys_register_file_assoc(void);
bool sys_file_assoc_registered(void);

/* Schedule: action for the given local time. Returns rule index or -1 (default). */
int  sched_evaluate(const AppSettings *s, int weekday_mon0, int minute_of_day, SchedAction *action, const char **project);

#endif
