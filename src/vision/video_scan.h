/*
 * Video understanding, local part: scans the main video frame by frame (no network) and produces a "dossier":
 * shots and transitions, measured colours (palette, edge colours next to the side areas, brightness, warmth),
 * motion and cut rate, loudness / tempo, and a small set of representative frames for the storyboard.
 *
 * Frame choice (calibrated on real videos, see docs/08-developer.md): uniform in time, each slot snapped to a sharp,
 * stable, representative frame outside transitions; free storyboard cells (and, when the budget is full, the most
 * redundant picks) go to static, distinct stretches - title cards, slides, captions - which carry the most meaning.
 */
#ifndef UW_VIDEO_SCAN_H
#define UW_VIDEO_SCAN_H

#include "../base/base.h"
#include "../media/media.h"

#define VS_HBINS 256            /* HSV histogram 16 x 4 x 4 */
#define VS_SW    64             /* gray structure thumbnail */
#define VS_SH    36
#define VS_TW    32             /* colour thumbnail (palette) */
#define VS_TH    18
#define VS_AUDIO_RATE 16000

/* One playlist entry, snapshot on the main thread; the scan reads it on a worker thread. */
typedef struct VsClip {
    char path[520];             /* media file, or the .uwv package when blob[0] */
    char blob[24];
    char name[128];
    bool is_image;
    f64  in, out;               /* source seconds */
    f64  start;                 /* position on the timeline (seconds) */
    f32  crop_l, crop_r;        /* fraction of the picture width hidden on each side (fit = cover / custom) */
} VsClip;

typedef enum VsDepth { VS_QUICK, VS_STANDARD, VS_DETAILED } VsDepth;

typedef struct VsSample {
    f64 t;                      /* timeline seconds */
    i32 clip;
    f32 luma, contrast, sat, colorful, warm, sharp;
    f32 hd, pd, score;          /* change against the previous sample */
    UwColor edge_l, edge_r;
    f32 hist[VS_HBINS];
    u8  gray[VS_SW * VS_SH];   /* (not "small": a windows.h macro) */
    u8  tiny[VS_TW * VS_TH * 3];
} VsSample;

typedef struct VsSpan { f64 t0, t1; } VsSpan;
typedef struct VsSegment { f64 t0, t1; bool drift; f32 luma, motion; UwColor colors[3]; i32 s0, s1; } VsSegment;
typedef struct VsPick { f64 t; i32 sample; i32 segment; bool hero; bool static_fill; } VsPick;
typedef struct VsColor { UwColor c; f32 ratio; } VsColor;

typedef struct VsResult {
    f64  duration;
    int  width, height;         /* display size of the first clip */
    f64  scan_fps, scan_seconds;
    bool coarse;                /* only key frames were decoded (very long / heavy video) */
    int  nsamples;
    VsSample  *samples;         /* vec (not part of the cached dossier) */
    VsSegment *segs;            /* vec */
    f64       *cuts;            /* vec, timeline seconds */
    VsSpan    *trans;           /* vec, gradual transitions */
    VsPick    *picks;           /* vec, sorted by time */
    int  budget;                /* storyboard frames asked for */
    VsColor palette[6];
    int  npal;
    f32  bright_mean, bright_p10, bright_p90, sat_mean, colorful_mean, warm_mean, motion_mean, cuts_per_min;
    UwColor edge_l, edge_r, first_color, last_color;
    f32  edge_l_dev, edge_r_dev;  /* mean deviation over time (how much the edges change) */
    bool has_audio;
    f32  loudness_db, bpm, bpm_conf;
    f32 *loud_curve;            /* vec, dBFS per second */
    f32 *audio;                 /* vec, 16 kHz mono (only when asked for: speech recognition) */
} VsResult;

typedef void (*VsProgress)(void *user, f32 frac, const char *what);

VsResult *vs_analyze(const VsClip *clips, int n, VsDepth depth, bool keep_audio, VsProgress cb, void *user,
                     volatile long *cancel, char *err, size_t errn);
void      vs_free(VsResult *r);
void      vs_drop_samples(VsResult *r);              /* frees the per-sample data (keeps the dossier) */
char     *vs_to_json(const VsResult *r);             /* dossier JSON (uw_alloc'ed); no per-sample data */
VsResult *vs_from_json(const char *json, size_t n);  /* a cached dossier */
char     *vs_summary_text(const VsResult *r);        /* compact Chinese text of the measurements, for prompts */

/* Timeline time -> clip index and source time (-1 when outside every clip). */
int  vs_clip_at(const VsClip *clips, int n, f64 t, f64 *src_t);
f64  vs_total_duration(const VsClip *clips, int n);

/* Reads frames of the timeline on any thread: owns its own handle on the .uwv package, caches clip rotations. */
typedef struct VsReader VsReader;
VsReader *vs_reader_new(const VsClip *clips, int n);      /* the clips are copied */
void      vs_reader_free(VsReader *r);
bool      vs_reader_open(VsReader *r, int clip, UwMediaIo *io, const char **path);   /* media of one clip */
/* One frame as RGBA (display rotation applied), scaled to fit max_w x max_h. */
bool      vs_reader_grab(VsReader *r, f64 t, int max_w, int max_h, u8 **rgba, int *w, int *h);

/* Area-average resize of RGBA (also used for storyboards). */
void vs_resize_rgba(const u8 *src, int sw, int sh, int sstride, u8 *dst, int dw, int dh);

#endif
