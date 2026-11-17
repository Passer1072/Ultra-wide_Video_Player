#ifndef UW_PLAYER_APP_H
#define UW_PLAYER_APP_H

#include "../project/project.h"

typedef struct PlayerOptions {
    bool windowed;            /* developer preview: scaled window instead of fullscreen */
    int  monitor;             /* -1 = auto (7680x1080 / widest) */
    bool use_custom_rect;
    int  rect[4];             /* custom output rect x,y,w,h */
    bool audio;
    const char *audio_device;
    bool show_stats;
    f64  exit_after;          /* >0: quit after N seconds (tests) */
    const char *project_path; /* .uwv the project came from (calibration saves back into it) */
    void *package;            /* open UwPackage of project_path (may be NULL) */
    bool kiosk;               /* exhibition mode: Esc needs a hold, schedule + remote active */
} PlayerOptions;

/* Commands that can be posted from other threads (LAN remote) or the scheduler. */
typedef enum PlayerCmd {
    PCMD_PLAY, PCMD_PAUSE, PCMD_TOGGLE, PCMD_NEXT, PCMD_PREV, PCMD_SEEK, PCMD_VOLUME, PCMD_MUTE,
    PCMD_STANDBY, PCMD_WAKE, PCMD_TEST_PATTERN, PCMD_LOAD_PROJECT, PCMD_QUIT,
    PCMD_EVENT              /* str = event name for the interactive scripts (remote buttons) */
} PlayerCmd;

typedef struct PlayerRemoteButton { char id[48]; char label[64]; char group[32]; } PlayerRemoteButton;

typedef struct PlayerStatus {
    bool playing, standby, muted, test_pattern;
    bool interactive;
    PlayerRemoteButton buttons[16];      /* declared by the interactive scripts (uw.remote.button) */
    int  nbuttons;
    f64  time, duration;
    int  clip_index, clip_count;
    f32  volume;
    char project[260];
    char title[128];
    f32  fps;
} PlayerStatus;

int  player_run(UwProject *proj, const PlayerOptions *opt);
void player_post(PlayerCmd cmd, f64 value, const char *str);     /* thread safe */
void player_get_status(PlayerStatus *st);                         /* thread safe */

/* Load a project from .uwv/.json/media path (used by the player, kiosk and remote). */
UwProject *player_load_project(const char *path, void **package_out, char *err, size_t errn);

/* Build a quick project from media files (probes each file). */
UwProject *project_from_files(char **paths, int n);

/* Render a single frame of the project at time t to a PNG file. */
int  render_frame_to_png(UwProject *proj, f64 t, const char *out_png, int scale_div);
void render_frame_set_warp(bool on);      /* --warp: the next render_frame_to_png applies the corner correction */

/* The same, without blocking (AI design review): poll once per frame on the main thread until it returns 1.
   The project must outlive the renderer. */
typedef struct OfflineRender OfflineRender;
OfflineRender *offline_render_new(UwProject *proj);
void offline_render_seek(OfflineRender *o, f64 t);
int  offline_render_poll(OfflineRender *o, u8 **rgba, int *w, int *h);   /* 0 waiting, 1 frame (uw_alloc'ed), -1 timed out */
void offline_render_free(OfflineRender *o);

#endif
