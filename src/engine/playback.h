/*
 * Playback engine: master clock (audio-driven when a device exists), center playlist
 * players with pre-loading, transitions and gapless single-clip loops.
 *
 * Absolute time (t_abs) increases monotonically while playing; timeline time is
 * t_abs modulo the timeline duration (when the project loops).
 */
#ifndef UW_PLAYBACK_H
#define UW_PLAYBACK_H

#include "../project/project.h"
#include "../compose/compose.h"

typedef struct Playback Playback;

typedef struct PlaybackStatus {
    bool playing;
    bool waiting;          /* buffering after seek / start */
    f64  time;             /* timeline time */
    f64  duration;
    int  clip_index;       /* current center clip (-1 none) */
    i64  iteration;
    bool audio_clock;
    f32  volume;
    bool muted;
    bool ended;            /* a non-looping timeline reached its end */
    int  hold;             /* clip held in a loop by a script, -1 = none */
} PlaybackStatus;

Playback *playback_create(UwProject *proj, bool use_audio, const char *audio_device);
void      playback_destroy(Playback *pb);

/* The project pointer may be replaced (e.g. after undo). media_changed=true rebuilds players. */
void      playback_set_project(Playback *pb, UwProject *proj, bool media_changed);

void      playback_play(Playback *pb);
void      playback_pause(Playback *pb);
void      playback_toggle(Playback *pb);
void      playback_seek(Playback *pb, f64 timeline_t);         /* precise */
void      playback_step_clip(Playback *pb, int delta);          /* next / previous clip (starts it with a cut) */
void      playback_jump(Playback *pb, int clip);               /* to the start of a clip, with a cut */
void      playback_set_volume(Playback *pb, f32 v);
/* Interactive scripts: keep repeating one playlist clip (seamless laps) until released with -1 or a seek.
   The extra tracks (V2.. / A2..) pause while a clip is held. */
void      playback_set_hold(Playback *pb, int clip);
UwProject *playback_project(Playback *pb);
int       playback_hold(Playback *pb);
/* One-shot sound (button clicks, effects): decoded on its own and mixed in. */
bool      playback_play_sound(Playback *pb, const UwAsset *a, f32 volume);
void      playback_set_muted(Playback *pb, bool m);

/* Main thread, once per rendered frame. Returns the timeline time to render. */
f64       playback_update(Playback *pb);

/* Fill the compose input for the time returned by playback_update. */
void      playback_compose_input(Playback *pb, ComposeFrame *out);

void      playback_status(Playback *pb, PlaybackStatus *st);

/* Debug: every open media source (clips incl. preloaded ones, wall videos, BGM). */
typedef struct PlaybackSourceDebug {
    const void *src;           /* identity for rate computation */
    char role[32];
    char file[96];
    MediaInfo  info;
    MediaStats st;
    i64  shown;                /* fresh frames handed to the compositor */
} PlaybackSourceDebug;
int       playback_debug_sources(Playback *pb, PlaybackSourceDebug *out, int max);
bool      playback_all_ready(Playback *pb);   /* current players have frames for the current time */
/* Debug: what playback is still waiting for, as text; returns the number of sources that are not ready. */
int       playback_debug_blockers(Playback *pb, char *out, size_t n);

/* Offline rendering (export): time only moves via playback_manual_* calls. */
void      playback_set_manual(Playback *pb, bool manual);
void      playback_manual_video_time(Playback *pb, f64 t_abs);     /* sets the frame time and syncs players */
bool      playback_manual_video_ready(Playback *pb);               /* all frames for that time decoded     */
bool      playback_manual_audio_ready(Playback *pb, f64 t_abs, int frames);
void      playback_manual_mix(Playback *pb, f64 t_abs, f32 *out, int frames);

/* Absolute -> timeline helpers */
f64       playback_timeline_time(Playback *pb);

#endif
