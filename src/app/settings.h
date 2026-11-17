/* Application settings (per user, %APPDATA%\UltraWall\settings.json). Secrets are DPAPI-encrypted. */
#ifndef UW_SETTINGS_H
#define UW_SETTINGS_H

#include "../base/base.h"

#define MAX_RULES 32
#define MAX_PROVIDERS 16
#define MAX_PLAYER_FILES 64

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
    /* 开机自动播放 (simple autostart in the play mode, instead of the kiosk guardian) */
    char autoplay_path[260];   /* a video / .uwv file, or a folder (all playable files in it, by name) */
    int  autoplay_repeat;      /* 0 = loop the list, 1 = loop one file */
    bool autoplay_mute;
    bool autoplay_on;          /* runtime: the Windows startup entry is the autoplay one (not stored) */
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
    char live_peer[64];      /* live preview link: the preview end connected last (IP) */
    int  ai_confirm_mode;    /* 0 auto, 1 confirm dangerous (default), 2 confirm every step */
    int  ai_max_steps;
    char ai_vision_model[96];   /* model that can look at pictures (video understanding); DeepSeek: deepseek-flash */
    bool ai_vision_notice;      /* the "frames are sent to the AI provider" note was shown */
    /* start page / play mode */
    int  start_mode;         /* 0 = ask on every start, 1 = play mode, 2 = edit mode */
    int  file_open_mode;     /* a .uwv opened directly (double click): 0 = ask (编辑 / 播放), 1 = play mode, 2 = edit mode */
    bool assoc_nag_off;      /* "双击 .uwv 会打开另一份 UltraWall" notice: do not show again */
    char player_files[MAX_PLAYER_FILES][260];   /* playlist of the play mode */
    int  nplayer_files;
    int  player_repeat;      /* 0 loop the list, 1 loop one file, 2 stop at the end */
    f32  player_volume;
    int  player_view;        /* 0 whole canvas, 1 centre wall only */
    bool player_drawer;      /* playlist panel open */
} AppSettings;

extern AppSettings g_settings;

void settings_load(void);
bool settings_save(void);
void settings_add_recent(const char *path);
char *settings_dir(void);

/* System integration (current user) */
bool sys_set_autostart(bool on);       /* kiosk (展厅模式) at logon */
bool sys_get_autostart(void);
/* the one startup entry of the program: 0 = none, 1 = kiosk (--kiosk), 2 = autoplay (--autoplay) */
bool sys_set_autostart_mode(int mode);
int  sys_get_autostart_mode(void);
bool sys_register_file_assoc(void);
bool sys_file_assoc_registered(void);
/* the exe that double-clicking a .uwv runs (uw_alloc'ed UTF-8, NULL when not associated) */
char *sys_file_assoc_target(void);
/* associated, but to another copy of the program (an older version in another folder) */
bool sys_file_assoc_elsewhere(void);

/* Schedule: action for the given local time. Returns rule index or -1 (default). */
int  sched_evaluate(const AppSettings *s, int weekday_mon0, int minute_of_day, SchedAction *action, const char **project);

#endif
