#include "media.h"
#include "../base/thread.h"

#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_d3d11va.h>
#include <libavutil/pixdesc.h>
#include <libavutil/opt.h>
#include <libavutil/display.h>
#include <libavutil/channel_layout.h>
#include <libavutil/imgutils.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>

#define FRAME_SLOTS      6
#define AUDIO_BUF_SEC    1.5
#define PKT_DATA         0
#define PKT_EOS          1
#define SLOT_FREE        0
#define SLOT_QUEUED      1
#define SLOT_SHOWN       2

typedef struct PktNode {
    AVPacket *pkt;
    int kind;
    u32 serial;
    i32 loop;
    struct PktNode *next;
} PktNode;

typedef struct PktQueue {
    PktNode *head, *tail;
    int count;
    i64 bytes;
    UwMutex m;
    UwCond c;
    bool abort;
} PktQueue;

typedef struct FrameSlot {
    VideoFrame vf;
    ID3D11Texture2D *tex;              /* hw path: NV12/P010 copy target            */
    ID3D11Texture2D *tex_y, *tex_uv;   /* sw path: separate planes                   */
    int  tex_w, tex_h;
    DXGI_FORMAT fmt;
    bool sw;
    int  state;
    u64  order;
} FrameSlot;

typedef struct AudioBuf {
    UwMutex m;
    UwCond c;
    f32 *data;
    int cap;             /* frames */
    int read;            /* frame index of read head */
    int count;           /* frames available */
    f64 start_t;         /* continuous time of frame at read head */
    bool has_start;
    u32 serial;
    bool eos;
} AudioBuf;

struct MediaSource {
    MediaOpenParams p;
    char  *path;
    UwMediaIo io;
    bool  has_io;
    char  err[256];
    MediaInfo info;

    AVFormatContext *fmt;
    AVIOContext *avio;
    int vidx, aidx;
    AVStream *vst, *ast;
    AVCodecContext *vdec, *adec;
    f64 start_offset;
    f64 range_in, range_out, range_len;
    bool loop;
    bool hw;

    UwThread *th_demux, *th_video, *th_audio;
    volatile i32 quit;
    PktQueue vq, aq;

    UwMutex seek_m;
    bool seek_req;
    f64  seek_target;
    bool seek_precise;
    volatile i32 serial;
    f64  skip_until;               /* for `serial` */
    u32  demux_serial;
    i32  demux_loop;

    UwMutex fm;
    UwCond fc;
    FrameSlot slots[FRAME_SLOTS];
    u64 order_counter;
    int shown;
    struct SwsContext *sws;
    int sws_w, sws_h, sws_fmt, sws_dst_fmt;
    u8 *sw_planes[4];
    int sw_linesize[4];
    int dropped;
    volatile i64 decoded;          /* debug: video frames out of the decoder */
    volatile i64 decode_us;        /* debug: time spent inside the decoder (send / receive) */
    i64 presented;                 /* debug: new frames handed out by media_video_frame */
    volatile i32 video_eos_serial;

    AudioBuf ab;
    SwrContext *swr;
    f32 *swr_out;
    int swr_out_cap;
    volatile i32 audio_eos_serial;

    volatile i32 opened;        /* 1 once the open attempt finished (success or failure) */
    volatile i32 open_failed;
};

static AVBufferRef *g_hwdev;
static bool g_hw_allowed = true;
void media_set_hw_allowed(bool allowed) { g_hw_allowed = allowed; }
static bool open_all(MediaSource *s);

/* ---- background closer --------------------------------------------------- */
static UwMutex g_close_m = UW_MUTEX_INIT;
static UwCond g_close_c = UW_COND_INIT;
static MediaSource **g_close_list;
static UwThread *g_close_thread;
static volatile i32 g_close_quit;

static int closer_main(void *u) {
    UW_UNUSED(u);
    for (;;) {
        uw_mutex_lock(&g_close_m);
        while (uw_vec_len(g_close_list) == 0 && !g_close_quit) uw_cond_wait(&g_close_c, &g_close_m);
        if (uw_vec_len(g_close_list) == 0 && g_close_quit) { uw_mutex_unlock(&g_close_m); break; }
        MediaSource *s = uw_vec_pop(g_close_list);
        uw_mutex_unlock(&g_close_m);
        media_close(s);
    }
    return 0;
}

static void ff_log_cb(void *avcl, int level, const char *fmt, va_list vl) {
    UW_UNUSED(avcl);
    if (level > AV_LOG_WARNING) return;
    char buf[1024];
    vsnprintf(buf, sizeof buf, fmt, vl);
    size_t n = strlen(buf);
    while (n && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) buf[--n] = 0;
    if (n) uw_log(level <= AV_LOG_ERROR ? UW_LOG_ERROR : UW_LOG_WARN, "ffmpeg", 0, "%s", buf);
}

bool media_global_init(void) {
    av_log_set_callback(ff_log_cb);
    av_log_set_level(AV_LOG_WARNING);
    if (g_gfx && !g_hwdev) {
        AVBufferRef *ref = av_hwdevice_ctx_alloc(AV_HWDEVICE_TYPE_D3D11VA);
        if (ref) {
            AVHWDeviceContext *dctx = (AVHWDeviceContext *)ref->data;
            AVD3D11VADeviceContext *d3d = (AVD3D11VADeviceContext *)dctx->hwctx;
            d3d->device = g_gfx->dev;
            ID3D11Device_AddRef(g_gfx->dev);
            if (av_hwdevice_ctx_init(ref) < 0) {
                UW_LOGW("D3D11VA device init failed - software decoding only");
                av_buffer_unref(&ref);
            }
            g_hwdev = ref;
        }
    }
    g_close_quit = 0;
    if (!g_close_thread) g_close_thread = uw_thread_start("media-closer", closer_main, NULL);
    return true;
}

void media_global_shutdown(void) {
    uw_mutex_lock(&g_close_m);
    g_close_quit = 1;
    uw_cond_broadcast(&g_close_c);
    uw_mutex_unlock(&g_close_m);
    uw_thread_join(g_close_thread);
    g_close_thread = NULL;
    uw_vec_free(g_close_list);
    av_buffer_unref(&g_hwdev);
}

/* ---- packet queue ----------------------------------------------------------- */
static void pq_put(PktQueue *q, AVPacket *pkt, int kind, u32 serial, i32 loop) {
    PktNode *n = UW_NEW(PktNode);
    n->pkt = pkt;
    n->kind = kind;
    n->serial = serial;
    n->loop = loop;
    uw_mutex_lock(&q->m);
    if (q->tail) q->tail->next = n; else q->head = n;
    q->tail = n;
    q->count++;
    q->bytes += pkt ? pkt->size : 0;
    uw_cond_signal(&q->c);
    uw_mutex_unlock(&q->m);
}

static PktNode *pq_get(PktQueue *q, volatile i32 *quit) {
    uw_mutex_lock(&q->m);
    while (!q->head && !q->abort && !*quit) uw_cond_wait_ms(&q->c, &q->m, 50);
    PktNode *n = NULL;
    if (q->head && !q->abort) {
        n = q->head;
        q->head = n->next;
        if (!q->head) q->tail = NULL;
        q->count--;
        q->bytes -= n->pkt ? n->pkt->size : 0;
    }
    uw_mutex_unlock(&q->m);
    return n;
}

static void node_free(PktNode *n) {
    if (!n) return;
    if (n->pkt) av_packet_free(&n->pkt);
    uw_free(n);
}

static void pq_flush(PktQueue *q) {
    uw_mutex_lock(&q->m);
    PktNode *n = q->head;
    while (n) { PktNode *next = n->next; node_free(n); n = next; }
    q->head = q->tail = NULL;
    q->count = 0;
    q->bytes = 0;
    uw_mutex_unlock(&q->m);
}

static void pq_abort(PktQueue *q) {
    uw_mutex_lock(&q->m);
    q->abort = true;
    uw_cond_broadcast(&q->c);
    uw_mutex_unlock(&q->m);
}

/* ---- custom IO ------------------------------------------------------------------ */
static int io_read(void *opaque, uint8_t *buf, int size) {
    MediaSource *s = (MediaSource *)opaque;
    int n = s->io.read(s->io.user, buf, size);
    if (n == 0) return AVERROR_EOF;
    return n < 0 ? AVERROR(EIO) : n;
}
static int64_t io_seek(void *opaque, int64_t offset, int whence) {
    MediaSource *s = (MediaSource *)opaque;
    return s->io.seek(s->io.user, offset, whence & ~AVSEEK_FORCE);
}

/* ---- color --------------------------------------------------------------------- */
void media_yuv_matrix(int cs, bool full, int bits, bool p010, f32 out[3][4]) {
    f64 kr, kb;
    switch (cs) {
    case AVCOL_SPC_BT709: kr = 0.2126; kb = 0.0722; break;
    case AVCOL_SPC_BT2020_NCL:
    case AVCOL_SPC_BT2020_CL: kr = 0.2627; kb = 0.0593; break;
    case AVCOL_SPC_SMPTE240M: kr = 0.212; kb = 0.087; break;
    case AVCOL_SPC_FCC: kr = 0.30; kb = 0.11; break;
    default: kr = 0.299; kb = 0.114; break;
    }
    if (bits < 8) bits = 8;
    f64 kg = 1.0 - kr - kb;
    f64 maxc = (f64)((1 << bits) - 1);
    f64 k = p010 ? (f64)(1 << (16 - bits)) / 65535.0 : 1.0 / maxc;
    f64 sh = (f64)(1 << (bits - 8));
    f64 y0 = full ? 0.0 : 16.0 * sh, yr = full ? maxc : 219.0 * sh;
    f64 c0 = full ? (f64)(1 << (bits - 1)) : 128.0 * sh, cr = full ? maxc : 224.0 * sh;
    f64 ay = 1.0 / (k * yr), by = -y0 / yr;
    f64 ac = 1.0 / (k * cr), bc = -c0 / cr;
    f64 rcr = 2.0 * (1.0 - kr), bcb = 2.0 * (1.0 - kb);
    f64 gcb = 2.0 * kb * (1.0 - kb) / kg, gcr = 2.0 * kr * (1.0 - kr) / kg;
    out[0][0] = (f32)ay; out[0][1] = 0.0f;              out[0][2] = (f32)(rcr * ac);  out[0][3] = (f32)(by + rcr * bc);
    out[1][0] = (f32)ay; out[1][1] = (f32)(-gcb * ac);  out[1][2] = (f32)(-gcr * ac); out[1][3] = (f32)(by - (gcb + gcr) * bc);
    out[2][0] = (f32)ay; out[2][1] = (f32)(bcb * ac);   out[2][2] = 0.0f;             out[2][3] = (f32)(by + bcb * bc);
}

static int guess_colorspace(const AVFrame *f, int height) {
    int cs = f->colorspace;
    if (cs == AVCOL_SPC_UNSPECIFIED || cs == AVCOL_SPC_RESERVED) cs = height >= 720 ? AVCOL_SPC_BT709 : AVCOL_SPC_SMPTE170M;
    return cs;
}

/* ---- open -------------------------------------------------------------------------- */
static enum AVPixelFormat get_format_cb(AVCodecContext *ctx, const enum AVPixelFormat *fmts) {
    MediaSource *s = (MediaSource *)ctx->opaque;
    for (const enum AVPixelFormat *p = fmts; *p != AV_PIX_FMT_NONE; p++)
        if (*p == AV_PIX_FMT_D3D11 && s->hw) return *p;
    for (const enum AVPixelFormat *p = fmts; *p != AV_PIX_FMT_NONE; p++) {
        const AVPixFmtDescriptor *d = av_pix_fmt_desc_get(*p);
        if (d && !(d->flags & AV_PIX_FMT_FLAG_HWACCEL)) { s->hw = false; return *p; }
    }
    return fmts[0];
}

static bool codec_supports_d3d11(const AVCodec *codec) {
    for (int i = 0;; i++) {
        const AVCodecHWConfig *cfg = avcodec_get_hw_config(codec, i);
        if (!cfg) return false;
        if (cfg->device_type == AV_HWDEVICE_TYPE_D3D11VA && (cfg->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX)) return true;
    }
}

static AVFormatContext *open_format(const char *path, MediaSource *io_owner, AVIOContext **avio_out, char *err, size_t errn) {
    AVFormatContext *fmt = avformat_alloc_context();
    if (io_owner) {
        u8 *buf = (u8 *)av_malloc(1 << 16);
        *avio_out = avio_alloc_context(buf, 1 << 16, 0, io_owner, io_read, NULL, io_seek);
        fmt->pb = *avio_out;
        fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
    }
    int r = avformat_open_input(&fmt, io_owner ? NULL : path, NULL, NULL);
    if (r < 0) {
        av_strerror(r, err, errn);
        return NULL;
    }
    r = avformat_find_stream_info(fmt, NULL);
    if (r < 0) {
        av_strerror(r, err, errn);
        avformat_close_input(&fmt);
        return NULL;
    }
    return fmt;
}

static void fill_info(AVFormatContext *fmt, int vidx, int aidx, MediaInfo *mi) {
    memset(mi, 0, sizeof *mi);
    if (fmt->duration > 0) mi->duration = (f64)fmt->duration / AV_TIME_BASE;
    if (vidx >= 0) {
        AVStream *st = fmt->streams[vidx];
        AVCodecParameters *par = st->codecpar;
        mi->has_video = true;
        mi->width = par->width;
        mi->height = par->height;
        AVRational fr = st->avg_frame_rate.num ? st->avg_frame_rate : st->r_frame_rate;
        mi->fps = fr.num && fr.den ? av_q2d(fr) : 0;
        const AVCodecDescriptor *cd = avcodec_descriptor_get(par->codec_id);
        snprintf(mi->vcodec, sizeof mi->vcodec, "%s", cd ? cd->name : "?");
        const char *pf = av_get_pix_fmt_name((enum AVPixelFormat)par->format);
        snprintf(mi->pix_fmt, sizeof mi->pix_fmt, "%s", pf ? pf : "?");
        const AVPixFmtDescriptor *pd = av_pix_fmt_desc_get((enum AVPixelFormat)par->format);
        mi->bit_depth = pd ? pd->comp[0].depth : 8;
        mi->hdr = par->color_trc == AVCOL_TRC_SMPTE2084 || par->color_trc == AVCOL_TRC_ARIB_STD_B67;
        const AVPacketSideData *sd = av_packet_side_data_get(par->coded_side_data, par->nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX);
        if (sd && sd->size >= 9 * 4) {
            f64 rot = -av_display_rotation_get((const int32_t *)sd->data);
            int r = ((int)lround(rot / 90.0) % 4 + 4) % 4;
            mi->rotation = r * 90;
        }
        mi->is_image = (st->nb_frames == 1) || (mi->duration <= 0 && (par->codec_id == AV_CODEC_ID_PNG || par->codec_id == AV_CODEC_ID_MJPEG));
        if (st->duration > 0 && mi->duration <= 0) mi->duration = (f64)st->duration * av_q2d(st->time_base);
    }
    if (aidx >= 0) {
        AVCodecParameters *par = fmt->streams[aidx]->codecpar;
        mi->has_audio = true;
        mi->audio_rate = par->sample_rate;
        mi->audio_channels = par->ch_layout.nb_channels;
        const AVCodecDescriptor *cd = avcodec_descriptor_get(par->codec_id);
        snprintf(mi->acodec, sizeof mi->acodec, "%s", cd ? cd->name : "?");
    }
}

static int find_video_stream(AVFormatContext *fmt) {
    int idx = av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0);
    if (idx >= 0 && (fmt->streams[idx]->disposition & AV_DISPOSITION_ATTACHED_PIC)) {
        idx = -1;
        for (unsigned i = 0; i < fmt->nb_streams; i++) {
            AVStream *st = fmt->streams[i];
            if (st->codecpar->codec_type == AVMEDIA_TYPE_VIDEO && !(st->disposition & AV_DISPOSITION_ATTACHED_PIC)) { idx = (int)i; break; }
        }
    }
    return idx;
}

bool media_probe(const char *path, const UwMediaIo *io, MediaInfo *out) {
    char err[256] = { 0 };
    MediaSource *owner = NULL;
    AVIOContext *avio = NULL;
    if (io) { owner = UW_NEW(MediaSource); owner->io = *io; owner->has_io = true; }
    AVFormatContext *fmt = open_format(path, owner, &avio, err, sizeof err);
    bool ok = fmt != NULL;
    if (ok) {
        int v = find_video_stream(fmt);
        int a = av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0);
        fill_info(fmt, v, a, out);
        avformat_close_input(&fmt);
    } else {
        UW_LOGW("probe failed for %s: %s", path ? path : "(io)", err);
    }
    if (avio) { av_freep(&avio->buffer); avio_context_free(&avio); }
    if (owner) uw_free(owner);
    if (io && io->close) io->close(io->user);
    return ok;
}

static AVCodecContext *open_decoder(MediaSource *s, AVStream *st, bool video) {
    const AVCodec *codec = avcodec_find_decoder(st->codecpar->codec_id);
    if (!codec) { snprintf(s->err, sizeof s->err, "no decoder for codec id %d", (int)st->codecpar->codec_id); return NULL; }
    AVCodecContext *c = avcodec_alloc_context3(codec);
    avcodec_parameters_to_context(c, st->codecpar);
    c->pkt_timebase = st->time_base;
    c->opaque = s;
    if (video) {
        if (s->p.hw_decode && g_hw_allowed && g_hwdev && codec_supports_d3d11(codec)) {
            c->hw_device_ctx = av_buffer_ref(g_hwdev);
            c->get_format = get_format_cb;
            c->thread_count = 1;
            s->hw = true;
        } else {
            c->thread_count = 0;
            c->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
        }
    }
    int r = avcodec_open2(c, codec, NULL);
    if (r < 0 && video && s->hw) {
        /* retry in software */
        avcodec_free_context(&c);
        s->hw = false;
        c = avcodec_alloc_context3(codec);
        avcodec_parameters_to_context(c, st->codecpar);
        c->pkt_timebase = st->time_base;
        c->thread_count = 0;
        r = avcodec_open2(c, codec, NULL);
    }
    if (r < 0) {
        av_strerror(r, s->err, sizeof s->err);
        avcodec_free_context(&c);
        return NULL;
    }
    return c;
}

/* ---- video output -------------------------------------------------------------- */
static void slot_release_textures(FrameSlot *sl) {
    UW_SAFE_RELEASE(sl->vf.srv_y);
    UW_SAFE_RELEASE(sl->vf.srv_uv);
    UW_SAFE_RELEASE(sl->tex);
    UW_SAFE_RELEASE(sl->tex_y);
    UW_SAFE_RELEASE(sl->tex_uv);
    sl->tex_w = sl->tex_h = 0;
}

static bool slot_ensure_hw(FrameSlot *sl, int w, int h, DXGI_FORMAT fmt) {
    if (sl->tex && !sl->sw && sl->tex_w == w && sl->tex_h == h && sl->fmt == fmt) return true;
    slot_release_textures(sl);
    D3D11_TEXTURE2D_DESC td = { 0 };
    td.Width = (UINT)w;
    td.Height = (UINT)h;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = fmt;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(ID3D11Device_CreateTexture2D(g_gfx->dev, &td, NULL, &sl->tex))) return false;
    bool p010 = fmt == DXGI_FORMAT_P010;
    D3D11_SHADER_RESOURCE_VIEW_DESC sd = { 0 };
    sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    sd.Texture2D.MipLevels = 1;
    sd.Format = p010 ? DXGI_FORMAT_R16_UNORM : DXGI_FORMAT_R8_UNORM;
    if (FAILED(ID3D11Device_CreateShaderResourceView(g_gfx->dev, (ID3D11Resource *)sl->tex, &sd, &sl->vf.srv_y))) return false;
    sd.Format = p010 ? DXGI_FORMAT_R16G16_UNORM : DXGI_FORMAT_R8G8_UNORM;
    if (FAILED(ID3D11Device_CreateShaderResourceView(g_gfx->dev, (ID3D11Resource *)sl->tex, &sd, &sl->vf.srv_uv))) return false;
    sl->tex_w = w;
    sl->tex_h = h;
    sl->fmt = fmt;
    sl->sw = false;
    return true;
}

static bool slot_ensure_sw(FrameSlot *sl, int w, int h, bool hi) {
    DXGI_FORMAT fmt = hi ? DXGI_FORMAT_P010 : DXGI_FORMAT_NV12;
    if (sl->tex_y && sl->sw && sl->tex_w == w && sl->tex_h == h && sl->fmt == fmt) return true;
    slot_release_textures(sl);
    D3D11_TEXTURE2D_DESC td = { 0 };
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    td.Width = (UINT)w;
    td.Height = (UINT)h;
    td.Format = hi ? DXGI_FORMAT_R16_UNORM : DXGI_FORMAT_R8_UNORM;
    if (FAILED(ID3D11Device_CreateTexture2D(g_gfx->dev, &td, NULL, &sl->tex_y))) return false;
    td.Width = (UINT)((w + 1) / 2);
    td.Height = (UINT)((h + 1) / 2);
    td.Format = hi ? DXGI_FORMAT_R16G16_UNORM : DXGI_FORMAT_R8G8_UNORM;
    if (FAILED(ID3D11Device_CreateTexture2D(g_gfx->dev, &td, NULL, &sl->tex_uv))) return false;
    ID3D11Device_CreateShaderResourceView(g_gfx->dev, (ID3D11Resource *)sl->tex_y, NULL, &sl->vf.srv_y);
    ID3D11Device_CreateShaderResourceView(g_gfx->dev, (ID3D11Resource *)sl->tex_uv, NULL, &sl->vf.srv_uv);
    sl->tex_w = w;
    sl->tex_h = h;
    sl->fmt = fmt;
    sl->sw = true;
    return sl->vf.srv_y && sl->vf.srv_uv;
}

/* Find a free slot; frees stale queued frames. Returns -1 if aborted. */
static int acquire_slot(MediaSource *s, u32 serial) {
    uw_mutex_lock(&s->fm);
    for (;;) {
        if (s->quit || (u32)s->serial != serial) { uw_mutex_unlock(&s->fm); return -1; }
        u32 cur = (u32)s->serial;
        for (int i = 0; i < FRAME_SLOTS; i++)
            if (s->slots[i].state == SLOT_QUEUED && s->slots[i].vf.serial != cur) s->slots[i].state = SLOT_FREE;
        for (int i = 0; i < FRAME_SLOTS; i++) {
            if (s->slots[i].state == SLOT_FREE) { uw_mutex_unlock(&s->fm); return i; }
        }
        uw_cond_wait_ms(&s->fc, &s->fm, 20);
    }
}

static void video_output(MediaSource *s, AVFrame *f, u32 serial, i32 loop, f64 skip_until) {
    AVRational tb = s->vst->time_base;
    i64 ts = f->best_effort_timestamp;
    if (ts == AV_NOPTS_VALUE) ts = f->pts;
    if (ts == AV_NOPTS_VALUE) return;
    f64 t_media = (f64)ts * av_q2d(tb) - s->start_offset;
    f64 dur = f->duration > 0 ? (f64)f->duration * av_q2d(tb) : (s->info.fps > 0 ? 1.0 / s->info.fps : 1.0 / 30.0);
    if (t_media + dur * 0.5 < s->range_in) return;
    if (s->range_out > 0 && t_media >= s->range_out - 1e-4) return;
    f64 t = (f64)loop * s->range_len + (t_media - s->range_in);
    if (t < 0) t = 0;
    if (t + dur * 0.9 < skip_until) return;

    int idx = acquire_slot(s, serial);
    if (idx < 0) return;
    FrameSlot *sl = &s->slots[idx];
    bool ok = false;
    int bits = 8;
    bool p010 = false;
    if (f->format == AV_PIX_FMT_D3D11) {
        ID3D11Texture2D *src = (ID3D11Texture2D *)f->data[0];
        UINT sub = (UINT)(intptr_t)f->data[1];
        D3D11_TEXTURE2D_DESC td;
        ID3D11Texture2D_GetDesc(src, &td);
        if (slot_ensure_hw(sl, (int)td.Width, (int)td.Height, td.Format)) {
            ID3D11DeviceContext_CopySubresourceRegion(g_gfx->ctx, (ID3D11Resource *)sl->tex, 0, 0, 0, 0, (ID3D11Resource *)src, sub, NULL);
            ok = true;
            p010 = td.Format == DXGI_FORMAT_P010 || td.Format == DXGI_FORMAT_P016;
            bits = p010 ? 10 : 8;
            if (td.Format == DXGI_FORMAT_P016 && s->vdec->sw_pix_fmt != AV_PIX_FMT_NONE) {
                const AVPixFmtDescriptor *pd = av_pix_fmt_desc_get(s->vdec->sw_pix_fmt);
                if (pd) bits = UW_CLAMP(pd->comp[0].depth, 10, 16);
            }
        }
    } else {
        const AVPixFmtDescriptor *pd = av_pix_fmt_desc_get((enum AVPixelFormat)f->format);
        bool hi = pd && pd->comp[0].depth > 8;
        bool is_rgb = pd && (pd->flags & AV_PIX_FMT_FLAG_RGB);
        enum AVPixelFormat dst = hi ? AV_PIX_FMT_P010LE : AV_PIX_FMT_NV12;
        int w = f->width, h = f->height;
        if (!s->sws || s->sws_w != w || s->sws_h != h || s->sws_fmt != f->format) {
            sws_freeContext(s->sws);
            s->sws = sws_getContext(w, h, (enum AVPixelFormat)f->format, w, h, dst, SWS_BILINEAR, NULL, NULL, NULL);
            s->sws_w = w; s->sws_h = h; s->sws_fmt = f->format; s->sws_dst_fmt = dst;
            av_freep(&s->sw_planes[0]);
            av_image_alloc(s->sw_planes, s->sw_linesize, w, h, dst, 32);
        }
        if (s->sws && slot_ensure_sw(sl, w, h, hi)) {
            sws_scale(s->sws, (const uint8_t *const *)f->data, f->linesize, 0, h, s->sw_planes, s->sw_linesize);
            ID3D11DeviceContext_UpdateSubresource(g_gfx->ctx, (ID3D11Resource *)sl->tex_y, 0, NULL, s->sw_planes[0], (UINT)s->sw_linesize[0], 0);
            ID3D11DeviceContext_UpdateSubresource(g_gfx->ctx, (ID3D11Resource *)sl->tex_uv, 0, NULL, s->sw_planes[1], (UINT)s->sw_linesize[1], 0);
            ok = true;
            p010 = hi;
            bits = hi ? 10 : 8;
            if (is_rgb) { f->colorspace = AVCOL_SPC_SMPTE170M; f->color_range = AVCOL_RANGE_MPEG; }
        }
    }
    uw_mutex_lock(&s->fm);
    if (!ok || (u32)s->serial != serial) {
        sl->state = SLOT_FREE;
        uw_mutex_unlock(&s->fm);
        return;
    }
    sl->vf.width = f->width;
    sl->vf.height = f->height;
    sl->vf.uv_max[0] = sl->sw ? 1.0f : (f32)f->width / (f32)sl->tex_w;
    sl->vf.uv_max[1] = sl->sw ? 1.0f : (f32)f->height / (f32)sl->tex_h;
    /* P010 written by sws keeps samples in the high bits exactly like hardware P010. */
    media_yuv_matrix(guess_colorspace(f, f->height), f->color_range == AVCOL_RANGE_JPEG, bits, p010, sl->vf.yuv);
    sl->vf.t = t;
    sl->vf.duration = dur;
    sl->vf.serial = serial;
    sl->state = SLOT_QUEUED;
    sl->order = ++s->order_counter;
    uw_mutex_unlock(&s->fm);
}

static int video_thread(void *u) {
    MediaSource *s = (MediaSource *)u;
    AVFrame *f = av_frame_alloc();
    u32 dec_serial = 0xFFFFFFFFu;
    f64 skip = -1e9;
    i32 cur_loop = 0;
    while (!s->quit) {
        PktNode *n = pq_get(&s->vq, &s->quit);
        if (!n) continue;
        if (n->serial != (u32)s->serial) { node_free(n); continue; }
        if (n->serial != dec_serial) {
            avcodec_flush_buffers(s->vdec);
            dec_serial = n->serial;
            uw_mutex_lock(&s->seek_m);
            skip = s->skip_until;
            uw_mutex_unlock(&s->seek_m);
        }
        cur_loop = n->loop;
        f64 td = uw_time_now();
        int r = avcodec_send_packet(s->vdec, n->kind == PKT_EOS ? NULL : n->pkt);
        if (r < 0 && r != AVERROR(EAGAIN) && r != AVERROR_EOF) s->dropped++;
        f64 busy = uw_time_now() - td;
        for (;;) {
            td = uw_time_now();
            r = avcodec_receive_frame(s->vdec, f);
            busy += uw_time_now() - td;
            if (r < 0) break;
            s->decoded++;
            video_output(s, f, dec_serial, cur_loop, skip);   /* may wait for a free slot: not decoder time */
            av_frame_unref(f);
            if ((u32)s->serial != dec_serial) break;
        }
        s->decode_us += (i64)(busy * 1e6);
        if (n->kind == PKT_EOS) {
            avcodec_flush_buffers(s->vdec);
            if (!s->loop) s->video_eos_serial = (i32)n->serial;
        }
        node_free(n);
    }
    av_frame_free(&f);
    return 0;
}

/* ---- audio output -------------------------------------------------------------- */
static void ab_reset(AudioBuf *ab, u32 serial) {
    uw_mutex_lock(&ab->m);
    ab->read = 0;
    ab->count = 0;
    ab->has_start = false;
    ab->serial = serial;
    ab->eos = false;
    uw_cond_broadcast(&ab->c);
    uw_mutex_unlock(&ab->m);
}

/* Append frames at continuous time t (handles gaps / overlaps). Blocks while full. */
static void ab_write(MediaSource *s, const f32 *src, int frames, f64 t, u32 serial) {
    AudioBuf *ab = &s->ab;
    uw_mutex_lock(&ab->m);
    if (ab->serial != serial) { uw_mutex_unlock(&ab->m); return; }
    if (!ab->has_start) {
        ab->start_t = t;
        ab->has_start = true;
    } else {
        f64 expect = ab->start_t + (f64)ab->count / UW_AUDIO_RATE;
        f64 diff = t - expect;
        if (diff > 0.04) {
            int sil = (int)(UW_MIN(diff, 1.0) * UW_AUDIO_RATE);
            while (sil > 0 && !s->quit && ab->serial == serial && (u32)s->serial == serial) {
                int space = ab->cap - ab->count;
                if (space <= 0) { uw_cond_wait_ms(&ab->c, &ab->m, 20); continue; }
                int n = UW_MIN(space, sil);
                for (int i = 0; i < n; i++) {
                    int idx = (ab->read + ab->count + i) % ab->cap;
                    ab->data[idx * 2] = ab->data[idx * 2 + 1] = 0.0f;
                }
                ab->count += n;
                sil -= n;
            }
        } else if (diff < -0.04) {
            int drop = (int)(-diff * UW_AUDIO_RATE);
            if (drop >= frames) { uw_mutex_unlock(&ab->m); return; }
            src += drop * 2;
            frames -= drop;
        }
    }
    /* (u32)s->serial != serial: a seek happened. The buffer is full and nobody drains it while paused, so without
       this check the thread would wait here forever and the new position would never get any sound ("缓冲中"). */
    while (frames > 0 && !s->quit && ab->serial == serial && (u32)s->serial == serial) {
        int space = ab->cap - ab->count;
        if (space <= 0) { uw_cond_wait_ms(&ab->c, &ab->m, 20); continue; }
        int n = UW_MIN(space, frames);
        for (int i = 0; i < n; i++) {
            int idx = (ab->read + ab->count + i) % ab->cap;
            ab->data[idx * 2] = src[i * 2];
            ab->data[idx * 2 + 1] = src[i * 2 + 1];
        }
        ab->count += n;
        src += n * 2;
        frames -= n;
    }
    uw_mutex_unlock(&ab->m);
}

static void audio_output(MediaSource *s, AVFrame *f, u32 serial, i32 loop, f64 skip_until) {
    if (!s->swr) {
        AVChannelLayout out_layout = AV_CHANNEL_LAYOUT_STEREO;
        AVChannelLayout in_layout;
        if (f->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC || !av_channel_layout_check(&f->ch_layout))
            av_channel_layout_default(&in_layout, f->ch_layout.nb_channels > 0 ? f->ch_layout.nb_channels : 2);
        else
            av_channel_layout_copy(&in_layout, &f->ch_layout);
        swr_alloc_set_opts2(&s->swr, &out_layout, AV_SAMPLE_FMT_FLT, UW_AUDIO_RATE,
                            &in_layout, (enum AVSampleFormat)f->format, f->sample_rate, 0, NULL);
        av_channel_layout_uninit(&in_layout);
        if (!s->swr || swr_init(s->swr) < 0) { swr_free(&s->swr); return; }
    }
    AVRational tb = s->ast->time_base;
    i64 ts = f->best_effort_timestamp;
    if (ts == AV_NOPTS_VALUE) ts = f->pts;
    f64 t_media = ts == AV_NOPTS_VALUE ? -1.0 : (f64)ts * av_q2d(tb) - s->start_offset;

    int max_out = swr_get_out_samples(s->swr, f->nb_samples) + 32;
    if (max_out > s->swr_out_cap) {
        s->swr_out = (f32 *)uw_realloc(s->swr_out, sizeof(f32) * 2 * (size_t)max_out);
        s->swr_out_cap = max_out;
    }
    u8 *outp = (u8 *)s->swr_out;
    int got = swr_convert(s->swr, &outp, max_out, (const uint8_t *const *)f->extended_data, f->nb_samples);
    if (got <= 0 || t_media < -0.5) return;

    /* Trim to [range_in, range_out) and to the precise seek point. */
    f64 t0 = t_media;
    int first = 0, last = got;
    if (t0 < s->range_in) first = (int)((s->range_in - t0) * UW_AUDIO_RATE);
    if (s->range_out > 0) {
        f64 end = t0 + (f64)got / UW_AUDIO_RATE;
        if (end > s->range_out) last = got - (int)((end - s->range_out) * UW_AUDIO_RATE);
    }
    f64 tc0 = (f64)loop * s->range_len + (t0 - s->range_in);
    f64 tc_first = tc0 + (f64)first / UW_AUDIO_RATE;
    if (tc_first < skip_until) {
        int extra = (int)((skip_until - tc_first) * UW_AUDIO_RATE);
        first += extra;
    }
    if (first < 0) first = 0;
    if (last > got) last = got;
    if (last <= first) return;
    ab_write(s, s->swr_out + first * 2, last - first, tc0 + (f64)first / UW_AUDIO_RATE, serial);
}

static int audio_thread(void *u) {
    MediaSource *s = (MediaSource *)u;
    AVFrame *f = av_frame_alloc();
    u32 dec_serial = 0xFFFFFFFFu;
    f64 skip = -1e9;
    while (!s->quit) {
        PktNode *n = pq_get(&s->aq, &s->quit);
        if (!n) continue;
        if (n->serial != (u32)s->serial) { node_free(n); continue; }
        if (n->serial != dec_serial) {
            avcodec_flush_buffers(s->adec);
            if (s->swr) swr_init(s->swr);
            dec_serial = n->serial;
            uw_mutex_lock(&s->seek_m);
            skip = s->skip_until;
            uw_mutex_unlock(&s->seek_m);
            ab_reset(&s->ab, dec_serial);
        }
        int r = avcodec_send_packet(s->adec, n->kind == PKT_EOS ? NULL : n->pkt);
        UW_UNUSED(r);
        for (;;) {
            r = avcodec_receive_frame(s->adec, f);
            if (r < 0) break;
            audio_output(s, f, dec_serial, n->loop, skip);
            av_frame_unref(f);
            if ((u32)s->serial != dec_serial) break;
        }
        if (n->kind == PKT_EOS) {
            avcodec_flush_buffers(s->adec);
            if (s->swr) swr_init(s->swr);
            if (!s->loop) {
                uw_mutex_lock(&s->ab.m);
                if (s->ab.serial == n->serial) s->ab.eos = true;
                uw_mutex_unlock(&s->ab.m);
                s->audio_eos_serial = (i32)n->serial;
            }
        }
        node_free(n);
    }
    av_frame_free(&f);
    return 0;
}

/* ---- demux ------------------------------------------------------------------------ */
static void do_seek(MediaSource *s, f64 t_cont, u32 serial) {
    i32 loop = 0;
    f64 local = t_cont;
    if (s->loop && s->range_len > 0) {
        loop = (i32)floor(t_cont / s->range_len);
        if (loop < 0) loop = 0;
        local = t_cont - (f64)loop * s->range_len;
    }
    f64 media_t = s->range_in + UW_MAX(local, 0.0);
    i64 ts = (i64)((media_t + s->start_offset) * AV_TIME_BASE);
    int r = avformat_seek_file(s->fmt, -1, INT64_MIN, ts, ts, AVSEEK_FLAG_BACKWARD);
    if (r < 0) r = av_seek_frame(s->fmt, -1, ts, AVSEEK_FLAG_BACKWARD);
    if (r < 0) UW_LOGW("seek to %.3f failed", media_t);
    pq_flush(&s->vq);
    pq_flush(&s->aq);
    s->demux_serial = serial;
    s->demux_loop = loop;
}

static int demux_thread(void *u) {
    MediaSource *s = (MediaSource *)u;
    if (!open_all(s)) {
        s->open_failed = 1;
        s->opened = 1;
        return 0;
    }
    s->opened = 1;
    bool eof = false;
    f64 last_v = -1e9, last_a = -1e9;
    const f64 margin = 0.5;
    while (!s->quit) {
        bool want_seek = false;
        f64 target = 0;
        u32 serial = 0;
        uw_mutex_lock(&s->seek_m);
        if (s->seek_req) {
            want_seek = true;
            target = s->seek_target;
            serial = (u32)s->serial;
            s->seek_req = false;
        }
        uw_mutex_unlock(&s->seek_m);
        if (want_seek) {
            do_seek(s, target, serial);
            eof = false;
            last_v = last_a = -1e9;
            continue;
        }
        if (eof) {
            if (s->loop && s->range_len > 0) {
                f64 ts_media = s->range_in + s->start_offset;
                i64 ts = (i64)(ts_media * AV_TIME_BASE);
                if (avformat_seek_file(s->fmt, -1, INT64_MIN, ts, ts, AVSEEK_FLAG_BACKWARD) < 0)
                    av_seek_frame(s->fmt, -1, ts, AVSEEK_FLAG_BACKWARD);
                s->demux_loop++;
                eof = false;
                last_v = last_a = -1e9;
                continue;
            }
            uw_sleep_ms(10);
            continue;
        }
        /* throttle */
        bool v_full = s->vidx < 0 || s->vq.count > 48;
        bool a_full = s->aidx < 0 || s->aq.count > 96;
        if ((s->vq.bytes + s->aq.bytes) > 64ll * 1024 * 1024 || (v_full && a_full)) { uw_sleep_ms(4); continue; }

        AVPacket *pkt = av_packet_alloc();
        int r = av_read_frame(s->fmt, pkt);
        if (r < 0) {
            av_packet_free(&pkt);
            if (r == AVERROR(EAGAIN)) { uw_sleep_ms(2); continue; }
            if (s->vidx >= 0) pq_put(&s->vq, NULL, PKT_EOS, s->demux_serial, s->demux_loop);
            if (s->aidx >= 0) pq_put(&s->aq, NULL, PKT_EOS, s->demux_serial, s->demux_loop);
            eof = true;
            continue;
        }
        int si = pkt->stream_index;
        if (si != s->vidx && si != s->aidx) { av_packet_free(&pkt); continue; }
        AVStream *st = s->fmt->streams[si];
        i64 dts = pkt->dts != AV_NOPTS_VALUE ? pkt->dts : pkt->pts;
        if (dts != AV_NOPTS_VALUE) {
            f64 t = (f64)dts * av_q2d(st->time_base) - s->start_offset;
            if (si == s->vidx) last_v = t; else last_a = t;
        }
        if (si == s->vidx) pq_put(&s->vq, pkt, PKT_DATA, s->demux_serial, s->demux_loop);
        else pq_put(&s->aq, pkt, PKT_DATA, s->demux_serial, s->demux_loop);

        if (s->range_out > 0) {
            bool v_done = s->vidx < 0 || last_v > s->range_out + margin;
            bool a_done = s->aidx < 0 || last_a > s->range_out + margin;
            if (v_done && a_done) {
                if (s->vidx >= 0) pq_put(&s->vq, NULL, PKT_EOS, s->demux_serial, s->demux_loop);
                if (s->aidx >= 0) pq_put(&s->aq, NULL, PKT_EOS, s->demux_serial, s->demux_loop);
                eof = true;
            }
        }
    }
    return 0;
}

/* ---- public API -------------------------------------------------------------------- */
static bool open_all(MediaSource *s) {
    const MediaOpenParams *p = &s->p;
    s->fmt = open_format(s->path, s->has_io ? s : NULL, &s->avio, s->err, sizeof s->err);
    if (!s->fmt) {
        UW_LOGE("open failed: %s (%s)", s->path ? s->path : "(io)", s->err);
        return false;
    }
    int best_v = find_video_stream(s->fmt);
    int best_a = av_find_best_stream(s->fmt, AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0);
    if (p->want_video) s->vidx = best_v;
    if (p->want_audio) s->aidx = best_a;
    fill_info(s->fmt, best_v, best_a, &s->info);
    s->start_offset = s->fmt->start_time != AV_NOPTS_VALUE ? (f64)s->fmt->start_time / AV_TIME_BASE : 0.0;

    if (s->vidx >= 0) {
        s->vst = s->fmt->streams[s->vidx];
        s->vdec = open_decoder(s, s->vst, true);
        if (!s->vdec) s->vidx = -1;
    }
    if (s->aidx >= 0) {
        s->ast = s->fmt->streams[s->aidx];
        s->adec = open_decoder(s, s->ast, false);
        if (!s->adec) s->aidx = -1;
    }
    for (unsigned i = 0; i < s->fmt->nb_streams; i++)
        if ((int)i != s->vidx && (int)i != s->aidx) s->fmt->streams[i]->discard = AVDISCARD_ALL;

    s->range_in = UW_MAX(p->range_in, 0.0);
    f64 dur = s->info.duration;
    s->range_out = p->range_out > 0 ? p->range_out : dur;
    if (dur > 0 && s->range_out > dur) s->range_out = dur;
    s->range_len = s->range_out > s->range_in ? s->range_out - s->range_in : 0;
    s->loop = p->loop && s->range_len > 0.05;

    if (s->vidx >= 0) s->th_video = uw_thread_start("uw-vdec", video_thread, s);
    if (s->aidx >= 0) s->th_audio = uw_thread_start("uw-adec", audio_thread, s);
    UW_LOGI("opened %s: %dx%d %.3ffps %s/%s dur=%.2fs hw=%d range=[%.2f,%.2f) loop=%d",
            s->path ? uw_path_filename(s->path) : "(io)", s->info.width, s->info.height, s->info.fps, s->info.vcodec,
            s->info.acodec, s->info.duration, (int)s->hw, s->range_in, s->range_out, (int)s->loop);
    return true;
}

MediaSource *media_open(const MediaOpenParams *p) {
    MediaSource *s = UW_NEW(MediaSource);
    s->p = *p;
    s->path = p->path ? uw_strdup(p->path) : NULL;
    s->p.path = s->path;
    s->p.io = NULL;
    if (p->io) { s->io = *p->io; s->has_io = true; }
    s->shown = -1;
    s->vidx = s->aidx = -1;
    s->video_eos_serial = -1;
    s->audio_eos_serial = -1;
    s->ab.cap = (int)(AUDIO_BUF_SEC * UW_AUDIO_RATE);
    s->ab.data = (f32 *)uw_alloc(sizeof(f32) * 2 * (size_t)s->ab.cap);
    /* The initial seek establishes serial 1 and the pre-roll target. */
    s->serial = 1;
    s->skip_until = p->start_at;
    s->seek_req = true;
    s->seek_target = p->start_at;
    s->seek_precise = true;
    s->ab.serial = 1;
    /* Opening (file IO, probing, decoder init) happens on the demux thread. */
    s->th_demux = uw_thread_start("uw-demux", demux_thread, s);
    return s;
}

bool media_wait_open(MediaSource *s, u32 timeout_ms) {
    f64 end = uw_time_now() + timeout_ms / 1000.0;
    while (!s->opened && uw_time_now() < end) uw_sleep_ms(1);
    return s->opened && !s->open_failed;
}

void media_close(MediaSource *s) {
    if (!s) return;
    s->quit = 1;
    pq_abort(&s->vq);
    pq_abort(&s->aq);
    uw_mutex_lock(&s->fm); uw_cond_broadcast(&s->fc); uw_mutex_unlock(&s->fm);
    uw_mutex_lock(&s->ab.m); uw_cond_broadcast(&s->ab.c); uw_mutex_unlock(&s->ab.m);
    uw_thread_join(s->th_demux);
    uw_thread_join(s->th_video);
    uw_thread_join(s->th_audio);
    s->vq.abort = s->aq.abort = false;
    pq_flush(&s->vq);
    pq_flush(&s->aq);
    for (int i = 0; i < FRAME_SLOTS; i++) slot_release_textures(&s->slots[i]);
    sws_freeContext(s->sws);
    av_freep(&s->sw_planes[0]);
    swr_free(&s->swr);
    uw_free(s->swr_out);
    avcodec_free_context(&s->vdec);
    avcodec_free_context(&s->adec);
    if (s->fmt) avformat_close_input(&s->fmt);
    if (s->avio) { av_freep(&s->avio->buffer); avio_context_free(&s->avio); }
    if (s->has_io && s->io.close) s->io.close(s->io.user);
    uw_free(s->ab.data);
    uw_free(s->path);
    uw_free(s);
}

void media_close_async(MediaSource *s) {
    if (!s) return;
    s->quit = 1;
    pq_abort(&s->vq);
    pq_abort(&s->aq);
    if (!g_close_thread) { media_close(s); return; }
    uw_mutex_lock(&g_close_m);
    uw_vec_push(g_close_list, s);
    uw_cond_signal(&g_close_c);
    uw_mutex_unlock(&g_close_m);
}

const MediaInfo *media_info(MediaSource *s) { return &s->info; }
f64 media_range_len(MediaSource *s) { return s->opened ? s->range_len : 0; }
const char *media_error(MediaSource *s) { return s->open_failed ? s->err : NULL; }
bool media_is_hw(MediaSource *s) { return s->hw; }

void media_seek(MediaSource *s, f64 t, bool precise) {
    if (s->open_failed) return;
    uw_mutex_lock(&s->seek_m);
    s->seek_req = true;
    s->seek_target = t;
    s->seek_precise = precise;
    s->skip_until = precise ? t : -1e9;
    uw_atomic_add32(&s->serial, 1);
    uw_mutex_unlock(&s->seek_m);
    uw_mutex_lock(&s->fm); uw_cond_broadcast(&s->fc); uw_mutex_unlock(&s->fm);
    uw_mutex_lock(&s->ab.m); uw_cond_broadcast(&s->ab.c); uw_mutex_unlock(&s->ab.m);
}

const VideoFrame *media_video_frame(MediaSource *s, f64 t, bool *fresh) {
    if (fresh) *fresh = false;
    if (!s->opened || s->vidx < 0) return NULL;
    uw_mutex_lock(&s->fm);
    u32 cur = (u32)s->serial;
    int best = -1, first = -1;
    for (int i = 0; i < FRAME_SLOTS; i++) {
        FrameSlot *sl = &s->slots[i];
        if (sl->state != SLOT_QUEUED) continue;
        if (sl->vf.serial != cur) { sl->state = SLOT_FREE; continue; }
        if (first < 0 || sl->order < s->slots[first].order) first = i;
        if (sl->vf.t <= t + 0.002 && (best < 0 || sl->order > s->slots[best].order)) best = i;
    }
    bool shown_stale = s->shown < 0 || s->slots[s->shown].vf.serial != cur;
    if (best < 0 && shown_stale && first >= 0) best = first;
    if (best >= 0) {
        u64 ord = s->slots[best].order;
        for (int i = 0; i < FRAME_SLOTS; i++) {
            FrameSlot *sl = &s->slots[i];
            if (i == best) continue;
            if (sl->state == SLOT_SHOWN || (sl->state == SLOT_QUEUED && sl->order < ord)) sl->state = SLOT_FREE;
        }
        s->slots[best].state = SLOT_SHOWN;      /* best is always a queued (new) frame */
        s->shown = best;
        s->presented++;
        uw_cond_broadcast(&s->fc);
    }
    const VideoFrame *vf = s->shown >= 0 ? &s->slots[s->shown].vf : NULL;
    if (vf && fresh) *fresh = vf->serial == cur;
    uw_mutex_unlock(&s->fm);
    return vf;
}

void media_ready_detail(MediaSource *s, bool *opened, bool *v_ok, bool *a_ok) {
    *opened = s->opened != 0;
    *v_ok = *a_ok = true;
    if (!s->opened) { *v_ok = *a_ok = false; return; }
    if (s->open_failed) return;        /* failed sources never block playback */
    u32 cur = (u32)s->serial;
    if (s->vidx >= 0) {
        bool ok = (u32)s->video_eos_serial == cur;
        uw_mutex_lock(&s->fm);
        for (int i = 0; i < FRAME_SLOTS && !ok; i++)
            if (s->slots[i].state != SLOT_FREE && s->slots[i].vf.serial == cur) ok = true;
        uw_mutex_unlock(&s->fm);
        *v_ok = ok;
    }
    if (s->aidx >= 0) {
        uw_mutex_lock(&s->ab.m);
        *a_ok = s->ab.serial == cur && (s->ab.eos || s->ab.count >= UW_AUDIO_RATE / 8 || s->ab.count >= s->ab.cap - 1024);
        uw_mutex_unlock(&s->ab.m);
    }
}

bool media_ready(MediaSource *s) {
    bool opened, v_ok, a_ok;
    media_ready_detail(s, &opened, &v_ok, &a_ok);
    return opened && v_ok && a_ok;
}

bool media_finished(MediaSource *s, f64 t) {
    if (!s->opened) return false;
    if (s->open_failed) return true;
    if (s->loop) return false;
    if (s->range_len > 0) return t >= s->range_len - 1e-4;
    u32 cur = (u32)s->serial;
    bool v = s->vidx < 0 || (u32)s->video_eos_serial == cur;
    bool a = s->aidx < 0 || (u32)s->audio_eos_serial == cur;
    return v && a;
}

bool media_frame_ready(MediaSource *s, f64 t) {
    if (!s->opened) return false;
    if (s->open_failed || s->vidx < 0) return true;
    u32 cur = (u32)s->serial;
    if ((u32)s->video_eos_serial == cur) return true;
    bool ok = false;
    uw_mutex_lock(&s->fm);
    for (int i = 0; i < FRAME_SLOTS && !ok; i++) {
        FrameSlot *sl = &s->slots[i];
        if (sl->state == SLOT_FREE || sl->vf.serial != cur) continue;
        if (sl->vf.t > t + 0.002) ok = true;                                     /* a later frame exists */
        else if (sl->vf.t + sl->vf.duration > t + 0.0005) ok = true;               /* this frame covers t  */
    }
    uw_mutex_unlock(&s->fm);
    return ok;
}

bool media_audio_ready(MediaSource *s, f64 t_end) {
    if (!s->opened) return false;
    if (s->open_failed || s->aidx < 0) return true;
    bool ok;
    uw_mutex_lock(&s->ab.m);
    ok = s->ab.serial == (u32)s->serial && (s->ab.eos || (s->ab.has_start && s->ab.start_t + (f64)s->ab.count / UW_AUDIO_RATE >= t_end) ||
                                             s->ab.count >= s->ab.cap - 2048);
    uw_mutex_unlock(&s->ab.m);
    return ok;
}

void media_audio_mix(MediaSource *s, f64 t, f32 *out, int frames, f32 g0, f32 g1) {
    if (!s->opened || s->aidx < 0 || frames <= 0) return;
    AudioBuf *ab = &s->ab;
    uw_mutex_lock(&ab->m);
    if (ab->serial != (u32)s->serial || !ab->has_start) { uw_mutex_unlock(&ab->m); return; }
    f64 lead = t - ab->start_t;
    int offset = 0;
    if (lead > 0.015) {
        int skip = (int)(lead * UW_AUDIO_RATE);
        if (skip > ab->count) skip = ab->count;
        ab->read = (ab->read + skip) % ab->cap;
        ab->count -= skip;
        ab->start_t += (f64)skip / UW_AUDIO_RATE;
    } else if (lead < -0.015) {
        offset = (int)(-lead * UW_AUDIO_RATE);
        if (offset >= frames) { uw_mutex_unlock(&ab->m); return; }
    }
    int n = UW_MIN(frames - offset, ab->count);
    f32 inv = frames > 1 ? 1.0f / (f32)(frames - 1) : 0.0f;
    for (int i = 0; i < n; i++) {
        int idx = (ab->read + i) % ab->cap;
        int o = offset + i;
        f32 g = g0 + (g1 - g0) * (f32)o * inv;
        out[o * 2] += ab->data[idx * 2] * g;
        out[o * 2 + 1] += ab->data[idx * 2 + 1] * g;
    }
    ab->read = (ab->read + n) % ab->cap;
    ab->count -= n;
    ab->start_t += (f64)n / UW_AUDIO_RATE;
    uw_cond_broadcast(&ab->c);
    uw_mutex_unlock(&ab->m);
}

void media_stats(MediaSource *s, MediaStats *st) {
    memset(st, 0, sizeof *st);
    uw_mutex_lock(&s->fm);
    for (int i = 0; i < FRAME_SLOTS; i++) if (s->slots[i].state == SLOT_QUEUED) st->queued_frames++;
    uw_mutex_unlock(&s->fm);
    uw_mutex_lock(&s->ab.m);
    st->audio_ms = s->ab.count * 1000 / UW_AUDIO_RATE;
    uw_mutex_unlock(&s->ab.m);
    st->dropped = s->dropped;
    st->serial = (u32)s->serial;
    st->hw = s->hw;
    st->decoded = s->decoded;
    st->decode_us = s->decode_us;
    st->presented = s->presented;
}

/* ---- thumbnails ---------------------------------------------------------------------- */
bool media_thumbnail(const char *path, const UwMediaIo *io, f64 t, int max_w, int max_h, u8 **rgba, int *ow, int *oh) {
    *rgba = NULL;
    char err[256];
    MediaSource *owner = NULL;
    AVIOContext *avio = NULL;
    if (io) { owner = UW_NEW(MediaSource); owner->io = *io; owner->has_io = true; }
    AVFormatContext *fmt = open_format(path, owner, &avio, err, sizeof err);
    bool ok = false;
    if (fmt) {
        int vi = find_video_stream(fmt);
        if (vi >= 0) {
            AVStream *st = fmt->streams[vi];
            const AVCodec *codec = avcodec_find_decoder(st->codecpar->codec_id);
            AVCodecContext *c = codec ? avcodec_alloc_context3(codec) : NULL;
            if (c) {
                avcodec_parameters_to_context(c, st->codecpar);
                c->pkt_timebase = st->time_base;
                c->thread_count = 0;
                if (avcodec_open2(c, codec, NULL) >= 0) {
                    f64 so = fmt->start_time != AV_NOPTS_VALUE ? (f64)fmt->start_time / AV_TIME_BASE : 0.0;
                    if (t > 0) {
                        i64 ts = (i64)((t + so) * AV_TIME_BASE);
                        avformat_seek_file(fmt, -1, INT64_MIN, ts, ts, AVSEEK_FLAG_BACKWARD);
                    }
                    AVPacket *pkt = av_packet_alloc();
                    AVFrame *f = av_frame_alloc();
                    bool done = false;
                    int guard = 0;
                    while (!done && guard++ < 2000) {
                        int r = av_read_frame(fmt, pkt);
                        if (r < 0) avcodec_send_packet(c, NULL);
                        else if (pkt->stream_index != vi) { av_packet_unref(pkt); continue; }
                        else { avcodec_send_packet(c, pkt); av_packet_unref(pkt); }
                        while (!done && avcodec_receive_frame(c, f) >= 0) {
                            f64 ft = f->best_effort_timestamp != AV_NOPTS_VALUE ? (f64)f->best_effort_timestamp * av_q2d(st->time_base) - so : t;
                            if (ft + 0.05 >= t || r < 0) {
                                f64 sc = UW_MIN((f64)max_w / f->width, (f64)max_h / f->height);
                                if (sc > 1) sc = 1;
                                int w = UW_MAX(1, (int)(f->width * sc)), h = UW_MAX(1, (int)(f->height * sc));
                                struct SwsContext *sws = sws_getContext(f->width, f->height, (enum AVPixelFormat)f->format, w, h,
                                                                        AV_PIX_FMT_RGBA, SWS_AREA, NULL, NULL, NULL);
                                if (sws) {
                                    u8 *buf = (u8 *)uw_alloc((size_t)w * h * 4 + 256);   /* swscale may write a few bytes past the last row */
                                    u8 *dst[4] = { buf };
                                    int ls[4] = { w * 4 };
                                    sws_scale(sws, (const uint8_t *const *)f->data, f->linesize, 0, f->height, dst, ls);
                                    sws_freeContext(sws);
                                    *rgba = buf; *ow = w; *oh = h;
                                    ok = true;
                                }
                                done = true;
                            }
                            av_frame_unref(f);
                        }
                        if (r < 0) break;
                    }
                    av_frame_free(&f);
                    av_packet_free(&pkt);
                }
                avcodec_free_context(&c);
            }
        }
        avformat_close_input(&fmt);
    }
    if (avio) { av_freep(&avio->buffer); avio_context_free(&avio); }
    if (owner) uw_free(owner);
    if (io && io->close) io->close(io->user);
    return ok;
}

/* ---- analysis scan ------------------------------------------------------------------------------------------- */
void media_rotate_rgba(u8 **px, int *w, int *h, int degrees) {
    int r = ((degrees % 360) + 360) % 360;
    if (!*px || (r != 90 && r != 180 && r != 270)) return;
    int sw = *w, sh = *h;
    int dw = r == 180 ? sw : sh, dh = r == 180 ? sh : sw;
    const u32 *s = (const u32 *)*px;
    u32 *d = (u32 *)uw_alloc((size_t)dw * dh * 4);
    for (int y = 0; y < sh; y++)
        for (int x = 0; x < sw; x++) {
            int dx, dy;
            if (r == 90) { dx = sh - 1 - y; dy = x; }
            else if (r == 180) { dx = sw - 1 - x; dy = sh - 1 - y; }
            else { dx = y; dy = sw - 1 - x; }
            d[(size_t)dy * dw + dx] = s[(size_t)y * sw + x];
        }
    uw_free(*px);
    *px = (u8 *)d;
    *w = dw;
    *h = dh;
}

static bool scan_cancelled(const MediaScanParams *p) { return p->cancel && *p->cancel; }

bool media_scan(const MediaScanParams *p, MediaInfo *info, char *err, size_t errn) {
    err[0] = 0;
    MediaSource *owner = NULL;
    AVIOContext *avio = NULL;
    if (p->io) { owner = UW_NEW(MediaSource); owner->io = *p->io; owner->has_io = true; }
    AVFormatContext *fmt = open_format(p->path, owner, &avio, err, errn);
    bool ok = false;
    AVCodecContext *vc = NULL, *ac = NULL;
    struct SwsContext *sws = NULL;
    SwrContext *swr = NULL;
    AVPacket *pkt = NULL;
    AVFrame *f = NULL;
    u8 *rgba = NULL;
    f32 *abuf = NULL;
    int abuf_cap = 0;
    if (!fmt) goto done;
    int vi = find_video_stream(fmt);
    int ai = p->audio_rate > 0 ? av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0) : -1;
    MediaInfo mi;
    fill_info(fmt, vi, ai, &mi);
    if (info) *info = mi;
    if (vi < 0) { snprintf(err, errn, "没有视频画面"); goto done; }
    {
        AVStream *st = fmt->streams[vi];
        const AVCodec *codec = avcodec_find_decoder(st->codecpar->codec_id);
        vc = codec ? avcodec_alloc_context3(codec) : NULL;
        if (!vc) { snprintf(err, errn, "不支持的视频编码"); goto done; }
        avcodec_parameters_to_context(vc, st->codecpar);
        vc->pkt_timebase = st->time_base;
        vc->thread_count = 0;
        vc->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
        f64 src_fps = mi.fps > 0 ? mi.fps : 30.0;
        if (p->keyframes_only) vc->skip_frame = AVDISCARD_NONKEY;
        else if (p->fps * 2.5 < src_fps) vc->skip_frame = AVDISCARD_NONREF;     /* never sampled anyway */
        if (avcodec_open2(vc, codec, NULL) < 0) { snprintf(err, errn, "无法打开视频解码器"); goto done; }
    }
    if (ai >= 0) {
        AVStream *st = fmt->streams[ai];
        const AVCodec *codec = avcodec_find_decoder(st->codecpar->codec_id);
        ac = codec ? avcodec_alloc_context3(codec) : NULL;
        if (ac) {
            avcodec_parameters_to_context(ac, st->codecpar);
            ac->pkt_timebase = st->time_base;
            if (avcodec_open2(ac, codec, NULL) < 0) avcodec_free_context(&ac);
        }
        if (ac) {
            AVChannelLayout mono = AV_CHANNEL_LAYOUT_MONO;
            if (swr_alloc_set_opts2(&swr, &mono, AV_SAMPLE_FMT_FLT, p->audio_rate, &ac->ch_layout, ac->sample_fmt, ac->sample_rate, 0, NULL) < 0 ||
                swr_init(swr) < 0) { swr_free(&swr); avcodec_free_context(&ac); }
        }
        if (!ac) ai = -1;
    }
    f64 so = fmt->start_time != AV_NOPTS_VALUE ? (f64)fmt->start_time / AV_TIME_BASE : 0.0;
    if (p->t0 > 0) {
        i64 ts = (i64)((p->t0 + so) * AV_TIME_BASE);
        avformat_seek_file(fmt, -1, INT64_MIN, ts, ts, AVSEEK_FLAG_BACKWARD);
    }
    pkt = av_packet_alloc();
    f = av_frame_alloc();
    f64 step = 1.0 / UW_MAX(p->fps, 0.01);
    f64 next_t = p->t0;
    int sw_w = 0, sw_h = 0, sw_fmt = -1, out_w = 0, out_h = 0;
    bool rot_swap = mi.rotation == 90 || mi.rotation == 270;
    bool stop = false, video_done = false;
    while (!stop && !video_done) {
        if (scan_cancelled(p)) { snprintf(err, errn, "已取消"); goto done; }
        int r = av_read_frame(fmt, pkt);
        bool eof = r < 0;
        int sidx = eof ? -1 : pkt->stream_index;
        if (eof) {
            avcodec_send_packet(vc, NULL);
            if (ac) avcodec_send_packet(ac, NULL);
        } else if (sidx == vi) {
            avcodec_send_packet(vc, pkt);
        } else if (sidx == ai && ac) {
            avcodec_send_packet(ac, pkt);
        }
        if (!eof) av_packet_unref(pkt);
        /* audio first: cheap and keeps memory flat */
        if (ac && (eof || sidx == ai)) {
            while (avcodec_receive_frame(ac, f) >= 0) {
                f64 at = f->best_effort_timestamp != AV_NOPTS_VALUE ? (f64)f->best_effort_timestamp * av_q2d(fmt->streams[ai]->time_base) - so : 0;
                int outn = swr_get_out_samples(swr, f->nb_samples) + 32;
                if (outn > abuf_cap) { uw_free(abuf); abuf_cap = outn * 2; abuf = (f32 *)uw_alloc((size_t)abuf_cap * sizeof(f32)); }
                u8 *outp[1] = { (u8 *)abuf };
                int got = swr_convert(swr, outp, outn, (const uint8_t **)f->extended_data, f->nb_samples);
                if (got > 0 && at + (f64)got / p->audio_rate >= p->t0 && (p->t1 <= 0 || at <= p->t1) && p->on_audio) p->on_audio(p->user, at, abuf, got);
                av_frame_unref(f);
            }
        }
        if (eof || sidx == vi) {
            while (!stop && avcodec_receive_frame(vc, f) >= 0) {
                f64 ft = f->best_effort_timestamp != AV_NOPTS_VALUE ? (f64)f->best_effort_timestamp * av_q2d(fmt->streams[vi]->time_base) - so : next_t;
                if (p->t1 > 0 && ft > p->t1 + 1e-3) { video_done = true; av_frame_unref(f); break; }
                if (ft + 1e-3 < p->t0 || (!p->keyframes_only && ft + step * 0.5 < next_t)) { av_frame_unref(f); continue; }
                if (!sws || f->width != sw_w || f->height != sw_h || f->format != sw_fmt) {
                    if (sws) sws_freeContext(sws);
                    sw_w = f->width; sw_h = f->height; sw_fmt = f->format;
                    int dw = rot_swap ? sw_h : sw_w, dh = rot_swap ? sw_w : sw_h;     /* display size */
                    f64 sc = UW_MIN((f64)p->max_w / dw, (f64)p->max_h / dh);
                    if (sc > 1) sc = 1;
                    int tw = UW_MAX(2, (int)lround(dw * sc)), th = UW_MAX(2, (int)lround(dh * sc));
                    out_w = rot_swap ? th : tw;
                    out_h = rot_swap ? tw : th;
                    sws = sws_getContext(sw_w, sw_h, (enum AVPixelFormat)sw_fmt, out_w, out_h, AV_PIX_FMT_RGBA, SWS_AREA, NULL, NULL, NULL);
                    uw_free(rgba);
                    rgba = (u8 *)uw_alloc((size_t)out_w * out_h * 4 + 256);   /* swscale may write a few bytes past the last row */
                    if (!sws) { snprintf(err, errn, "无法转换画面格式"); av_frame_unref(f); goto done; }
                }
                u8 *dst[4] = { rgba };
                int ls[4] = { out_w * 4 };
                sws_scale(sws, (const uint8_t *const *)f->data, f->linesize, 0, f->height, dst, ls);
                av_frame_unref(f);
                int w = out_w, h = out_h;
                const u8 *px = rgba;
                u8 *rot = NULL;
                if (mi.rotation) {
                    rot = (u8 *)uw_alloc((size_t)w * h * 4);
                    memcpy(rot, rgba, (size_t)w * h * 4);
                    media_rotate_rgba(&rot, &w, &h, mi.rotation);
                    px = rot;
                }
                if (p->on_frame && !p->on_frame(p->user, ft, px, w, h)) stop = true;
                uw_free(rot);
                while (next_t <= ft + step * 0.5) next_t += step;     /* next sample ~one step later */
            }
        }
        if (eof) break;
    }
    ok = true;
done:
    if (sws) sws_freeContext(sws);
    if (swr) swr_free(&swr);
    if (vc) avcodec_free_context(&vc);
    if (ac) avcodec_free_context(&ac);
    if (f) av_frame_free(&f);
    if (pkt) av_packet_free(&pkt);
    uw_free(rgba);
    uw_free(abuf);
    if (fmt) avformat_close_input(&fmt);
    if (avio) { av_freep(&avio->buffer); avio_context_free(&avio); }
    if (owner) uw_free(owner);
    if (p->io && p->io->close) p->io->close(p->io->user);
    return ok;
}
