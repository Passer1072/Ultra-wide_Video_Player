#include "playback.h"
#include "../base/thread.h"
#include "../media/audio_out.h"
#include "../compose/layers.h"

#define MAX_PLAYERS    4
#define PRELOAD_AHEAD  4.0

typedef struct ClipPlayer {
    bool used;
    int  clip_index;
    i64  iteration;
    f64  abs_start;
    f64  dur;
    bool loop_mode;
    UwId clip_id;
    UwId asset_id;
    f64  in, out;
    MediaSource *src;
    int  slot;
    int  frames_shown;
    i64  shown_total;      /* debug: fresh frames handed to the compositor (never reset) */
    f32  volume;
    bool muted;
    UwTransition in_kind, out_kind;
    f64  in_dur, out_dur;
} ClipPlayer;

typedef struct Inst {
    int  clip_index;
    i64  iteration;
    f64  abs_start;
    f64  dur;
    bool loop_mode;
    bool hold;           /* a lap of a held clip: no transitions */
} Inst;

typedef struct AuxPlayer { UwId asset; MediaSource *src; bool used; i64 shown_total; } AuxPlayer;

/* clips of the extra tracks (V2.. overlay videos, A2.. audio) */
#define MAX_TRACK_PLAYERS 12
typedef struct TrackPlayer {
    bool  used;
    UwId  tclip_id, asset_id, track_id;
    i64   iteration;
    f64   abs_start, dur, in, out, start;
    bool  video;               /* on a video track: frames are composed */
    f32   volume, fade_in, fade_out;   /* copies for the audio thread (clip volume x track volume, 0 = muted) */
    MediaSource *src;
} TrackPlayer;

struct Playback {
    AuxPlayer aux[8];
    UwProject *proj;
    UwMutex lock;
    ClipPlayer players[MAX_PLAYERS];
    f64  t_abs;
    f64  t_ref_qpc;
    bool playing, waiting, ended;
    bool audio_clock;
    f64  latency;
    f64  total;
    bool loop;
    bool single_loop;
    f32  volume;
    bool muted;
    f64  render_t, render_qpc;
    bool render_valid;
    f64  wait_since;     /* when the current "buffering" began (0 = not waiting) */
    /* hold (interactive scripts): one clip repeats on its own, lap after lap, until released. Each lap is an
       ordinary clip instance (the next one is pre-loaded), so the repeat is as seamless as a playlist cut. */
    int  hold;           /* clip index, -1 = none */
    f64  cut_at;         /* jump target (t_abs): the clip there starts with a cut, the one before is not shown; < 0 = none */
    f64  hold_base;      /* t_abs where lap 0 starts */
    i64  hold_iter;      /* iteration number of lap 0 (keeps the instance that was already playing) */
    /* one-shot sounds (interactive scripts) */
    MediaSource *fx[8];
    f64  fx_start[8];
    f32  fx_vol[8];
    f64  sys_qpc;
    int  next_slot;
    bool manual;
    bool decode_audio;
    MediaSource *bgm;    /* background music: looping audio over the whole timeline */
    TrackPlayer tracks[MAX_TRACK_PLAYERS];
    UwId bgm_id;
    f64 *starts;     /* vec: clip start times */
    f64 *durs;       /* vec: clip durations   */
};

static bool player_covers(Playback *pb, const struct ClipPlayer *pl, f64 t_abs, f64 *s_out);

/* ---- timing ------------------------------------------------------------------- */
static void rebuild_timing(Playback *pb) {
    UwProject *p = pb->proj;
    uw_vec_clear(pb->starts);
    uw_vec_clear(pb->durs);
    size_t n = uw_vec_len(p->clips);
    for (size_t i = 0; i < n; i++) {
        uw_vec_push(pb->starts, project_clip_start(p, (int)i));
        uw_vec_push(pb->durs, project_clip_duration(p, &p->clips[i]));
    }
    pb->total = project_timeline_duration(p);
    pb->loop = p->loop;
    /* one looping clip plays seamlessly on its own - unless other tracks set the timeline length */
    pb->single_loop = n == 1 && p->loop && uw_vec_len(p->tclips) == 0;
    if (pb->hold >= (int)n) pb->hold = -1;
}

static void clip_transitions(Playback *pb, int i, UwTransition *in_k, f64 *in_d, UwTransition *out_k, f64 *out_d) {
    UwProject *p = pb->proj;
    int n = (int)uw_vec_len(p->clips);
    *in_k = *out_k = UW_TR_CUT;
    *in_d = *out_d = 0;
    if (n == 0) return;
    const UwClip *c = &p->clips[i];
    if (pb->single_loop) {
        if (c->transition == UW_TR_FADE_BLACK) { *in_k = *out_k = UW_TR_FADE_BLACK; *in_d = *out_d = c->transition_dur; }
        return;
    }
    bool has_prev = i > 0 || p->loop;
    bool has_next = i < n - 1 || p->loop;
    if (has_prev) {
        const UwClip *prev = &p->clips[(i - 1 + n) % n];
        *in_k = prev->transition;
        *in_d = prev->transition_dur;
        if (*in_k == UW_TR_CROSSFADE) {
            int pi = (i - 1 + n) % n;
            f64 lim = 0.45 * UW_MIN(pb->durs[pi], pb->durs[i]);
            *in_d = UW_CLAMP(*in_d, 0.0, lim);
        }
    }
    if (has_next) {
        *out_k = c->transition;
        *out_d = c->transition_dur;
        if (*out_k == UW_TR_CROSSFADE) {
            f64 lim = 0.45 * UW_MIN(pb->durs[i], pb->durs[(i + 1) % n]);
            *out_d = UW_CLAMP(*out_d, 0.0, lim);
        }
    }
}

static f32 player_gain(const Playback *pb, const ClipPlayer *p, f64 s) {
    if (p->muted || pb->muted) return 0.0f;
    f64 g = (f64)p->volume * (f64)pb->volume * (f64)pb->proj->master_volume;
    f64 local = p->loop_mode && p->dur > 0 ? fmod(UW_MAX(s, 0.0), p->dur) : s;
    if (p->in_kind == UW_TR_CROSSFADE && p->in_dur > 0 && local < p->in_dur) g *= sin(UW_MAX(local, 0.0) / p->in_dur * UW_PI * 0.5);
    if (p->in_kind == UW_TR_FADE_BLACK && p->in_dur > 0 && local < p->in_dur * 0.5) g *= UW_MAX(local, 0.0) / (p->in_dur * 0.5);
    f64 rem = p->dur - local;
    if (p->out_kind == UW_TR_CROSSFADE && p->out_dur > 0 && rem < p->out_dur) g *= sin(UW_MAX(rem, 0.0) / p->out_dur * UW_PI * 0.5);
    if (p->out_kind == UW_TR_FADE_BLACK && p->out_dur > 0 && rem < p->out_dur * 0.5) g *= UW_MAX(rem, 0.0) / (p->out_dur * 0.5);
    return (f32)UW_CLAMP(g, 0.0, 4.0);
}

/* fades of a track clip at local time s (picture and sound) */
static f64 track_fade(const TrackPlayer *tp, f64 s) {
    f64 f = 1.0;
    if (tp->fade_in > 0.01f && s < tp->fade_in) f *= UW_MAX(s, 0.0) / tp->fade_in;
    f64 rem = tp->dur - s;
    if (tp->fade_out > 0.01f && rem < tp->fade_out) f *= UW_MAX(rem, 0.0) / tp->fade_out;
    return UW_CLAMP(f, 0.0, 1.0);
}

static f32 track_gain(const Playback *pb, const TrackPlayer *tp, f64 s) {
    f64 g = (f64)tp->volume * pb->volume * pb->proj->master_volume * track_fade(tp, s);
    return (f32)UW_CLAMP(g, 0.0, 4.0);
}

/* ---- audio callback ---------------------------------------------------------------- */
static void audio_render(void *user, f32 *out, int frames) {
    Playback *pb = (Playback *)user;
    uw_mutex_lock(&pb->lock);
    if (pb->playing && !pb->waiting) {
        f64 T0 = pb->t_abs;
        f64 dt = (f64)frames / UW_AUDIO_RATE;
        for (int i = 0; i < MAX_PLAYERS; i++) {
            ClipPlayer *p = &pb->players[i];
            if (!p->used || !p->src) continue;
            f64 s0 = T0 - p->abs_start, s1 = s0 + dt;
            if (!p->loop_mode && (s1 <= 0 || s0 >= p->dur)) continue;
            media_audio_mix(p->src, s0, out, frames, player_gain(pb, p, s0), player_gain(pb, p, s1));
        }
        if (pb->bgm && !pb->muted) {
            f32 g = (f32)UW_CLAMP((f64)pb->proj->bgm_volume * pb->volume * pb->proj->master_volume, 0.0, 4.0);
            media_audio_mix(pb->bgm, T0, out, frames, g, g);
        }
        for (int i = 0; i < MAX_TRACK_PLAYERS && !pb->muted; i++) {
            TrackPlayer *tp = &pb->tracks[i];
            if (!tp->used || !tp->src || tp->volume <= 0) continue;
            f64 s0 = T0 - tp->abs_start, s1 = s0 + dt;
            if (s1 <= 0 || s0 >= tp->dur) continue;
            f32 g0 = track_gain(pb, tp, s0), g1 = track_gain(pb, tp, s1);
            media_audio_mix(tp->src, s0, out, frames, g0, g1);
        }
        for (int i = 0; i < 8 && !pb->muted; i++) {
            if (!pb->fx[i]) continue;
            f64 s0 = T0 - pb->fx_start[i];
            f32 g = (f32)UW_CLAMP((f64)pb->fx_vol[i] * pb->volume * pb->proj->master_volume, 0.0, 4.0);
            if (s0 > -0.001) media_audio_mix(pb->fx[i], UW_MAX(s0, 0.0), out, frames, g, g);
        }
        pb->t_abs = T0 + dt;
        if (!pb->loop && pb->hold < 0 && pb->t_abs >= pb->total) {
            pb->t_abs = pb->total;
            pb->playing = false;
            pb->ended = true;
        }
        pb->t_ref_qpc = uw_time_now();
    }
    uw_mutex_unlock(&pb->lock);
}

/* ---- players -------------------------------------------------------------------------- */
static int required_instances(Playback *pb, f64 lo, f64 hi, Inst *out, int max) {
    UwProject *p = pb->proj;
    int n = (int)uw_vec_len(p->clips);
    if (n == 0) return 0;
    if (pb->hold >= 0 && pb->hold < n) {
        f64 D = pb->durs[pb->hold];
        if (D <= 0.02) return 0;
        i64 k0 = (i64)floor((UW_MAX(lo, pb->hold_base) - pb->hold_base) / D);
        int k = 0;
        for (i64 j = k0; j <= k0 + 1 && k < max; j++) {
            f64 s = pb->hold_base + (f64)j * D;
            if (s + D > lo && s < hi) { out[k] = (Inst){ pb->hold, pb->hold_iter + j, s, D, false, true }; k++; }
        }
        return k;
    }
    if (pb->single_loop) {
        out[0].clip_index = 0;
        out[0].iteration = 0;
        out[0].abs_start = 0;
        out[0].dur = pb->durs[0];
        out[0].loop_mode = true;
        return 1;
    }
    int k = 0;
    i64 it0 = pb->loop ? (i64)floor(UW_MAX(lo, 0.0) / pb->total) : 0;
    i64 it1 = pb->loop ? it0 + 1 : 0;
    for (i64 it = it0; it <= it1 && k < max; it++) {
        for (int i = 0; i < n && k < max; i++) {
            f64 s = (f64)it * pb->total + pb->starts[i];
            f64 e = s + pb->durs[i];
            if (pb->cut_at >= 0 && s < pb->cut_at - 1e-6 && e > pb->cut_at + 1e-6) continue;   /* faded out across a jump: not shown */
            bool last = !pb->loop && i == n - 1;
            if ((e > lo || (last && lo >= s)) && s < hi) {
                out[k].clip_index = i;
                out[k].iteration = it;
                out[k].abs_start = s;
                out[k].dur = pb->durs[i];
                out[k].loop_mode = false;
                k++;
            }
        }
    }
    return k;
}

static bool player_matches(Playback *pb, const ClipPlayer *pl, const Inst *in) {
    if (!pl->used || pl->clip_index != in->clip_index || pl->iteration != in->iteration || pl->loop_mode != in->loop_mode)
        return false;
    if ((size_t)in->clip_index >= uw_vec_len(pb->proj->clips)) return false;
    const UwClip *c = &pb->proj->clips[in->clip_index];
    return strcmp(pl->clip_id, c->id) == 0 && strcmp(pl->asset_id, c->asset) == 0 && pl->in == c->in && pl->out == c->out &&
           fabs(pl->abs_start - in->abs_start) < 1e-6;
}

static void player_close(ClipPlayer *pl) {
    if (pl->src) media_close_async(pl->src);
    memset(pl, 0, sizeof *pl);
}

static void player_open(Playback *pb, ClipPlayer *pl, const Inst *in, f64 t_abs) {
    UwProject *p = pb->proj;
    const UwClip *c = &p->clips[in->clip_index];
    const UwAsset *a = project_find_asset(p, c->asset);
    memset(pl, 0, sizeof *pl);
    pl->used = true;
    pl->clip_index = in->clip_index;
    pl->iteration = in->iteration;
    pl->abs_start = in->abs_start;
    pl->dur = in->dur;
    pl->loop_mode = in->loop_mode;
    snprintf(pl->clip_id, UW_ID_LEN, "%s", c->id);
    snprintf(pl->asset_id, UW_ID_LEN, "%s", c->asset);
    pl->in = c->in;
    pl->out = c->out;
    pl->volume = c->volume;
    pl->muted = c->muted;
    pl->slot = pb->next_slot++ & 1;
    clip_transitions(pb, in->clip_index, &pl->in_kind, &pl->in_dur, &pl->out_kind, &pl->out_dur);
    if (in->hold) { pl->in_kind = pl->out_kind = UW_TR_CUT; pl->in_dur = pl->out_dur = 0; }
    if (pb->cut_at >= 0 && fabs(in->abs_start - pb->cut_at) < 1e-6) { pl->in_kind = UW_TR_CUT; pl->in_dur = 0; }
    if (!a) return;
    MediaOpenParams mp = { 0 };
    UwMediaIo io;
    const char *path = NULL;
    if (!asset_media_io(a, &io, &path)) return;
    mp.path = path;
    mp.io = path ? NULL : &io;
    mp.want_video = true;
    mp.want_audio = pb->audio_clock || pb->decode_audio;
    mp.hw_decode = true;
    mp.loop = in->loop_mode;
    mp.range_in = c->in;
    mp.range_out = c->out;
    mp.start_at = UW_MAX(t_abs - in->abs_start, 0.0);
    /* Package-backed assets get their IO from the project layer (M4). */
    pl->src = media_open(&mp);
}

static void sync_players(Playback *pb, f64 lo, f64 hi, f64 t_now) {
    Inst req[MAX_PLAYERS];
    int nreq = required_instances(pb, lo, hi, req, MAX_PLAYERS - 1);
    bool keep[MAX_PLAYERS] = { 0 };
    bool have[MAX_PLAYERS] = { 0 };
    for (int i = 0; i < MAX_PLAYERS; i++) {
        for (int r = 0; r < nreq; r++) {
            if (!have[r] && player_matches(pb, &pb->players[i], &req[r])) { keep[i] = true; have[r] = true; break; }
        }
    }
    uw_mutex_lock(&pb->lock);
    for (int i = 0; i < MAX_PLAYERS; i++)
        if (pb->players[i].used && !keep[i]) player_close(&pb->players[i]);
    uw_mutex_unlock(&pb->lock);
    for (int r = 0; r < nreq; r++) {
        if (have[r]) continue;
        for (int i = 0; i < MAX_PLAYERS; i++) {
            if (pb->players[i].used) continue;
            ClipPlayer tmp;
            player_open(pb, &tmp, &req[r], t_now);
            uw_mutex_lock(&pb->lock);
            pb->players[i] = tmp;
            uw_mutex_unlock(&pb->lock);
            break;
        }
    }
}

/* ---- track players ------------------------------------------------------------------------- */
typedef struct TInst { int tclip; i64 iteration; f64 abs_start, dur; } TInst;

static int required_tracks(Playback *pb, f64 lo, f64 hi, TInst *out, int max) {
    UwProject *p = pb->proj;
    int k = 0;
    if (pb->hold >= 0) return 0;     /* holding one clip: the extra tracks wait (documented) */
    i64 it0 = pb->loop && pb->total > 0 ? (i64)floor(UW_MAX(lo, 0.0) / pb->total) : 0;
    i64 it1 = pb->loop ? it0 + 1 : 0;
    for (i64 it = it0; it <= it1; it++)
        for (size_t i = 0; i < uw_vec_len(p->tclips) && k < max; i++) {
            const UwTrackClip *c = &p->tclips[i];
            const UwTrack *t = project_find_track(p, c->track, NULL);
            if (!t || (t->kind == UW_TRACK_VIDEO && t->hidden && (t->muted || c->muted))) continue;
            f64 s = (f64)it * pb->total + c->start, d = project_tclip_duration(p, c);
            if (s + d > lo && s < hi) out[k++] = (TInst){ (int)i, it, s, d };
        }
    return k;
}

static bool track_matches(Playback *pb, const TrackPlayer *tp, const TInst *in) {
    const UwTrackClip *c = &pb->proj->tclips[in->tclip];
    return tp->used && tp->iteration == in->iteration && !strcmp(tp->tclip_id, c->id) && !strcmp(tp->asset_id, c->asset) &&
           tp->in == c->in && tp->out == c->out && fabs(tp->abs_start - in->abs_start) < 1e-6;
}

/* live parameters (volume, fades, mute) copied for the audio thread */
static void track_params(Playback *pb, TrackPlayer *tp, const UwTrackClip *c) {
    const UwTrack *t = project_find_track(pb->proj, c->track, NULL);
    tp->volume = (c->muted || !t || t->muted) ? 0.0f : c->volume * t->volume;
    tp->fade_in = c->fade_in;
    tp->fade_out = c->fade_out;
    tp->video = t && t->kind == UW_TRACK_VIDEO;
    snprintf(tp->track_id, UW_ID_LEN, "%s", c->track);
}

static void track_open(Playback *pb, TrackPlayer *tp, const TInst *in, f64 t_abs) {
    UwProject *p = pb->proj;
    const UwTrackClip *c = &p->tclips[in->tclip];
    const UwAsset *a = project_find_asset(p, c->asset);
    memset(tp, 0, sizeof *tp);
    tp->used = true;
    tp->iteration = in->iteration;
    tp->abs_start = in->abs_start;
    tp->dur = in->dur;
    tp->in = c->in;
    tp->out = c->out;
    tp->start = c->start;
    snprintf(tp->tclip_id, UW_ID_LEN, "%s", c->id);
    snprintf(tp->asset_id, UW_ID_LEN, "%s", c->asset);
    track_params(pb, tp, c);
    if (!a) return;
    UwMediaIo io;
    const char *path = NULL;
    if (!asset_media_io(a, &io, &path)) return;
    MediaOpenParams mp = { 0 };
    mp.path = path;
    mp.io = path ? NULL : &io;
    mp.want_video = tp->video && a->type != UW_ASSET_AUDIO;
    mp.want_audio = (pb->audio_clock || pb->decode_audio) && a->type != UW_ASSET_IMAGE;
    mp.hw_decode = true;
    mp.range_in = c->in;
    mp.range_out = c->out;
    mp.start_at = UW_CLAMP(t_abs - in->abs_start, 0.0, in->dur);
    tp->src = media_open(&mp);
}

static void track_close(TrackPlayer *tp) {
    if (tp->src) media_close_async(tp->src);
    memset(tp, 0, sizeof *tp);
}

static void sync_tracks(Playback *pb, f64 lo, f64 hi, f64 t_now) {
    TInst req[MAX_TRACK_PLAYERS];
    int nreq = required_tracks(pb, lo, hi, req, MAX_TRACK_PLAYERS);
    bool keep[MAX_TRACK_PLAYERS] = { 0 }, have[MAX_TRACK_PLAYERS] = { 0 };
    for (int i = 0; i < MAX_TRACK_PLAYERS; i++)
        for (int r = 0; r < nreq; r++)
            if (!have[r] && track_matches(pb, &pb->tracks[i], &req[r])) { keep[i] = have[r] = true; break; }
    uw_mutex_lock(&pb->lock);
    for (int i = 0; i < MAX_TRACK_PLAYERS; i++) {
        if (pb->tracks[i].used && !keep[i]) track_close(&pb->tracks[i]);
        else if (keep[i]) {   /* volume / fades / mute may have changed */
            UwTrackClip *c = project_find_tclip(pb->proj, pb->tracks[i].tclip_id, NULL);
            if (c) track_params(pb, &pb->tracks[i], c);
        }
    }
    uw_mutex_unlock(&pb->lock);
    for (int r = 0; r < nreq; r++) {
        if (have[r]) continue;
        for (int i = 0; i < MAX_TRACK_PLAYERS; i++) {
            if (pb->tracks[i].used) continue;
            TrackPlayer tmp;
            track_open(pb, &tmp, &req[r], t_now);
            uw_mutex_lock(&pb->lock);
            pb->tracks[i] = tmp;
            uw_mutex_unlock(&pb->lock);
            break;
        }
    }
}

static bool track_covers(const TrackPlayer *tp, f64 t_abs, f64 *s) {
    if (!tp->used) return false;
    *s = t_abs - tp->abs_start;
    return *s >= -1e-6 && *s < tp->dur;
}

/* wall background videos and video layers: muted, looping, slaved to the timeline */
static void sync_aux(Playback *pb) {
    UwProject *p = pb->proj;
    UwId need[8];
    int nn = 0;
    /* the wall videos of every scene: a scene must be ready the moment its clip starts */
    for (int sw = 0; sw < UW_MAX(project_scene_count(p), 1) * UW_REGION_COUNT; sw++) {
        const UwWall *wall = &project_scene_walls(p, sw / UW_REGION_COUNT)[sw % UW_REGION_COUNT];
        const char *ids[64];
        int k = 0;
        if (wall->bg.type == UW_BG_VIDEO && wall->bg.asset[0]) ids[k++] = wall->bg.asset;
        for (size_t i = 0; i < uw_vec_len(wall->layers) && k < 64; i++)
            if (wall->layers[i].type == UW_LAYER_VIDEO && wall->layers[i].visible && wall->layers[i].asset[0]) ids[k++] = wall->layers[i].asset;
        for (int i = 0; i < k && nn < 8; i++) {
            const UwAsset *a = project_find_asset(p, ids[i]);
            if (!a || a->type != UW_ASSET_VIDEO) continue;
            bool dup = false;
            for (int j = 0; j < nn; j++) if (!strcmp(need[j], ids[i])) dup = true;
            if (!dup) snprintf(need[nn++], UW_ID_LEN, "%s", ids[i]);
        }
    }
    for (int i = 0; i < 8; i++) {
        AuxPlayer *ap = &pb->aux[i];
        if (!ap->used) continue;
        bool keep = false;
        for (int j = 0; j < nn; j++) if (!strcmp(need[j], ap->asset)) keep = true;
        if (!keep) { media_close_async(ap->src); memset(ap, 0, sizeof *ap); }
    }
    for (int j = 0; j < nn; j++) {
        bool have = false;
        for (int i = 0; i < 8; i++) if (pb->aux[i].used && !strcmp(pb->aux[i].asset, need[j])) have = true;
        if (have) continue;
        for (int i = 0; i < 8; i++) {
            if (pb->aux[i].used) continue;
            const UwAsset *a = project_find_asset(p, need[j]);
            UwMediaIo io;
            const char *path = NULL;
            if (!asset_media_io(a, &io, &path)) break;
            MediaOpenParams mp = { 0 };
            mp.path = path;
            mp.io = path ? NULL : &io;
            mp.want_video = true;
            mp.hw_decode = true;
            mp.loop = true;
            mp.start_at = UW_MAX(pb->render_t, 0.0);
            pb->aux[i].src = media_open(&mp);
            pb->aux[i].used = true;
            snprintf(pb->aux[i].asset, UW_ID_LEN, "%s", need[j]);
            break;
        }
    }
}

static void sync_bgm(Playback *pb) {
    const char *want = pb->proj->bgm_asset;
    bool audio = pb->audio_clock || pb->decode_audio;
    if (pb->bgm && (!audio || !want[0] || strcmp(pb->bgm_id, want))) {
        uw_mutex_lock(&pb->lock);
        MediaSource *old = pb->bgm;
        pb->bgm = NULL;
        pb->bgm_id[0] = 0;
        uw_mutex_unlock(&pb->lock);
        media_close_async(old);
    }
    if (pb->bgm || !audio || !want[0]) return;
    const UwAsset *a = project_find_asset(pb->proj, want);
    if (!a || (a->type != UW_ASSET_AUDIO && a->type != UW_ASSET_VIDEO)) return;
    UwMediaIo io;
    const char *path = NULL;
    if (!asset_media_io(a, &io, &path)) return;
    MediaOpenParams mp = { 0 };
    mp.path = path;
    mp.io = path ? NULL : &io;
    mp.want_audio = true;
    mp.loop = true;
    mp.start_at = UW_MAX(pb->render_t, 0.0);
    MediaSource *src = media_open(&mp);
    uw_mutex_lock(&pb->lock);
    pb->bgm = src;
    snprintf(pb->bgm_id, UW_ID_LEN, "%s", want);
    uw_mutex_unlock(&pb->lock);
}

static void close_all(Playback *pb) {
    uw_mutex_lock(&pb->lock);
    for (int i = 0; i < MAX_PLAYERS; i++) if (pb->players[i].used) player_close(&pb->players[i]);
    for (int i = 0; i < MAX_TRACK_PLAYERS; i++) if (pb->tracks[i].used) track_close(&pb->tracks[i]);
    uw_mutex_unlock(&pb->lock);
}

/* ---- public ------------------------------------------------------------------------------ */
Playback *playback_create(UwProject *proj, bool use_audio, const char *audio_device) {
    Playback *pb = UW_NEW(Playback);
    pb->proj = proj;
    pb->volume = 1.0f;
    pb->hold = -1;
    pb->cut_at = -1;
    rebuild_timing(pb);
    pb->sys_qpc = uw_time_now();
    if (use_audio && audio_out_start(audio_render, pb, audio_device)) {
        pb->audio_clock = true;
        pb->latency = audio_out_latency();
    }
    sync_players(pb, 0, PRELOAD_AHEAD, 0);
    sync_tracks(pb, 0, PRELOAD_AHEAD, 0);
    sync_aux(pb);
    sync_bgm(pb);
    return pb;
}

void playback_destroy(Playback *pb) {
    if (!pb) return;
    if (pb->audio_clock) audio_out_stop();
    close_all(pb);
    for (int i = 0; i < 8; i++) if (pb->aux[i].used) media_close_async(pb->aux[i].src);
    if (pb->bgm) media_close_async(pb->bgm);
    for (int i = 0; i < 8; i++) if (pb->fx[i]) media_close_async(pb->fx[i]);
    uw_vec_free(pb->starts);
    uw_vec_free(pb->durs);
    uw_free(pb);
}

static f64 to_timeline(Playback *pb, f64 t_abs) {
    if (pb->hold >= 0 && pb->hold < (int)uw_vec_len(pb->durs)) {
        f64 D = pb->durs[pb->hold];
        return pb->starts[pb->hold] + (D > 0 ? fmod(UW_MAX(t_abs - pb->hold_base, 0.0), D) : 0);
    }
    if (pb->single_loop) {
        f64 len = pb->durs[0];
        return len > 0 ? fmod(UW_MAX(t_abs, 0.0), len) : 0;
    }
    if (pb->loop && pb->total > 0) return fmod(UW_MAX(t_abs, 0.0), pb->total);
    return UW_CLAMP(t_abs, 0.0, pb->total);
}

f64 playback_timeline_time(Playback *pb) { return to_timeline(pb, pb->render_t); }

void playback_set_project(Playback *pb, UwProject *proj, bool media_changed) {
    f64 tl = to_timeline(pb, pb->render_t);
    pb->proj = proj;
    uw_mutex_lock(&pb->lock);
    rebuild_timing(pb);
    uw_mutex_unlock(&pb->lock);
    sync_aux(pb);
    sync_bgm(pb);
    if (media_changed) {
        close_all(pb);
        playback_seek(pb, UW_MIN(tl, pb->total));
        return;
    }
    /* update cheap per-clip parameters in place */
    uw_mutex_lock(&pb->lock);
    for (int i = 0; i < MAX_PLAYERS; i++) {
        ClipPlayer *pl = &pb->players[i];
        if (!pl->used) continue;
        int idx = -1;
        UwClip *c = project_find_clip(proj, pl->clip_id, &idx);
        if (!c) continue;
        pl->clip_index = idx;
        pl->volume = c->volume;
        pl->muted = c->muted;
        clip_transitions(pb, idx, &pl->in_kind, &pl->in_dur, &pl->out_kind, &pl->out_dur);
    }
    uw_mutex_unlock(&pb->lock);
}

void playback_play(Playback *pb) {
    uw_mutex_lock(&pb->lock);
    if (pb->ended || (!pb->loop && pb->hold < 0 && pb->t_abs >= pb->total - 1e-3)) {
        uw_mutex_unlock(&pb->lock);
        playback_seek(pb, 0);
        uw_mutex_lock(&pb->lock);
    }
    pb->playing = true;
    pb->ended = false;
    pb->waiting = true;
    pb->t_ref_qpc = uw_time_now();
    uw_mutex_unlock(&pb->lock);
    pb->render_valid = false;
}

void playback_pause(Playback *pb) {
    uw_mutex_lock(&pb->lock);
    pb->playing = false;
    pb->waiting = false;
    /* resume exactly at what was on screen */
    pb->t_abs = pb->render_t;
    uw_mutex_unlock(&pb->lock);
    for (int i = 0; i < MAX_PLAYERS; i++) {
        ClipPlayer *pl = &pb->players[i];
        if (pl->used && pl->src) {
            f64 s = pb->render_t - pl->abs_start;
            if (s >= 0 && (pl->loop_mode || s < pl->dur)) media_seek(pl->src, s, true);
        }
    }
    for (int i = 0; i < MAX_TRACK_PLAYERS; i++) {
        TrackPlayer *tp = &pb->tracks[i];
        f64 s;
        if (tp->src && track_covers(tp, pb->render_t, &s)) media_seek(tp->src, s, true);
    }
}

void playback_toggle(Playback *pb) {
    if (pb->playing) playback_pause(pb); else playback_play(pb);
}

void playback_seek(Playback *pb, f64 t) {
    if (t < 0) t = 0;
    f64 newabs;
    pb->hold = -1;                 /* navigating ends a hold */
    pb->cut_at = -1;
    uw_mutex_lock(&pb->lock);
    if (pb->single_loop) {
        f64 len = pb->durs[0];
        if (t >= len) t = len - 1e-3;
        f64 k = floor(UW_MAX(pb->t_abs, 0.0) / len);
        newabs = k * len + t;
    } else {
        if (t >= pb->total) t = pb->total - 1e-3;
        f64 k = pb->loop ? floor(UW_MAX(pb->t_abs, 0.0) / pb->total) : 0;
        newabs = k * pb->total + t;
    }
    pb->t_abs = newabs;
    pb->waiting = pb->playing;
    pb->ended = false;
    pb->t_ref_qpc = uw_time_now();
    uw_mutex_unlock(&pb->lock);
    pb->render_t = newabs;
    pb->render_valid = false;
    for (int i = 0; i < MAX_PLAYERS; i++) {
        ClipPlayer *pl = &pb->players[i];
        if (!pl->used || !pl->src) continue;
        f64 s = newabs - pl->abs_start;
        if (pl->loop_mode || (s > -0.001 && s < pl->dur)) {
            media_seek(pl->src, UW_MAX(s, 0.0), true);
            pl->frames_shown = 0;
        } else if (s < 0) {
            media_seek(pl->src, 0, true);
            pl->frames_shown = 0;
        }
    }
    sync_players(pb, newabs - 0.05, newabs + PRELOAD_AHEAD, newabs);
    for (int i = 0; i < MAX_TRACK_PLAYERS; i++) {
        TrackPlayer *tp = &pb->tracks[i];
        if (!tp->used || !tp->src) continue;
        f64 s = newabs - tp->abs_start;
        media_seek(tp->src, UW_CLAMP(s, 0.0, tp->dur), true);
    }
    sync_tracks(pb, newabs - 0.05, newabs + PRELOAD_AHEAD, newabs);
    for (int i = 0; i < 8; i++) if (pb->aux[i].used && pb->aux[i].src) media_seek(pb->aux[i].src, newabs, true);
    if (pb->bgm) media_seek(pb->bgm, newabs, true);
}

void playback_jump(Playback *pb, int clip) {
    int n = (int)uw_vec_len(pb->proj->clips);
    if (clip < 0 || clip >= n) return;
    playback_seek(pb, project_clip_start(pb->proj, clip));
    /* the clip starts clean: no cross-fade from the one before it */
    for (int i = 0; i < MAX_PLAYERS; i++) if (pb->players[i].used) player_close(&pb->players[i]);
    pb->cut_at = pb->t_abs;
    sync_players(pb, pb->t_abs - 0.05, pb->t_abs + PRELOAD_AHEAD, pb->t_abs);
}

void playback_step_clip(Playback *pb, int delta) {
    int n = (int)uw_vec_len(pb->proj->clips);
    if (n == 0) return;
    PlaybackStatus st;
    playback_status(pb, &st);
    int i = st.clip_index < 0 ? 0 : st.clip_index;
    i = ((i + delta) % n + n) % n;
    playback_jump(pb, i);
}

void playback_set_manual(Playback *pb, bool manual) {
    if (manual && !pb->decode_audio) {
        /* reopen players so they decode audio even without an output device */
        pb->decode_audio = true;
        close_all(pb);
        sync_bgm(pb);    /* exports mix the background music too */
    }
    pb->manual = manual;
    if (manual) { pb->playing = true; pb->waiting = false; }
}

void playback_manual_video_time(Playback *pb, f64 t) {
    pb->render_t = t;
    pb->render_valid = true;
    sync_players(pb, t - 0.05, t + PRELOAD_AHEAD, t);
    sync_tracks(pb, t - 0.05, t + PRELOAD_AHEAD, t);
}

bool playback_manual_video_ready(Playback *pb) {
    f64 t = pb->render_t;
    for (int i = 0; i < 8; i++) if (pb->aux[i].used && pb->aux[i].src && !media_frame_ready(pb->aux[i].src, t)) return false;
    for (int i = 0; i < MAX_PLAYERS; i++) {
        f64 s;
        if (!player_covers(pb, &pb->players[i], t, &s)) continue;
        if (pb->players[i].src && !media_frame_ready(pb->players[i].src, pb->players[i].loop_mode ? s : UW_MIN(s, pb->players[i].dur - 0.001))) return false;
    }
    for (int i = 0; i < MAX_TRACK_PLAYERS; i++) {
        TrackPlayer *tp = &pb->tracks[i];
        f64 s;
        if (tp->video && tp->src && track_covers(tp, t, &s) && !media_frame_ready(tp->src, UW_MIN(s, tp->dur - 0.001))) return false;
    }
    return true;
}

bool playback_manual_audio_ready(Playback *pb, f64 t, int frames) {
    f64 t1 = t + (f64)frames / UW_AUDIO_RATE;
    for (int i = 0; i < MAX_PLAYERS; i++) {
        ClipPlayer *p = &pb->players[i];
        if (!p->used || !p->src) continue;
        f64 s0 = t - p->abs_start, s1 = t1 - p->abs_start;
        if (!p->loop_mode && (s1 <= 0 || s0 >= p->dur)) continue;
        if (!media_audio_ready(p->src, p->loop_mode ? s1 : UW_MIN(s1, p->dur))) return false;
    }
    if (pb->bgm && !media_audio_ready(pb->bgm, t1)) return false;
    for (int i = 0; i < MAX_TRACK_PLAYERS; i++) {
        TrackPlayer *tp = &pb->tracks[i];
        if (!tp->used || !tp->src || tp->volume <= 0) continue;
        f64 s0 = t - tp->abs_start, s1 = t1 - tp->abs_start;
        if (s1 <= 0 || s0 >= tp->dur) continue;
        if (!media_audio_ready(tp->src, UW_MIN(s1, tp->dur))) return false;
    }
    return true;
}

void playback_manual_mix(Playback *pb, f64 t, f32 *out, int frames) {
    memset(out, 0, sizeof(f32) * 2 * (size_t)frames);
    uw_mutex_lock(&pb->lock);
    pb->t_abs = t;
    pb->playing = true;
    pb->waiting = false;
    uw_mutex_unlock(&pb->lock);
    audio_render(pb, out, frames);
}

void playback_set_hold(Playback *pb, int clip) {
    int n = (int)uw_vec_len(pb->proj->clips);
    if (clip >= n) clip = -1;
    if (clip == pb->hold) return;
    if (clip < 0) {
        /* release: carry on in the playlist from where the held clip is now */
        f64 tl = to_timeline(pb, pb->render_t);
        pb->hold = -1;
        playback_seek(pb, tl);
        return;
    }
    /* the clip is playing right now: its instance becomes lap 0, so nothing has to reopen */
    ClipPlayer *cur = NULL;
    for (int i = 0; i < MAX_PLAYERS; i++) {
        f64 s;
        if (pb->players[i].clip_index == clip && player_covers(pb, &pb->players[i], pb->render_t, &s)) { cur = &pb->players[i]; break; }
    }
    uw_mutex_lock(&pb->lock);
    static i64 hold_serial = 1;
    if (cur) {
        pb->hold_base = cur->abs_start;
        pb->hold_iter = cur->iteration;
        cur->in_kind = cur->out_kind = UW_TR_CUT;
        cur->in_dur = cur->out_dur = 0;
    } else {
        /* another clip: start it from its beginning now */
        pb->hold_base = pb->t_abs;
        pb->hold_iter = (hold_serial++) << 32;
        pb->waiting = pb->playing;
        pb->t_ref_qpc = uw_time_now();
    }
    pb->hold = clip;
    pb->ended = false;
    uw_mutex_unlock(&pb->lock);
    if (!cur) {
        pb->render_t = pb->t_abs;
        pb->render_valid = false;
    }
    sync_players(pb, pb->t_abs - 0.05, pb->t_abs + PRELOAD_AHEAD, pb->t_abs);
    sync_tracks(pb, pb->t_abs - 0.05, pb->t_abs + PRELOAD_AHEAD, pb->t_abs);
}

int playback_hold(Playback *pb) { return pb->hold; }
UwProject *playback_project(Playback *pb) { return pb->proj; }

bool playback_play_sound(Playback *pb, const UwAsset *a, f32 volume) {
    if (!a || !(pb->audio_clock || pb->decode_audio)) return false;
    UwMediaIo io;
    const char *path = NULL;
    if (!asset_media_io(a, &io, &path)) return false;
    MediaOpenParams mp = { 0 };
    mp.path = path;
    mp.io = path ? NULL : &io;
    mp.want_audio = true;
    MediaSource *src = media_open(&mp);
    if (!src) return false;
    uw_mutex_lock(&pb->lock);
    int slot = -1;
    f64 oldest = 1e300;
    for (int i = 0; i < 8; i++) {
        if (!pb->fx[i]) { slot = i; break; }
        if (pb->fx_start[i] < oldest) { oldest = pb->fx_start[i]; slot = i; }
    }
    MediaSource *old = pb->fx[slot];
    pb->fx[slot] = src;
    pb->fx_start[slot] = pb->t_abs + 0.03;      /* a moment to decode the first samples */
    pb->fx_vol[slot] = UW_CLAMP(volume, 0.0f, 2.0f);
    uw_mutex_unlock(&pb->lock);
    if (old) media_close_async(old);
    return true;
}

static void reap_sounds(Playback *pb) {
    for (int i = 0; i < 8; i++) {
        if (!pb->fx[i]) continue;
        f64 s = pb->t_abs - pb->fx_start[i];
        if (s > 0.2 && media_finished(pb->fx[i], s)) {
            uw_mutex_lock(&pb->lock);
            MediaSource *m = pb->fx[i];
            pb->fx[i] = NULL;
            uw_mutex_unlock(&pb->lock);
            media_close_async(m);
        }
    }
}

void playback_set_volume(Playback *pb, f32 v) { pb->volume = UW_CLAMP(v, 0.0f, 2.0f); }
void playback_set_muted(Playback *pb, bool m) { pb->muted = m; }

static bool player_covers(Playback *pb, const struct ClipPlayer *pl, f64 t_abs, f64 *s_out);

/* every source needed right now is open and has a picture (sound may still be missing) */
static bool pictures_ready(Playback *pb) {
    bool op, v, a;
    for (int i = 0; i < 8; i++)
        if (pb->aux[i].used && pb->aux[i].src) { media_ready_detail(pb->aux[i].src, &op, &v, &a); if (!op || !v) return false; }
    for (int i = 0; i < MAX_PLAYERS; i++) {
        ClipPlayer *pl = &pb->players[i];
        f64 s;
        if (!player_covers(pb, pl, pb->t_abs, &s) || !pl->src) continue;
        media_ready_detail(pl->src, &op, &v, &a);
        if (!op || !v) return false;
    }
    for (int i = 0; i < MAX_TRACK_PLAYERS; i++) {
        TrackPlayer *tp = &pb->tracks[i];
        f64 s;
        if (!tp->src || !track_covers(tp, pb->t_abs, &s)) continue;
        media_ready_detail(tp->src, &op, &v, &a);
        if (!op || !v) return false;
    }
    return true;
}

f64 playback_update(Playback *pb) {
    if (pb->manual) return to_timeline(pb, pb->render_t);
    f64 now = uw_time_now();
    uw_mutex_lock(&pb->lock);
    bool running = pb->playing && !pb->waiting;
    if (!pb->audio_clock && running) {
        pb->t_abs += now - pb->sys_qpc;
        if (!pb->loop && pb->hold < 0 && pb->t_abs >= pb->total) { pb->t_abs = pb->total; pb->playing = false; pb->ended = true; }
    }
    pb->sys_qpc = now;
    f64 T = pb->t_abs, tref = pb->t_ref_qpc;
    running = pb->playing && !pb->waiting;
    uw_mutex_unlock(&pb->lock);

    f64 est = T;
    if (running && pb->audio_clock) est = T - pb->latency + UW_MIN(now - tref, 0.1);
    if (!running || !pb->render_valid) {
        if (!running) pb->render_t = T;
        else pb->render_t = est;
        pb->render_valid = running;
    } else {
        f64 pred = pb->render_t + (now - pb->render_qpc);
        f64 err = est - pred;
        if (fabs(err) > 0.12) pred = est; else pred += err * 0.08;
        if (pred < pb->render_t) pred = pb->render_t;
        pb->render_t = pred;
    }
    pb->render_qpc = now;

    sync_players(pb, UW_MIN(pb->render_t, T) - 0.05, UW_MAX(pb->render_t, T) + PRELOAD_AHEAD, T);
    sync_tracks(pb, UW_MIN(pb->render_t, T) - 0.05, UW_MAX(pb->render_t, T) + PRELOAD_AHEAD, T);
    reap_sounds(pb);
    if (pb->cut_at >= 0 && pb->render_t > pb->cut_at + PRELOAD_AHEAD + 1.0) pb->cut_at = -1;

    if (pb->playing && pb->waiting) {
        bool ready = playback_all_ready(pb);
        if (!ready) {
            /* never wait forever: with every picture there, missing sound may hold playback back for a moment only;
               a source that is still opening (slow disk) gets a little longer. It joins in when its data arrives. */
            if (pb->wait_since <= 0) pb->wait_since = now;
            f64 waited = now - pb->wait_since;
            if (waited > (pictures_ready(pb) ? 1.0 : 4.0)) {
                char why[300];
                playback_debug_blockers(pb, why, sizeof why);
                UW_LOGW("playback: started without waiting any longer (%.1f s) for: %s", waited, why);
                ready = true;
            }
        }
        if (ready) {
            uw_mutex_lock(&pb->lock);
            pb->waiting = false;
            pb->t_ref_qpc = uw_time_now();
            uw_mutex_unlock(&pb->lock);
            pb->render_valid = false;
            pb->wait_since = 0;
        }
    } else pb->wait_since = 0;
    return to_timeline(pb, pb->render_t);
}

static bool player_covers(Playback *pb, const ClipPlayer *pl, f64 t_abs, f64 *s_out) {
    if (!pl->used) return false;
    f64 s = t_abs - pl->abs_start;
    *s_out = s;
    if (pl->loop_mode) return true;
    bool last = !pb->loop && pl->clip_index == (int)uw_vec_len(pb->proj->clips) - 1;
    return s >= -1e-6 && (s < pl->dur || (last && s < pl->dur + 0.25));
}

bool playback_all_ready(Playback *pb) {
    for (int i = 0; i < 8; i++) if (pb->aux[i].used && pb->aux[i].src && !media_ready(pb->aux[i].src)) return false;
    for (int i = 0; i < MAX_PLAYERS; i++) {
        ClipPlayer *pl = &pb->players[i];
        f64 s;
        if (!player_covers(pb, pl, pb->t_abs, &s)) continue;
        if (pl->src && !media_ready(pl->src)) return false;
    }
    for (int i = 0; i < MAX_TRACK_PLAYERS; i++) {
        TrackPlayer *tp = &pb->tracks[i];
        f64 s;
        if (tp->src && track_covers(tp, pb->t_abs, &s) && !media_ready(tp->src)) return false;
    }
    return true;
}

/* What playback is waiting for, as text ("clip 1: no picture; track A2: no sound"). Returns the number of blockers. */
int playback_debug_blockers(Playback *pb, char *out, size_t n) {
    int count = 0;
    size_t len = 0;
    if (n) out[0] = 0;
#define BLOCKER(role, idx, src) do { \
        bool op_, v_, a_; \
        media_ready_detail(src, &op_, &v_, &a_); \
        if (!(op_ && v_ && a_)) { \
            count++; \
            if (len < n) len += (size_t)snprintf(out + len, n - len, "%s%s %d: %s", len ? "; " : "", role, idx, \
                                                !op_ ? "still opening" : (!v_ && !a_) ? "no picture, no sound" : !v_ ? "no picture" : "no sound"); \
        } } while (0)
    for (int i = 0; i < 8; i++) if (pb->aux[i].used && pb->aux[i].src) BLOCKER("wall video", i, pb->aux[i].src);
    for (int i = 0; i < MAX_PLAYERS; i++) {
        ClipPlayer *pl = &pb->players[i];
        f64 s;
        if (player_covers(pb, pl, pb->t_abs, &s) && pl->src) BLOCKER("clip", pl->clip_index + 1, pl->src);
    }
    for (int i = 0; i < MAX_TRACK_PLAYERS; i++) {
        TrackPlayer *tp = &pb->tracks[i];
        f64 s;
        if (tp->src && track_covers(tp, pb->t_abs, &s)) BLOCKER(tp->video ? "overlay clip" : "audio clip", i, tp->src);
    }
#undef BLOCKER
    return count;
}

void playback_compose_input(Playback *pb, ComposeFrame *out) {
    memset(out, 0, sizeof *out);
    out->proj = pb->proj;
    out->t = to_timeline(pb, pb->render_t);
    out->t_free = UW_MAX(pb->render_t, 0.0);
    if (pb->hold >= 0 && pb->hold < (int)uw_vec_len(pb->durs) && pb->durs[pb->hold] > 0) {
        out->iteration = 1 + (i64)floor(UW_MAX(pb->render_t - pb->hold_base, 0.0) / pb->durs[pb->hold]);
    } else {
        f64 period = pb->single_loop ? (uw_vec_len(pb->durs) ? pb->durs[0] : 0) : pb->total;
        out->iteration = (pb->loop && period > 0) ? (i64)floor(UW_MAX(pb->render_t, 0.0) / period) : 0;
    }
    int order[MAX_PLAYERS], n = 0;
    f64 svals[MAX_PLAYERS];
    for (int i = 0; i < MAX_PLAYERS; i++) {
        f64 s;
        if (player_covers(pb, &pb->players[i], pb->render_t, &s)) { order[n] = i; svals[i] = s; n++; }
    }
    /* sort by start (outgoing first) */
    for (int a = 0; a < n; a++)
        for (int b = a + 1; b < n; b++)
            if (pb->players[order[b]].abs_start < pb->players[order[a]].abs_start) { int t = order[a]; order[a] = order[b]; order[b] = t; }
    if (n > 2) { order[0] = order[n - 2]; order[1] = order[n - 1]; n = 2; }
    f32 black = 0;
    for (int k = 0; k < n; k++) {
        ClipPlayer *pl = &pb->players[order[k]];
        f64 s = svals[order[k]];
        ComposeClip *cc = &out->clips[out->nclips];
        if ((size_t)pl->clip_index >= uw_vec_len(pb->proj->clips)) continue;
        cc->clip = &pb->proj->clips[pl->clip_index];
        bool fresh = false;
        cc->frame = pl->src ? media_video_frame(pl->src, s, &fresh) : NULL;
        if (cc->frame && fresh) {
            cc->reset_history = pl->frames_shown == 0;
            pl->frames_shown++;
            pl->shown_total++;
        }
        cc->slot = pl->slot;
        f64 local = pl->loop_mode && pl->dur > 0 ? fmod(UW_MAX(s, 0.0), pl->dur) : s;
        f32 op = 1.0f;
        if (pl->in_kind == UW_TR_CROSSFADE && pl->in_dur > 0 && local < pl->in_dur && k > 0) op = (f32)(UW_MAX(local, 0.0) / pl->in_dur);
        cc->opacity = op;
        cc->local = (f32)UW_MAX(local, 0.0);
        cc->crossfade = op < 1.0f;
        if (pl->in_kind == UW_TR_FADE_BLACK && pl->in_dur > 0 && local < pl->in_dur * 0.5)
            black = UW_MAX(black, (f32)(1.0 - UW_MAX(local, 0.0) / (pl->in_dur * 0.5)));
        f64 rem = pl->dur - local;
        if (pl->out_kind == UW_TR_FADE_BLACK && pl->out_dur > 0 && rem < pl->out_dur * 0.5)
            black = UW_MAX(black, (f32)(1.0 - UW_MAX(rem, 0.0) / (pl->out_dur * 0.5)));
        out->nclips++;
    }
    out->black = black;
    for (int i = 0; i < 8; i++) {
        AuxPlayer *ap = &pb->aux[i];
        if (!ap->used || !ap->src || out->naux >= 8) continue;
        out->aux[out->naux].asset = ap->asset;
        bool fresh = false;
        out->aux[out->naux].frame = media_video_frame(ap->src, UW_MAX(pb->render_t, 0.0), &fresh);
        if (fresh) ap->shown_total++;
        out->naux++;
    }
    /* overlay videos: in track order (V2 at the bottom), then by start */
    for (size_t ti = 0; ti < uw_vec_len(pb->proj->tracks); ti++) {
        const UwTrack *tr = &pb->proj->tracks[ti];
        if (tr->kind != UW_TRACK_VIDEO || tr->hidden) continue;
        for (int i = 0; i < MAX_TRACK_PLAYERS && out->noverlays < 8; i++) {
            TrackPlayer *tp = &pb->tracks[i];
            f64 s;
            if (!tp->video || !tp->src || strcmp(tp->track_id, tr->id) || !track_covers(tp, pb->render_t, &s)) continue;
            const UwTrackClip *c = project_find_tclip(pb->proj, tp->tclip_id, NULL);
            if (!c) continue;
            const VideoFrame *f = media_video_frame(tp->src, s, NULL);
            if (!f) continue;
            out->overlays[out->noverlays].clip = c;
            out->overlays[out->noverlays].frame = f;
            out->overlays[out->noverlays].opacity = (f32)(c->opacity * track_fade(tp, s));
            out->noverlays++;
        }
    }
}

static void dbg_fill(PlaybackSourceDebug *d, MediaSource *src, const UwProject *p, const char *asset_id, i64 shown) {
    d->src = src;
    const UwAsset *a = project_find_asset(p, asset_id);
    snprintf(d->file, sizeof d->file, "%s", a && a->name ? a->name : asset_id);
    const MediaInfo *mi = media_info(src);
    if (mi) d->info = *mi;
    media_stats(src, &d->st);
    d->shown = d->st.presented;
    UW_UNUSED(shown);
}

int playback_debug_sources(Playback *pb, PlaybackSourceDebug *out, int max) {
    int n = 0;
    for (int i = 0; i < MAX_PLAYERS && n < max; i++) {
        ClipPlayer *pl = &pb->players[i];
        if (!pl->used || !pl->src) continue;
        PlaybackSourceDebug *d = &out[n++];
        memset(d, 0, sizeof *d);
        snprintf(d->role, sizeof d->role, "片段 %d%s", pl->clip_index + 1, player_covers(pb, pl, pb->render_t, &(f64){ 0 }) ? "" : " (预加载)");
        dbg_fill(d, pl->src, pb->proj, pl->asset_id, pl->shown_total);
    }
    for (int i = 0; i < 8 && n < max; i++) {
        AuxPlayer *ap = &pb->aux[i];
        if (!ap->used || !ap->src) continue;
        PlaybackSourceDebug *d = &out[n++];
        memset(d, 0, sizeof *d);
        snprintf(d->role, sizeof d->role, "墙面视频");
        dbg_fill(d, ap->src, pb->proj, ap->asset, ap->shown_total);
    }
    for (int i = 0; i < MAX_TRACK_PLAYERS && n < max; i++) {
        TrackPlayer *tp = &pb->tracks[i];
        if (!tp->used || !tp->src) continue;
        const UwTrack *t = project_find_track(pb->proj, tp->track_id, NULL);
        PlaybackSourceDebug *d = &out[n++];
        memset(d, 0, sizeof *d);
        snprintf(d->role, sizeof d->role, "%s 轨", t ? project_track_label(pb->proj, t) : "?");
        dbg_fill(d, tp->src, pb->proj, tp->asset_id, 0);
    }
    if (pb->bgm && n < max) {
        PlaybackSourceDebug *d = &out[n++];
        memset(d, 0, sizeof *d);
        snprintf(d->role, sizeof d->role, "背景音乐");
        dbg_fill(d, pb->bgm, pb->proj, pb->bgm_id, 0);
    }
    return n;
}

void playback_status(Playback *pb, PlaybackStatus *st) {
    memset(st, 0, sizeof *st);
    st->playing = pb->playing;
    st->waiting = pb->waiting;
    st->time = to_timeline(pb, pb->render_t);
    st->duration = pb->single_loop ? pb->durs[0] : pb->total;
    st->iteration = pb->total > 0 ? (i64)floor(pb->render_t / pb->total) : 0;
    st->audio_clock = pb->audio_clock;
    st->volume = pb->volume;
    st->muted = pb->muted;
    st->ended = pb->ended;
    st->hold = pb->hold;
    if (pb->hold >= 0 && pb->hold < (int)uw_vec_len(pb->durs) && pb->durs[pb->hold] > 0)
        st->iteration = (i64)floor(UW_MAX(pb->render_t - pb->hold_base, 0.0) / pb->durs[pb->hold]);
    st->clip_index = -1;
    int n = (int)uw_vec_len(pb->proj->clips);
    for (int i = n - 1; i >= 0; i--) {
        if (st->time >= pb->starts[i] - 1e-6) { st->clip_index = i; break; }
    }
}
