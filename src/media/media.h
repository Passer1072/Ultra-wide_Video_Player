/*
 * Media source: FFmpeg demux + decode threads, D3D11VA zero-copy video, float stereo audio.
 *
 * Time model: every source exposes a *continuous* time axis "s" that starts at 0 at the
 * range in-point. In loop mode the axis keeps increasing across iterations
 * (s = loop_index * range_len + (media_t - range_in)), which makes looping gapless.
 */
#ifndef UW_MEDIA_H
#define UW_MEDIA_H

#include "../base/base.h"
#include "../gfx/gfx.h"

#define UW_AUDIO_RATE     48000
#define UW_AUDIO_CHANNELS 2

typedef struct UwMediaIo {               /* custom byte source (e.g. blob inside a .uwv package) */
    void *user;
    int  (*read)(void *user, u8 *buf, int size);           /* bytes read, 0 = EOF, <0 error */
    i64  (*seek)(void *user, i64 offset, int whence);      /* whence: SEEK_SET/CUR/END, or 0x10000 = size */
    void (*close)(void *user);
} UwMediaIo;

typedef struct MediaInfo {
    f64  duration;           /* seconds (0 if unknown, e.g. still image) */
    int  width, height;      /* display size */
    f64  fps;
    bool has_video, has_audio;
    bool is_image;           /* single-frame stream (png/jpg via ffmpeg) */
    int  audio_rate, audio_channels;
    int  rotation;           /* degrees clockwise from display matrix (0/90/180/270) */
    char vcodec[32], acodec[32];
    char pix_fmt[32];
    int  bit_depth;
    bool hdr;                /* PQ / HLG transfer */
} MediaInfo;

typedef struct VideoFrame {
    ID3D11ShaderResourceView *srv_y, *srv_uv;
    int  width, height;      /* visible size */
    f32  uv_max[2];          /* visible region inside the (aligned) texture */
    f32  yuv[3][4];          /* YUV -> RGB rows */
    f64  t;                  /* continuous source time */
    f64  duration;
    u32  serial;
} VideoFrame;

typedef struct MediaOpenParams {
    const char *path;        /* UTF-8 path, or NULL when io is given */
    const UwMediaIo *io;     /* optional custom IO (ownership passes to the source) */
    bool want_video;
    bool want_audio;
    bool hw_decode;
    bool loop;               /* gapless loop over [range_in, range_out) */
    f64  range_in;           /* seconds, media time */
    f64  range_out;          /* <= 0 : until end of media */
    f64  start_at;           /* initial continuous time to pre-roll to */
} MediaOpenParams;

typedef struct MediaSource MediaSource;

bool media_global_init(void);            /* creates the shared D3D11VA device context */
void media_global_shutdown(void);
void media_set_hw_allowed(bool allowed);      /* global switch (settings / --sw-decode) */

bool media_probe(const char *path, const UwMediaIo *io, MediaInfo *out);

MediaSource *media_open(const MediaOpenParams *p);       /* non-blocking: opens on its demux thread */
bool         media_wait_open(MediaSource *s, u32 timeout_ms);   /* true if opened successfully */
void         media_close(MediaSource *s);                /* joins threads; can be slow-ish (ms) */
void         media_close_async(MediaSource *s);          /* hands off to a background closer */
const MediaInfo *media_info(MediaSource *s);
f64          media_range_len(MediaSource *s);
const char  *media_error(MediaSource *s);
bool         media_is_hw(MediaSource *s);

/* Asynchronous seek to continuous time. precise=true decodes up to the exact frame. */
void media_seek(MediaSource *s, f64 t, bool precise);

/* Render thread: best frame for continuous time t. Returns NULL until the first frame exists.
   *fresh is set when the returned frame belongs to the latest seek. */
const VideoFrame *media_video_frame(MediaSource *s, f64 t, bool *fresh);

/* True when the source has decoded what is needed to start playing at its current seek target. */
bool media_ready(MediaSource *s);
/* The same, split up (diagnostics / start-up time-outs): is the file open, is a picture there, is sound buffered. */
void media_ready_detail(MediaSource *s, bool *opened, bool *v_ok, bool *a_ok);
bool media_finished(MediaSource *s, f64 t);
/* Offline rendering: the frame for continuous time t is decoded (or the stream ended). */
bool media_frame_ready(MediaSource *s, f64 t);
/* Offline rendering: audio up to continuous time t_end is buffered (or the stream ended / has no audio). */
bool media_audio_ready(MediaSource *s, f64 t_end);              /* non-loop: t past the last frame/sample */

/* Audio thread: mix `frames` stereo float frames starting at continuous time t into out (+= gain*x). */
void media_audio_mix(MediaSource *s, f64 t, f32 *out, int frames, f32 gain_start, f32 gain_end);

/* Debug statistics. */
typedef struct MediaStats {
    int  queued_frames;        /* decoded frames waiting to be shown */
    int  audio_ms;             /* buffered audio */
    int  dropped;              /* decode errors */
    u32  serial;
    bool hw;                   /* D3D11VA hardware decoding */
    i64  decoded;              /* video frames decoded so far (rate = decode fps) */
    i64  decode_us;            /* time spent inside the decoder */
    i64  presented;            /* new frames handed to the renderer (rate = display fps) */
} MediaStats;
void media_stats(MediaSource *s, MediaStats *st);

/* Software-decode one RGBA thumbnail near time t (seconds) scaled to fit max_w x max_h. */
bool media_thumbnail(const char *path, const UwMediaIo *io, f64 t, int max_w, int max_h,
                     u8 **rgba, int *w, int *h);

/* Sequential analysis decode (video understanding): opens the media once and decodes it in order on the calling
   thread (FFmpeg's own decoder threads help), handing out frames at most `fps` times per second, scaled to fit
   max_w x max_h with the display rotation applied, plus optional mono float audio. Times are media seconds. */
typedef struct MediaScanParams {
    const char *path;
    const UwMediaIo *io;            /* optional custom IO; always closed by media_scan */
    f64   t0, t1;                   /* source range; t1 <= 0 = to the end */
    f64   fps;                      /* sampled frames per second (> 0) */
    int   max_w, max_h;
    bool  keyframes_only;           /* decode I-frames only (fast coarse pass) */
    int   audio_rate;               /* 0 = no audio */
    bool (*on_frame)(void *user, f64 t, const u8 *rgba, int w, int h);    /* return false to stop */
    void (*on_audio)(void *user, f64 t, const f32 *mono, int n);
    void *user;
    volatile long *cancel;          /* optional: non-zero stops the scan */
} MediaScanParams;
bool media_scan(const MediaScanParams *p, MediaInfo *info, char *err, size_t errn);

/* Rotate an RGBA image clockwise by 90 / 180 / 270 degrees (others: no-op). Replaces *px (uw_alloc'ed). */
void media_rotate_rgba(u8 **px, int *w, int *h, int degrees);

/* Build YUV->RGB rows (dot with (y, cb, cr, 1) as sampled from UNORM textures). */
void media_yuv_matrix(int colorspace, bool full_range, int bit_depth, bool p010_storage, f32 out[3][4]);

#endif
