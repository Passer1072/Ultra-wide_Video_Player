#include "export.h"
#include "../engine/playback.h"
#include "../compose/compose.h"
#include "../gfx/gfx.h"

#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/opt.h>
#include <libavutil/channel_layout.h>
#include <libavutil/imgutils.h>
#include <libswscale/swscale.h>

struct ExportJob {
    ExportOptions o;
    UwProject *proj;
    Playback *pb;
    Composer *comp;
    GfxTarget canvas, out_rt;
    u8 *rgba;
    AVFormatContext *fmt;
    AVCodecContext *venc, *aenc;
    AVStream *vst, *ast;
    AVFrame *vframe, *aframe;
    AVPacket *pkt;
    struct SwsContext *sws;
    i64 frame_index, total_frames;
    i64 audio_samples;
    f32 *mixbuf;
    f32 *aacbuf;            /* interleaved stereo waiting to be encoded */
    int aacbuf_n;
    f64 t0;                 /* timeline start */
    bool done, failed, cancelled, header_written;
    char err[256];
    char status[160];
    f64 started, wait_since;
    char vcodec_name[32];
};

static void fail(ExportJob *j, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(j->err, sizeof j->err, fmt, ap);
    va_end(ap);
    j->failed = true;
    j->done = true;
    UW_LOGE("export: %s", j->err);
}

static bool write_packets(ExportJob *j, AVCodecContext *enc, AVStream *st) {
    for (;;) {
        int r = avcodec_receive_packet(enc, j->pkt);
        if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) return true;
        if (r < 0) return false;
        av_packet_rescale_ts(j->pkt, enc->time_base, st->time_base);
        j->pkt->stream_index = st->index;
        if (av_interleaved_write_frame(j->fmt, j->pkt) < 0) return false;
    }
}

static AVCodecContext *open_video_encoder(ExportJob *j, char *chosen, size_t cn) {
    const char *hevc[] = { "hevc_nvenc", "hevc_amf", "hevc_qsv", "libkvazaar", NULL };
    const char *av1[] = { "av1_nvenc", "av1_amf", "av1_qsv", "libsvtav1", "libaom-av1", NULL };
    /* hardware H.264 encoders stop at 4096 px: wider canvases go to OpenH264 */
    const char *h264[] = { "h264_nvenc", "h264_amf", "h264_qsv", "libopenh264", NULL };
    const char *h264_wide[] = { "libopenh264", NULL };   /* (Media Foundation needs an MTA thread) */
    const char *prores[] = { "prores", "prores_ks", NULL };   /* prores (anatoliy) is much faster */
    const char *vp9[] = { "libvpx-vp9", NULL };
    const char **list = j->o.codec == UW_EXP_AV1 ? av1 : j->o.codec == UW_EXP_H264 ? (j->o.width > 4096 ? h264_wide : h264)
                      : j->o.codec == UW_EXP_PRORES ? prores : j->o.codec == UW_EXP_VP9 ? vp9 : hevc;
    int mbps = j->o.bitrate_mbps > 0 ? j->o.bitrate_mbps : (int)UW_CLAMP((f64)j->o.width * j->o.height * j->o.fps / 1.0e6 * 0.22, 8, 200);
    for (int i = 0; list[i]; i++) {
        const AVCodec *c = avcodec_find_encoder_by_name(list[i]);
        if (!c) continue;
        AVCodecContext *e = avcodec_alloc_context3(c);
        e->width = j->o.width;
        e->height = j->o.height;
        e->time_base = (AVRational){ 1, j->o.fps };
        e->framerate = (AVRational){ j->o.fps, 1 };
        e->gop_size = j->o.fps * 2;
        e->max_b_frames = 0;
        e->pix_fmt = AV_PIX_FMT_NV12;
        if (!strcmp(list[i], "libsvtav1") || !strcmp(list[i], "libaom-av1") || !strcmp(list[i], "libopenh264") || !strcmp(list[i], "libvpx-vp9") ||
            !strcmp(list[i], "libkvazaar"))
            e->pix_fmt = AV_PIX_FMT_YUV420P;
        if (j->o.codec == UW_EXP_PRORES) e->pix_fmt = AV_PIX_FMT_YUV422P10LE;
        e->bit_rate = (i64)mbps * 1000000;
        e->rc_max_rate = e->bit_rate * 3 / 2;
        e->rc_buffer_size = (int)(e->bit_rate * 2);
        e->color_primaries = AVCOL_PRI_BT709;
        e->color_trc = AVCOL_TRC_BT709;
        e->colorspace = AVCOL_SPC_BT709;
        e->color_range = AVCOL_RANGE_MPEG;
        if (j->fmt->oformat->flags & AVFMT_GLOBALHEADER) e->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        if (strstr(list[i], "nvenc")) { av_opt_set(e->priv_data, "preset", "p5", 0); av_opt_set(e->priv_data, "rc", "vbr", 0); av_opt_set(e->priv_data, "tune", "hq", 0); }
        if (!strcmp(list[i], "libsvtav1")) av_opt_set(e->priv_data, "preset", "8", 0);
        if (j->o.codec == UW_EXP_PRORES) { av_opt_set(e->priv_data, "profile", "hq", 0); e->bit_rate = 0; e->rc_max_rate = 0; e->rc_buffer_size = 0; e->gop_size = 1; }
        if (!strcmp(list[i], "libvpx-vp9")) {
            av_opt_set(e->priv_data, "deadline", "realtime", 0);
            av_opt_set_int(e->priv_data, "cpu-used", 8, 0);
            av_opt_set_int(e->priv_data, "row-mt", 1, 0);
            av_opt_set_int(e->priv_data, "tile-columns", 4, 0);
        }
        if (!strcmp(list[i], "h264_mf")) av_opt_set(e->priv_data, "rate_control", "quality", 0);
        if (avcodec_open2(e, c, NULL) >= 0) {
            snprintf(chosen, cn, "%s", list[i]);
            UW_LOGI("export: video encoder %s %dx%d@%d %d Mbps", list[i], e->width, e->height, j->o.fps, mbps);
            return e;
        }
        UW_LOGW("export: encoder %s unavailable", list[i]);
        avcodec_free_context(&e);
    }
    return NULL;
}

ExportJob *export_start(UwProject *proj, const ExportOptions *o, char *err, size_t errn) {
    ExportJob *j = UW_NEW(ExportJob);
    j->o = *o;
    j->proj = proj;
    if (j->o.fps <= 0) j->o.fps = 30;
    if (j->o.width <= 0 || j->o.height <= 0) { j->o.width = proj->canvas_w; j->o.height = proj->canvas_h; }
    j->o.width &= ~1;
    j->o.height &= ~1;
    bool webm = uw_str_ends_with_ci(j->o.path, ".webm");
    if (webm && j->o.codec != UW_EXP_VP9 && j->o.codec != UW_EXP_AV1) j->o.codec = UW_EXP_VP9;   /* WebM only carries VP9 / AV1 */
    if (j->o.codec == UW_EXP_PRORES && !uw_str_ends_with_ci(j->o.path, ".mov") && !uw_str_ends_with_ci(j->o.path, ".mkv")) {
        snprintf(err, errn, "ProRes 需要导出为 .mov 文件");
        uw_free(j);
        return NULL;
    }
    f64 dur = project_timeline_duration(proj);
    f64 s = UW_CLAMP(o->start, 0.0, dur), e = o->end > o->start ? UW_MIN(o->end, dur) : dur;
    j->t0 = s;
    j->total_frames = (i64)ceil((e - s) * j->o.fps);
    if (j->total_frames <= 0) { snprintf(err, errn, "导出范围为空"); uw_free(j); return NULL; }

    /* container from the extension (.mp4 / .mov / .mkv / .webm), mp4 otherwise */
    if (avformat_alloc_output_context2(&j->fmt, NULL, NULL, j->o.path) < 0 || !j->fmt) {
        if (avformat_alloc_output_context2(&j->fmt, NULL, "mp4", j->o.path) < 0 || !j->fmt) { snprintf(err, errn, "无法创建输出文件"); uw_free(j); return NULL; }
    }
    j->venc = open_video_encoder(j, j->vcodec_name, sizeof j->vcodec_name);
    if (!j->venc) { snprintf(err, errn, "没有可用的视频编码器 (需要支持 HEVC/AV1 的显卡驱动)"); avformat_free_context(j->fmt); uw_free(j); return NULL; }
    j->vst = avformat_new_stream(j->fmt, NULL);
    avcodec_parameters_from_context(j->vst->codecpar, j->venc);
    j->vst->time_base = j->venc->time_base;
    if (!strncmp(j->vcodec_name, "hevc", 4) && !webm && !uw_str_ends_with_ci(j->o.path, ".mkv")) j->vst->codecpar->codec_tag = MKTAG('h', 'v', 'c', '1');
    if (j->o.audio) {
        /* WebM: Vorbis (accepts planar float like AAC); everything else: AAC */
        const AVCodec *ac = webm ? avcodec_find_encoder_by_name("libvorbis") : avcodec_find_encoder(AV_CODEC_ID_AAC);
        j->aenc = avcodec_alloc_context3(ac);
        j->aenc->sample_rate = UW_AUDIO_RATE;
        j->aenc->sample_fmt = AV_SAMPLE_FMT_FLTP;
        AVChannelLayout st = AV_CHANNEL_LAYOUT_STEREO;
        av_channel_layout_copy(&j->aenc->ch_layout, &st);
        j->aenc->bit_rate = 192000;
        j->aenc->time_base = (AVRational){ 1, UW_AUDIO_RATE };
        if (j->fmt->oformat->flags & AVFMT_GLOBALHEADER) j->aenc->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        if (avcodec_open2(j->aenc, ac, NULL) < 0) { avcodec_free_context(&j->aenc); j->o.audio = false; }
        else {
            j->ast = avformat_new_stream(j->fmt, NULL);
            avcodec_parameters_from_context(j->ast->codecpar, j->aenc);
            j->ast->time_base = j->aenc->time_base;
            j->aframe = av_frame_alloc();
            j->aframe->format = AV_SAMPLE_FMT_FLTP;
            av_channel_layout_copy(&j->aframe->ch_layout, &st);
            j->aframe->sample_rate = UW_AUDIO_RATE;
            j->aframe->nb_samples = j->aenc->frame_size > 0 ? j->aenc->frame_size : 1024;
            av_frame_get_buffer(j->aframe, 0);
        }
    }
    if (!(j->fmt->oformat->flags & AVFMT_NOFILE) && avio_open(&j->fmt->pb, j->o.path, AVIO_FLAG_WRITE) < 0) {
        snprintf(err, errn, "无法写入 %s", j->o.path);
        export_free(j);
        return NULL;
    }
    AVDictionary *opts = NULL;
    if (uw_str_ends_with_ci(j->o.path, ".mp4") || uw_str_ends_with_ci(j->o.path, ".mov")) av_dict_set(&opts, "movflags", "+faststart", 0);
    if (avformat_write_header(j->fmt, &opts) < 0) { av_dict_free(&opts); snprintf(err, errn, "写入文件头失败"); export_free(j); return NULL; }
    av_dict_free(&opts);
    j->header_written = true;
    j->vframe = av_frame_alloc();
    j->vframe->format = j->venc->pix_fmt;
    j->vframe->width = j->o.width;
    j->vframe->height = j->o.height;
    av_frame_get_buffer(j->vframe, 32);
    j->pkt = av_packet_alloc();
    j->sws = sws_getContext(j->o.width, j->o.height, AV_PIX_FMT_RGBA, j->o.width, j->o.height, j->venc->pix_fmt, SWS_POINT, NULL, NULL, NULL);
    j->rgba = (u8 *)uw_alloc((size_t)j->o.width * j->o.height * 4);
    j->mixbuf = (f32 *)uw_alloc(sizeof(f32) * 2 * UW_AUDIO_RATE);
    j->aacbuf = (f32 *)uw_alloc(sizeof(f32) * 2 * UW_AUDIO_RATE);

    j->comp = composer_create();
    j->pb = playback_create(proj, false, NULL);        /* no audio device: time advances only per exported frame */
    playback_set_manual(j->pb, true);
    playback_seek(j->pb, s);
    playback_set_manual(j->pb, true);
    gfx_target_ensure(&j->canvas, proj->canvas_w, proj->canvas_h, UW_CANVAS_FORMAT, j->o.width < proj->canvas_w);
    gfx_target_ensure(&j->out_rt, j->o.width, j->o.height, DXGI_FORMAT_R8G8B8A8_UNORM, false);
    j->started = uw_time_now();
    snprintf(j->status, sizeof j->status, "准备中…");
    return j;
}

static bool encode_audio_chunk(ExportJob *j, bool flush) {
    int fs = j->aframe->nb_samples;
    while (j->aacbuf_n >= fs || (flush && j->aacbuf_n > 0)) {
        int n = UW_MIN(fs, j->aacbuf_n);
        av_frame_make_writable(j->aframe);
        f32 *l = (f32 *)j->aframe->data[0], *r = (f32 *)j->aframe->data[1];
        for (int i = 0; i < fs; i++) {
            l[i] = i < n ? j->aacbuf[i * 2] : 0;
            r[i] = i < n ? j->aacbuf[i * 2 + 1] : 0;
        }
        j->aframe->pts = j->audio_samples;
        j->audio_samples += fs;
        memmove(j->aacbuf, j->aacbuf + n * 2, sizeof(f32) * 2 * (size_t)(j->aacbuf_n - n));
        j->aacbuf_n -= n;
        if (avcodec_send_frame(j->aenc, j->aframe) < 0 || !write_packets(j, j->aenc, j->ast)) return false;
    }
    return true;
}

static void finish(ExportJob *j) {
    if (j->done) return;
    avcodec_send_frame(j->venc, NULL);
    write_packets(j, j->venc, j->vst);
    if (j->aenc) {
        encode_audio_chunk(j, true);
        avcodec_send_frame(j->aenc, NULL);
        write_packets(j, j->aenc, j->ast);
    }
    av_write_trailer(j->fmt);
    j->done = true;
    snprintf(j->status, sizeof j->status, "已完成 (%s)", j->vcodec_name);
    UW_LOGI("export: finished %s in %.1f s", j->o.path, uw_time_now() - j->started);
}

bool export_step(ExportJob *j, f64 budget) {
    if (j->done) return false;
    if (j->cancelled) { fail(j, "已取消"); return false; }
    f64 until = uw_time_now() + budget;
    while (uw_time_now() < until) {
        if (j->frame_index >= j->total_frames) { finish(j); return false; }
        f64 t = j->t0 + (f64)j->frame_index / j->o.fps;
        /* audio for this frame's duration */
        i64 a0 = (i64)llround((f64)j->frame_index * UW_AUDIO_RATE / j->o.fps);
        i64 a1 = (i64)llround((f64)(j->frame_index + 1) * UW_AUDIO_RATE / j->o.fps);
        int na = (int)(a1 - a0);
        playback_manual_video_time(j->pb, t);
        bool ready = playback_manual_video_ready(j->pb) && (!j->aenc || playback_manual_audio_ready(j->pb, t, na));
        if (!ready) {
            if (!j->wait_since) j->wait_since = uw_time_now();
            if (uw_time_now() - j->wait_since > 20.0) { fail(j, "解码超时 (帧 %lld)", (long long)j->frame_index); return false; }
            uw_sleep_ms(1);
            continue;
        }
        j->wait_since = 0;
        ComposeFrame cf;
        playback_compose_input(j->pb, &cf);
        composer_render(j->comp, &cf, &j->canvas);
        UwRect dst = { 0, 0, (f32)j->o.width, (f32)j->o.height };
        UwWarpParams wp;
        project_warp_params(j->proj, &wp);
        if (j->o.warp && wp.on) composer_present_warp(&j->canvas, j->out_rt.rtv, j->o.width, j->o.height, dst, (UwRect){ 0, 0, (f32)j->canvas.w, (f32)j->canvas.h }, &wp);
        else composer_present(&j->canvas, j->out_rt.rtv, j->o.width, j->o.height, dst, true);
        if (!gfx_readback_rgba8(&j->out_rt, j->rgba)) { fail(j, "GPU 读回失败"); return false; }
        av_frame_make_writable(j->vframe);
        const u8 *src[1] = { j->rgba };
        int sls[1] = { j->o.width * 4 };
        sws_scale(j->sws, src, sls, 0, j->o.height, j->vframe->data, j->vframe->linesize);
        j->vframe->pts = j->frame_index;
        if (avcodec_send_frame(j->venc, j->vframe) < 0 || !write_packets(j, j->venc, j->vst)) { fail(j, "视频编码失败"); return false; }
        if (j->aenc) {
            playback_manual_mix(j->pb, t, j->mixbuf, na);
            memcpy(j->aacbuf + j->aacbuf_n * 2, j->mixbuf, sizeof(f32) * 2 * (size_t)na);
            j->aacbuf_n += na;
            if (!encode_audio_chunk(j, false)) { fail(j, "音频编码失败"); return false; }
        }
        j->frame_index++;
    }
    f64 el = uw_time_now() - j->started;
    snprintf(j->status, sizeof j->status, "第 %lld / %lld 帧 · %.1f fps · %s", (long long)j->frame_index, (long long)j->total_frames,
             j->frame_index / UW_MAX(el, 0.001), j->vcodec_name);
    return true;
}

f32 export_progress(ExportJob *j) { return j->total_frames ? (f32)j->frame_index / (f32)j->total_frames : 0; }
const char *export_status(ExportJob *j) { return j->status; }
bool export_failed(ExportJob *j) { return j->failed; }
const char *export_error(ExportJob *j) { return j->err; }
f64 export_eta(ExportJob *j) {
    f64 el = uw_time_now() - j->started;
    if (j->frame_index < 5) return -1;
    return el / j->frame_index * (j->total_frames - j->frame_index);
}
void export_cancel(ExportJob *j) { j->cancelled = true; }

void export_free(ExportJob *j) {
    if (!j) return;
    if (j->pb) playback_destroy(j->pb);
    if (j->comp) composer_destroy(j->comp);
    gfx_target_release(&j->canvas);
    gfx_target_release(&j->out_rt);
    if (j->fmt) {
        if (j->fmt->pb) avio_closep(&j->fmt->pb);
        avformat_free_context(j->fmt);
    }
    avcodec_free_context(&j->venc);
    avcodec_free_context(&j->aenc);
    av_frame_free(&j->vframe);
    av_frame_free(&j->aframe);
    av_packet_free(&j->pkt);
    sws_freeContext(j->sws);
    if (j->failed && j->header_written) {
        wchar_t *w = uw_utf8_to_wide(j->o.path);
        DeleteFileW(w);
        uw_free(w);
    }
    uw_free(j->rgba);
    uw_free(j->mixbuf);
    uw_free(j->aacbuf);
    uw_free(j);
}

int export_run_blocking(UwProject *proj, const ExportOptions *o) {
    char err[256];
    ExportJob *j = export_start(proj, o, err, sizeof err);
    if (!j) { printf("export failed: %s\n", err); return 1; }
    f64 last = 0;
    while (export_step(j, 0.25)) {
        if (uw_time_now() - last > 1.0) { printf("\r%5.1f%%  %s   ", export_progress(j) * 100, export_status(j)); fflush(stdout); last = uw_time_now(); }
    }
    printf("\r%5.1f%%  %s\n", export_progress(j) * 100, export_failed(j) ? export_error(j) : export_status(j));
    int rc = export_failed(j) ? 1 : 0;
    export_free(j);
    return rc;
}
