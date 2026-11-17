/*
 * Interactive runtime: runs the Lua scripts of a project.
 *
 *   - Interactive components = script layers (UW_LAYER_SCRIPT). Each one is an instance of a script asset with its
 *     own variables; it draws its box (draw(g)) and receives the touches inside it (on_pointer / on_tap).
 *   - Director scripts (UwProject.scripts) run for the whole project: flow control, events, full-canvas drawing.
 *
 * Sandbox: only the base / coroutine / table / string / math / utf8 libraries exist (io, os, package and debug are
 * not even compiled in), there is no binary chunk loading, memory is capped and every callback has a time limit.
 * A script that fails repeatedly is switched off; the video keeps playing.
 *
 * Time: scripts run on the free-running clock (ComposeFrame.t_free), so they do not jump when the video loops.
 */
#ifndef UW_INTERACT_H
#define UW_INTERACT_H

#include "../project/project.h"

#define UW_SCRIPT_API_VERSION 1

typedef struct Interact Interact;

/* What the runtime needs from its host (player / editor preview). */
typedef struct InteractVideo {
    bool playing, waiting;
    f64  time, duration;       /* timeline time */
    int  clip, clip_count;     /* 0-based playlist index, -1 = none */
    i64  loop_count;           /* playlist laps (or laps of a held clip) */
    int  hold;                 /* held clip, -1 = none */
} InteractVideo;

typedef struct InteractHost {
    void *user;
    /* op: play pause toggle seek next prev goto hold release volume mute; numbers in a / b */
    void (*video)(void *user, const char *op, f64 a, f64 b);
    void (*video_status)(void *user, InteractVideo *out);
    void (*sound)(void *user, const char *asset_id, f32 volume);
} InteractHost;

typedef enum InteractMode {
    IX_PASSIVE,     /* editor canvas: scripts draw and animate, but cannot change the project or the video and get no input */
    IX_LIVE,        /* player / interactive preview: everything */
} InteractMode;

/* proj must stay valid while the runtime lives; in live mode scripts change it (give it a copy that is not saved). */
Interact *interact_create(UwProject *proj, const InteractHost *host, InteractMode mode);
void      interact_destroy(Interact *ix);
void      interact_set_project(Interact *ix, UwProject *proj);   /* the editor replaced its project (undo, open) */
InteractMode interact_mode(const Interact *ix);
/* Per frame, before composing: loads / reloads changed scripts, runs timers, update(dt) and video events. */
void      interact_update(Interact *ix, f64 t_free);
/* Fade to black requested by scripts (uw.video.goto with fade): combine with ComposeFrame.black. */
f32       interact_black(const Interact *ix);
/* Input in canvas pixels. phase: 0 down, 1 move, 2 up, 3 cancel. id: pointer id (mouse = 0, touches 1..).
   Returns true when a component took it. */
bool      interact_pointer(Interact *ix, int id, int phase, f32 cx, f32 cy);
void      interact_key(Interact *ix, int vk, bool down);
/* Named event (LAN remote button, uw.emit from another script): data is JSON or NULL. */
void      interact_event(Interact *ix, const char *name, const char *data_json);
/* Number of running instances / instances switched off after errors. */
void      interact_counts(const Interact *ix, int *running, int *failed);

/* State of one component (layer_id) or of every instance of a script (asset_id, layer_id NULL):
   0 not loaded (yet), 1 running, 2 switched off after an error (err = "第 N 行：message"). */
int       interact_status(const Interact *ix, const char *layer_id, const char *asset_id, char *err, size_t errn);

/* Remote buttons declared by the scripts (uw.remote.button). */
typedef struct InteractButton { char id[48]; char label[64]; char group[32]; } InteractButton;
int       interact_buttons(const Interact *ix, InteractButton *out, int max);

/* ---- log (print / uw.log / errors) ------------------------------------------------------------------------------ */
typedef enum IxLogLevel { IX_LOG_INFO, IX_LOG_WARN, IX_LOG_ERROR } IxLogLevel;
typedef struct IxLogEntry {
    f64  t;                    /* uw_time_now() */
    IxLogLevel level;
    char source[64];           /* script name */
    int  line;                 /* 0 = unknown */
    char text[400];
} IxLogEntry;
int       interact_log_count(void);                       /* global log of every runtime (newest last, ring of 256) */
const IxLogEntry *interact_log_get(int i);
void      interact_log_clear(void);
u32       interact_log_serial(void);                      /* increments with every entry */

/* ---- static checks (no runtime needed) ---------------------------------------------------------------------------- */
typedef struct ScriptParam {
    char name[48];
    char type[16];             /* number color text bool choice image sound layer */
    char label[64];
    char options[512];         /* choice: "a|b|c" */
    f64  min, max, step;
    char def_json[256];        /* default value as JSON */
    char hint[160];
} ScriptParam;

typedef struct ScriptInfo {
    bool ok;
    char error[512];           /* "名称:行: 消息" */
    int  error_line;
    char title[64];            /* uw.meta{ name } */
    char description[256];
    char kind[16];             /* "component" / "director" (uw.meta kind) */
    f32  size[2];              /* suggested component size (canvas px), 0 = unknown */
    ScriptParam *params;       /* vec */
} ScriptInfo;
/* Compiles the code and runs its top level in a sandbox to collect uw.meta / uw.param. */
bool      interact_probe(const char *code, const char *name, ScriptInfo *out);
void      script_info_free(ScriptInfo *si);
/* Merge declared defaults with a layer's params JSON: returns malloc'ed JSON object. */
char     *interact_params_with_defaults(const ScriptInfo *si, const char *params_json);

/* Host callbacks that drive a Playback (player, preview, tests). The Playback must outlive the runtime. */
struct Playback;
void      interact_host_for_playback(InteractHost *out, struct Playback *pb);

/* Headless test run (CLI --script-run, AI test_script): runs the project's scripts for `frames` frames at 60 fps
   with scripted input events ("t,down,x,y;t,up,x,y;t,event,name"), renders the last frame when png != NULL.
   Writes a JSON report (errors, log, counts) to *report (malloc'ed). */
int       interact_test_run(UwProject *proj, int frames, const char *events, const char *png, int png_div, char **report);

/* API reference (single source for the docs, uw.d.lua, the AI guide and get_script_api). */
typedef struct IxApiDoc {
    const char *topic;         /* lifecycle draw video layer time event data misc */
    const char *sig;           /* "uw.video.goto(clip, opts)" */
    const char *desc;          /* Chinese */
    const char *lua_type;      /* for uw.d.lua: "fun(clip: integer|string, opts?: table)" ("" = field) */
} IxApiDoc;
int       interact_api_count(void);
const IxApiDoc *interact_api_get(int i);
char     *interact_api_markdown(void);       /* malloc'ed */
char     *interact_api_luadecl(void);        /* malloc'ed uw.d.lua */
char     *interact_ai_guide(void);           /* malloc'ed: self-contained guide for an external chat AI (Markdown) */

#endif
