/* Video understanding for the AI: analyse the main video (local scan + storyboards + DeepSeek looks at them), look
   closer at a time range, review the current design against the video, capture a still, recolour a design.
   The long ones are asynchronous (ApiAsync): scanning and network on a worker thread, rendering on the main thread. */
#include "api.h"
#include "../app/editor.h"
#include "../app/player_app.h"
#include "../app/settings.h"
#include "../project/project_json.h"
#include "../project/refl.h"
#include "../vision/video_scan.h"
#include "../vision/storyboard.h"
#include "../vision/vs_project.h"
#include "../ai/vision.h"
#include "../vision/ocr.h"
#include "../vision/asr.h"
#include "../base/thread.h"
#include "../app/ui_host.h"
#include "../ui/ui.h"
#include "../gfx/image.h"
#include <math.h>

#define OUT_STR(k, v) yyjson_mut_obj_add_strcpy(c->doc, c->out, k, v)
#define OUT_INT(k, v) yyjson_mut_obj_add_int(c->doc, c->out, k, (i64)(v))
#define OUT_REAL(k, v) yyjson_mut_obj_add_real(c->doc, c->out, k, v)
#define OUT_BOOL(k, v) yyjson_mut_obj_add_bool(c->doc, c->out, k, v)
#define OUT_VAL(k, v) yyjson_mut_obj_add_val(c->doc, c->out, k, v)

/* ---- the latest analysis (main thread) ------------------------------------------------------------------------ */
static struct {
    char      key[17];
    char     *dir;
    VsResult *dossier;          /* no per-sample data */
    char     *brief;            /* JSON text */
    AsrResult *speech;          /* what is said in the video (NULL: none / not recognised) */
} g_last;

static void hexc(UwColor c, char out[8]) {
    snprintf(out, 8, "#%02X%02X%02X", (int)lroundf(uw_saturate(c.r) * 255), (int)lroundf(uw_saturate(c.g) * 255), (int)lroundf(uw_saturate(c.b) * 255));
}
static f64 r2(f64 v) { return round(v * 100) / 100; }

static const char *editor_pkg_path(void) {
    return E->path && uw_str_ends_with_ci(E->path, ".uwv") ? E->path : NULL;
}

/* playlist clips, or one asset when `source` names a video asset */
static int snapshot_clips(ApiCall *c, VsClip **out) {
    *out = NULL;
    const char *src = api_str(c, "source");
    if (src && src[0] && strcmp(src, "playlist")) {
        const UwAsset *a = project_find_asset(E->proj, src);
        if (!a || (a->type != UW_ASSET_VIDEO && a->type != UW_ASSET_IMAGE)) { api_fail(c, "source 需要视频素材 ID 或 playlist"); return 0; }
        VsClip v;
        memset(&v, 0, sizeof v);
        if (a->blob && editor_pkg_path()) { snprintf(v.path, sizeof v.path, "%s", editor_pkg_path()); snprintf(v.blob, sizeof v.blob, "%s", a->blob); }
        else if (a->src_path) snprintf(v.path, sizeof v.path, "%s", a->src_path);
        else { api_fail(c, "素材 %s 没有可读取的文件", src); return 0; }
        snprintf(v.name, sizeof v.name, "%s", a->name ? a->name : a->id);
        v.is_image = a->type == UW_ASSET_IMAGE;
        v.out = a->info.duration > 0 ? a->info.duration : 10.0;
        uw_vec_push(*out, v);
        return 1;
    }
    int n = vs_clips_from_project(E->proj, editor_pkg_path(), out);
    if (!n) api_fail(c, "播放列表里没有视频，先导入主视频");
    return n;
}

/* ---- async job plumbing -------------------------------------------------------------------------------------- */
typedef enum { JOB_ANALYZE, JOB_INSPECT, JOB_REVIEW, JOB_LOOK } JobKind;

typedef struct VJob {
    JobKind   kind;
    UwThread *th;
    UwMutex   lock;
    char      progress[128];
    volatile long cancel;
    HttpCancel hc;
    volatile i32 done;
    bool      ok;
    char      err[512];
    VisionTarget target;
    VsClip   *clips;            /* vec */
    int       nclips;
    f64       t_started;
    /* analyze */
    VsDepth   depth;
    char      focus[600];
    bool      refresh, cached;
    char      key[17];
    char     *dir;
    VsResult *res;
    char     *brief;            /* JSON text */
    int       nimages;
    size_t    img_kb;
    int       tok_in, tok_out;
    f64       ai_seconds;
    int       ocr_frames, ocr_lines, closeups, zoomed;
    char      ocr_note[200];
    /* speech (recognised on this PC while the storyboards are made) */
    AsrResult *speech;
    char      speech_note[200];  /* why there is no speech text */
    UwThread *asr_th;
    volatile i32 asr_pct, asr_done;
    char      asr_err[200];
    char     *speech_ctx;        /* inspect: the lines said in the inspected range */
    /* inspect */
    f64       t0, t1;
    int       nframes;
    char      question[800];
    char      context[1200];
    f64      *times;            /* vec */
    char     *answer;
    /* review */
    UwProject *proj;            /* clone */
    OfflineRender *ren;
    int       ri;
    u8       *shots[6];
    int       sw[6], sh[6];
    f64       rtimes[6];
    int       nrt;
    bool      rendered;
    char     *design_text;
    SbImage   rimgs[2];
    int       nrimgs;
    char     *review;
    /* look_at */
    bool      lk_window;        /* the editor window instead of the canvas */
    u8       *lk_px;            /* target=image: the picture (RGBA), handed to look_compose */
    int       lk_pw, lk_ph;
    UwRect    lk_rect;          /* canvas px, or window px */
    int       lk_max, lk_segs, lk_iw, lk_ih;
    bool      lk_grid;
    f64       lk_time;
    char      lk_what[160], lk_file[600];
    int       lk_cw, lk_ch, lk_split[2];
    int       lk_seam_x;        /* corner looks: the canvas x of the corner, measured by the program */
    char      lk_seam[400];
    UwRect    vf;               /* video frame of the design */
    int       split[2];
    f32       bar_w;
} VJob;

static void job_progress(VJob *j, const char *fmt, ...) {
    char buf[128];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    uw_mutex_lock(&j->lock);
    snprintf(j->progress, sizeof j->progress, "%s", buf);
    uw_mutex_unlock(&j->lock);
}

static bool job_step(void *st, char *progress, size_t n);
static void look_step(VJob *j);
static void job_cancel(void *st) { VJob *j = (VJob *)st; j->cancel = 1; http_cancel(&j->hc); }

static void job_free(VJob *j) {
    if (j->th) uw_thread_join(j->th);
    uw_vec_free(j->clips);
    uw_free(j->dir);
    vs_free(j->res);
    uw_free(j->brief);
    asr_free(j->speech);
    uw_free(j->speech_ctx);
    uw_vec_free(j->times);
    uw_free(j->answer);
    uw_free(j->lk_px);
    if (j->ren) offline_render_free(j->ren);
    for (int i = 0; i < 6; i++) uw_free(j->shots[i]);
    if (j->proj) project_free(j->proj);
    uw_free(j->design_text);
    for (int i = 0; i < 2; i++) sb_image_free(&j->rimgs[i]);
    uw_free(j->review);
    memset(j->target.headers, 0, sizeof j->target.headers);     /* the key */
    uw_free(j);
}

static bool need_target(ApiCall *c, VJob *j) {
    const char *mock = getenv("UW_VISION_MOCK");
    if (mock && *mock) return true;
    char why[256];
    if (!vision_target_get(&j->target, why, sizeof why)) { api_fail(c, "看图需要 AI 供应商：%s", why); return false; }
    return true;
}

/* ---- analyze_video ------------------------------------------------------------------------------------------- */
static const char *k_overview_system =
    "你是展厅多媒体的视觉设计顾问。展厅是三面墙融合投影（左墙、中墙、右墙），中墙播放一段主视频，左右墙和中墙两侧的区域要为这段视频"
    "设计一套配套的视觉模板（背景、配色、文字、动效）。你看不到视频本身，只能看到程序替你挑出的画面（带编号和时间码的故事板拼图，以及几张高清单帧）、"
    "程序逐帧测量出的数据，以及视频声音在本机识别出的讲稿（有人声时）。请像看过整段视频一样准确地总结它，并给出设计建议。只写画面里确实能看到的内容；看不清、不确定的放进 uncertain，"
    "不要编造。颜色一律以测量数据为准，不要自己估计色号。只输出一个 JSON 对象。";

static const char *k_overview_schema =
    "输出一个 JSON 对象，字段如下（都要有，内容简洁）：\n"
    "{\n"
    " \"subject\": \"一句话说明视频讲什么（60 字内）\",\n"
    " \"industry\": \"行业 / 领域\",\n"
    " \"occasion_audience\": \"适合的场合与观众（40 字内）\",\n"
    " \"chapters\": [{\"t0\": 秒, \"t1\": 秒, \"summary\": \"这一段的内容（50 字内）\"}],\n"
    " \"text_seen\": [{\"text\": \"画面上读到的文字原文\", \"t\": 秒, \"confidence\": \"high|medium|low\"}],\n"
    " \"brands\": [\"机构 / 品牌 / Logo 名称\"],\n"
    " \"visual_style\": \"画面风格：实拍 / 动画 / AI 插画 / 图表 / UI 动效等（40 字内）\",\n"
    " \"mood\": [\"情绪关键词\"],\n"
    " \"motifs\": [\"反复出现的视觉元素\"],\n"
    " \"typography\": \"画面里字体的风格（30 字内）\",\n"
    " \"pacing\": \"节奏（平缓 / 适中 / 快）和依据（40 字内）\",\n"
    " \"color_story\": \"配色特点，引用测量到的颜色（60 字内）\",\n"
    " \"narration_summary\": \"讲稿 / 旁白 / 现场讲话说了什么（80 字内；没有讲稿写空字符串）\",\n"
    " \"key_lines\": [{\"text\": \"讲稿里适合上墙的原句（按画面文字改正明显的同音错字，40 字内）\", \"t\": 秒}],\n"
    " \"design\": {\"concept\": \"左右墙的设计概念（100 字内）\", \"left_wall\": \"...\", \"right_wall\": \"...\",\n"
    "            \"side_areas\": \"中墙两侧区域怎样与视频边缘衔接（引用测量的边缘色）\",\n"
    "            \"title_ideas\": [\"适合上墙的标题或标语，来自视频内容\"], \"avoid\": \"应避免的做法\"},\n"
    " \"uncertain\": [{\"t0\": 秒, \"t1\": 秒, \"question\": \"需要细看才能确认的问题\"}],\n"
    " \"need_closer\": [{\"frame\": 画面编号, \"why\": \"这张画面里有看起来重要、但故事板和文字特写里都读不清的字\"}]\n"
    "}\n"
    "数量上限：chapters 最多 12 段且按时间覆盖全片；text_seen 最多 25 条，优先标题、机构名、标语；mood 最多 6 个；motifs 最多 8 个；"
    "title_ideas 最多 4 条；key_lines 最多 5 条（没有讲稿时为空数组）；uncertain 最多 3 条；"
    "need_closer 最多 4 个（程序会把这些画面的原图拿给你再读一次，已经读清的不要列）。";

static void analyze_progress(void *user, f32 frac, const char *what) {
    VJob *j = (VJob *)user;
    job_progress(j, "%s %d%%", what, (int)(frac * 100));
}

static bool load_cached(VJob *j) {
    char *dp = uw_path_join(j->dir, "dossier.json"), *bp = uw_path_join(j->dir, "brief.json");
    void *dd = NULL, *bd = NULL;
    size_t dn = 0, bn = 0;
    bool ok = uw_read_file(dp, &dd, &dn) && uw_read_file(bp, &bd, &bn);
    if (ok) {
        yyjson_doc *b = yyjson_read((const char *)bd, bn, 0);
        yyjson_val *root = b ? yyjson_doc_get_root(b) : NULL;
        const char *focus = yyjson_get_str(yyjson_obj_get(root, "focus"));
        ok = root && (int)yyjson_get_int(yyjson_obj_get(root, "depth")) == (int)j->depth && !strcmp(focus ? focus : "", j->focus) &&
             yyjson_obj_get(root, "brief");
        {   /* a canned test answer (UW_VISION_MOCK) never stands in for a real one */
            const char *mock = getenv("UW_VISION_MOCK"), *model = yyjson_get_str(yyjson_obj_get(root, "model"));
            if (ok && model && !strcmp(model, "mock") && !(mock && *mock)) ok = false;
        }
        if (ok) {
            j->res = vs_from_json((const char *)dd, dn);
            char *bs = yyjson_val_write(yyjson_obj_get(root, "brief"), 0, NULL);
            j->brief = uw_strdup(bs);
            free(bs);
            j->nimages = (int)yyjson_get_int(yyjson_obj_get(root, "images"));
            const char *sn = yyjson_get_str(yyjson_obj_get(root, "speech_note"));
            snprintf(j->speech_note, sizeof j->speech_note, "%s", sn ? sn : "");
            ok = j->res != NULL;
            bool had_speech = yyjson_get_bool(yyjson_obj_get(root, "speech"));
            if (ok && !had_speech) {
                /* analysed before the speech component was installed (or with it switched off): do it again with the sound */
                bool final_reason = strstr(j->speech_note, "没有声音") || strstr(j->speech_note, "没有识别到讲话") || strstr(j->speech_note, "超过");
                const char *off = getenv("UW_VISION_ASR");
                char why[200];
                if (!final_reason && !(off && off[0] == '0') && asr_available(why, sizeof why)) {
                    ok = false;
                    vs_free(j->res);
                    j->res = NULL;
                    uw_free(j->brief);
                    j->brief = NULL;
                    j->speech_note[0] = 0;
                }
            }
            if (ok && had_speech) {
                char *tp = uw_path_join(j->dir, "transcript.json");
                void *td = NULL;
                size_t tn = 0;
                if (uw_read_file(tp, &td, &tn)) j->speech = asr_from_json((const char *)td, tn);
                uw_free(td);
                uw_free(tp);
            }
        }
        if (b) yyjson_doc_free(b);
    }
    uw_free(dd);
    uw_free(bd);
    uw_free(dp);
    uw_free(bp);
    return ok;
}

/* ---- reading the text in the frames -------------------------------------------------------------------------- */
typedef struct Crop { int frame; u8 *px; int w, h; } Crop;

static int utf8_chars(const char *s) { int n = 0; for (; *s; s++) n += ((u8)*s & 0xC0) != 0x80; return n; }

/* close-up sheets: one cropped line per row, the frame number on the left */
static void pack_closeups(VJob *j, Crop *crops, SbImage **imgs) {
    const int LABW = 110, MAXW = 1700, GAP = 10, MAXPIX = 1250000;
    size_t i = 0;
    for (int made = 0; i < uw_vec_len(crops) && made < 2; made++) {
        size_t a = i;
        int H = GAP, W = 0;
        while (i < uw_vec_len(crops) && (H + crops[i].h + GAP) * MAXW <= MAXPIX) { H += crops[i].h + GAP; W = UW_MAX(W, crops[i].w); i++; }
        if (i == a) break;
        W = UW_MIN(MAXW, LABW + W + GAP);
        u8 *px = (u8 *)uw_alloc((size_t)W * H * 4);
        for (size_t k = 0; k < (size_t)W * H; k++) { px[k * 4] = px[k * 4 + 1] = px[k * 4 + 2] = 24; px[k * 4 + 3] = 255; }
        int y = GAP;
        for (size_t k = a; k < i; k++) {
            Crop *c = &crops[k];
            char lab[16];
            snprintf(lab, sizeof lab, "#%d", c->frame);
            sb_draw_label(px, W, H, 8, y + (c->h - 21) / 2, lab, 3, 0xFFD54A);
            for (int yy = 0; yy < c->h; yy++) memcpy(px + ((size_t)(y + yy) * W + LABW) * 4, c->px + (size_t)yy * c->w * 4, (size_t)UW_MIN(c->w, W - LABW) * 4);
            y += c->h + GAP;
        }
        SbImage im;
        if (sb_encode_jpg(px, W, H, 90, &im)) {
            snprintf(im.name, sizeof im.name, "closeup_%d.jpg", made + 1);
            snprintf(im.caption, sizeof im.caption, "文字特写 %d：故事板里字太小的地方，从原画面裁出放大（左侧黄字是画面编号）", made + 1);
            char *p = uw_path_join(j->dir, im.name);
            uw_write_file(p, im.jpg, im.len);
            uw_free(p);
            uw_vec_push(*imgs, im);
            j->closeups++;
        }
        uw_free(px);
    }
}

/* OCR every chosen frame: close-ups of small text go into *imgs; returns the clean lines as hint text */
static char *read_text(VJob *j, SbImage **imgs) {
    char why[256];
    const char *off = getenv("UW_VISION_OCR");          /* tests: UW_VISION_OCR=0 -> storyboards only */
    if (off && off[0] == '0') { snprintf(j->ocr_note, sizeof j->ocr_note, "未做本机文字识别（已关闭）"); return NULL; }
    if (!ocr_available(why, sizeof why)) { snprintf(j->ocr_note, sizeof j->ocr_note, "未做本机文字识别：%s", why); return NULL; }
    f32 aspect = j->res->height > 0 ? (f32)j->res->width / j->res->height : 16.0f / 9.0f;
    int tile_w = sb_tile_width(aspect);
    /* measured (3 real videos + a 4K small-text test): the hints added nothing, once even pulled a wrong line into the
       brief, so they are off by default; the close-ups and the second look do the work. UW_VISION_OCR_HINTS=1 turns them on. */
    const char *hv = getenv("UW_VISION_OCR_HINTS");
    bool hints_on = hv && hv[0] == '1';
    VsReader *rd = vs_reader_new(j->clips, j->nclips);
    Crop *crops = NULL;
    UwStr hints = { 0 };
    int np = (int)uw_vec_len(j->res->picks);
    for (int i = 0; i < np && !j->cancel; i++) {
        job_progress(j, "识别画面文字 %d/%d", i + 1, np);
        u8 *px = NULL;
        int w, h;
        if (!vs_reader_grab(rd, j->res->picks[i].t, 1920, 1920, &px, &w, &h)) continue;
        OcrLine *lines = NULL;
        char e[160];
        if (ocr_run(px, w, h, &lines, e, sizeof e)) {
            j->ocr_frames++;
            bool first = true;
            int per_frame = 0;
            for (size_t k = 0; k < uw_vec_len(lines); k++) {
                OcrLine *l = &lines[k];
                if (l->conf < 0.5f || utf8_chars(l->text) < 2) continue;
                j->ocr_lines++;
                if (hints_on && l->conf >= 0.85f && hints.len < 3000) {
                    if (first) uw_str_appendf(&hints, "#%d：", i + 1);
                    uw_str_appendf(&hints, "「%s」", l->text);
                    first = false;
                }
                /* would the line be too small to read in its storyboard tile? */
                f32 tile_h = l->h * (f32)tile_w / (f32)w;
                if (tile_h >= 16.0f || per_frame >= 4 || uw_vec_len(crops) >= 30) continue;
                per_frame++;
                f32 pad = l->h * 0.25f;
                int cx = (int)UW_MAX(0, l->x - pad), cy = (int)UW_MAX(0, l->y - pad);
                int cw = (int)UW_MIN(w - cx, l->w + 2 * pad), chh = (int)UW_MIN(h - cy, l->h + 2 * pad);
                f32 s = 40.0f / chh;                                   /* text about 32 px tall */
                int ow = (int)(cw * s), oh = 40;
                if (ow > 1560) { oh = (int)(oh * 1560.0f / ow); ow = 1560; }
                if (ow < 8 || oh < 8) continue;
                Crop c = { i + 1, (u8 *)uw_alloc((size_t)ow * oh * 4), ow, oh };
                vs_resize_rgba(px + ((size_t)cy * w + cx) * 4, cw, chh, w * 4, c.px, ow, oh);
                uw_vec_push(crops, c);
            }
            if (!first) uw_str_append(&hints, "\n");
        }
        uw_vec_free(lines);
        uw_free(px);
    }
    vs_reader_free(rd);
    pack_closeups(j, crops, imgs);
    for (size_t k = 0; k < uw_vec_len(crops); k++) uw_free(crops[k].px);
    uw_vec_free(crops);
    return hints.ptr;
}

static const char *k_closer_system =
    "你在帮展厅设计师读视频画面里的文字。只根据图片，按从上到下的顺序照原文写出看得到的每一行文字；看不清的写「看不清」，不要猜。只输出一个 JSON 对象。";

/* the AI asked for a closer look at some frames (need_closer): read them at full size and merge into text_seen */
static void zoom_closer(VJob *j) {
    yyjson_doc *bd = yyjson_read(j->brief, strlen(j->brief), 0);
    yyjson_val *nc = yyjson_obj_get(yyjson_doc_get_root(bd), "need_closer");
    int frames[4], nf = 0;
    size_t i, n;
    yyjson_val *it;
    yyjson_arr_foreach(nc, i, n, it) {
        int f = (int)yyjson_get_num(yyjson_obj_get(it, "frame"));
        if (f >= 1 && f <= (int)uw_vec_len(j->res->picks) && nf < 4) {
            bool dup = false;
            for (int k = 0; k < nf; k++) dup |= frames[k] == f;
            if (!dup) frames[nf++] = f;
        }
    }
    if (!nf || j->cancel) { yyjson_doc_free(bd); return; }
    job_progress(j, "AI 要细看 %d 张画面", nf);
    f32 aspect = j->res->height > 0 ? (f32)j->res->width / j->res->height : 16.0f / 9.0f;
    VsReader *rd = vs_reader_new(j->clips, j->nclips);
    SbImage ims[4];
    VisionImg vi[4];
    int ni = 0;
    UwStr u = { 0 };
    uw_str_append(&u, "下面几张是故事板里这些画面的原图：");
    for (int k = 0; k < nf; k++) {
        if (!sb_frame(rd, j->res->picks[frames[k] - 1].t, aspect, &ims[ni])) continue;
        vi[ni].jpg = ims[ni].jpg;
        vi[ni].len = ims[ni].len;
        uw_str_appendf(&u, "%s第 %d 张 = 画面 #%d（%.1f 秒）", ni ? "，" : "", ni + 1, frames[k], j->res->picks[frames[k] - 1].t);
        ni++;
    }
    vs_reader_free(rd);
    uw_str_append(&u, "。\n输出 JSON：{\"frames\": [{\"frame\": 画面编号, \"lines\": [\"从上到下的每一行文字\"]}]}");
    VisionReply rep;
    char err[256];
    if (ni && vision_ask(&j->target, "closer", k_closer_system, u.ptr, vi, ni, true, 2500, &j->hc, &rep, err, sizeof err)) {
        yyjson_doc *rd2 = vision_parse_json(rep.text);
        if (rd2) {
            yyjson_mut_doc *m = yyjson_mut_doc_new(NULL);
            yyjson_mut_val *root = yyjson_val_mut_copy(m, yyjson_doc_get_root(bd));
            yyjson_mut_doc_set_root(m, root);
            yyjson_mut_val *ts = yyjson_mut_obj_get(root, "text_seen");
            if (!yyjson_mut_is_arr(ts)) { ts = yyjson_mut_arr(m); yyjson_mut_obj_put(root, yyjson_mut_str(m, "text_seen"), ts); }
            size_t fi, fn;
            yyjson_val *fv;
            yyjson_arr_foreach(yyjson_obj_get(yyjson_doc_get_root(rd2), "frames"), fi, fn, fv) {
                int f = (int)yyjson_get_num(yyjson_obj_get(fv, "frame"));
                if (f < 1 || f > (int)uw_vec_len(j->res->picks)) continue;
                size_t li, ln;
                yyjson_val *lv;
                yyjson_arr_foreach(yyjson_obj_get(fv, "lines"), li, ln, lv) {
                    const char *s = yyjson_get_str(lv);
                    if (!s || !s[0] || strstr(s, "看不清")) continue;
                    yyjson_mut_val *o = yyjson_mut_obj(m);
                    yyjson_mut_obj_add_strcpy(m, o, "text", s);
                    yyjson_mut_obj_add_real(m, o, "t", r2(j->res->picks[f - 1].t));
                    yyjson_mut_obj_add_str(m, o, "confidence", "high");
                    yyjson_mut_obj_add_str(m, o, "source", "原图细看");
                    yyjson_mut_arr_append(ts, o);
                }
            }
            char *s = yyjson_mut_write(m, 0, NULL);
            if (s) { uw_free(j->brief); j->brief = uw_strdup(s); free(s); }
            yyjson_mut_doc_free(m);
            yyjson_doc_free(rd2);
            j->zoomed = ni;
            j->tok_in += rep.prompt_tokens;
            j->tok_out += rep.completion_tokens;
        }
        vision_reply_free(&rep);
    }
    for (int k = 0; k < ni; k++) sb_image_free(&ims[k]);
    uw_free(u.ptr);
    yyjson_doc_free(bd);
}

/* ---- what is said in the video (local speech recognition) ----------------------------------------------------- */
#define SPEECH_MAX_MINUTES 45        /* the sound track is held in memory at 16 kHz while it is recognised */

static void asr_progress(void *user, f32 frac) { uw_atomic_store32(&((VJob *)user)->asr_pct, (i32)(frac * 100)); }

static int asr_main(void *user) {
    VJob *j = (VJob *)user;
    j->speech = asr_run(j->res->audio, uw_vec_len(j->res->audio), asr_progress, j, &j->cancel, j->asr_err, sizeof j->asr_err);
    uw_atomic_store32(&j->asr_done, 1);
    return 0;
}

/* decides whether the sound track is recognised; false + speech_note when not */
static bool speech_wanted(VJob *j) {
    const char *off = getenv("UW_VISION_ASR");          /* tests: UW_VISION_ASR=0 -> picture only */
    char why[200];
    if (off && off[0] == '0') { snprintf(j->speech_note, sizeof j->speech_note, "未使用声音（已关闭）"); return false; }
    if (vs_total_duration(j->clips, j->nclips) > SPEECH_MAX_MINUTES * 60.0) {
        snprintf(j->speech_note, sizeof j->speech_note, "未使用声音：视频超过 %d 分钟", SPEECH_MAX_MINUTES);
        return false;
    }
    if (!asr_available(why, sizeof why)) { snprintf(j->speech_note, sizeof j->speech_note, "未使用声音：%s", why); return false; }
    return true;
}

/* waits for the recognition started after the scan, saves the transcript, returns the prompt section (uw_alloc'ed, may be "") */
static char *speech_collect(VJob *j) {
    if (!j->asr_th) return uw_strdup("");
    while (!uw_atomic_load32(&j->asr_done)) {
        job_progress(j, "识别视频里的讲话 %d%%", (int)uw_atomic_load32(&j->asr_pct));
        uw_sleep_ms(120);
    }
    uw_thread_join(j->asr_th);
    j->asr_th = NULL;
    uw_vec_free(j->res->audio);
    j->res->audio = NULL;
    if (!j->speech) { snprintf(j->speech_note, sizeof j->speech_note, "未使用声音：%s", j->asr_err[0] ? j->asr_err : "识别失败"); return uw_strdup(""); }
    char *js = asr_to_json(j->speech), *tp = uw_path_join(j->dir, "transcript.json");
    uw_write_file(tp, js, strlen(js));
    uw_free(tp);
    uw_free(js);
    if (!uw_vec_len(j->speech->segs)) {
        snprintf(j->speech_note, sizeof j->speech_note, "视频的声音里没有识别到讲话（可能只有音乐）");
        asr_free(j->speech);
        j->speech = NULL;
        return uw_strdup("视频的声音里没有识别到讲话（可能只有音乐或环境声）。\n\n");
    }
    const AsrResult *a = j->speech;
    const char *ln = !strcmp(a->language, "zh") ? "中文" : !strcmp(a->language, "en") ? "英文" : !strcmp(a->language, "ja") ? "日文" :
                     !strcmp(a->language, "ko") ? "韩文" : !strcmp(a->language, "yue") ? "粤语" : "未知";
    char *lines = asr_prompt_text(a, 6000);
    UwStr u = { 0 };
    uw_str_appendf(&u, "视频声音的讲稿（本机语音识别 SenseVoice，共 %d 句、约 %.0f 秒人声，主要是%s；方括号里是时间。可能有同音错字、漏字，"
                       "方言和嘈杂的现场声错得更多：人名、机构名、专有名词一律以画面上的文字为准，讲稿只用来理解内容）：\n%s",
                   (int)uw_vec_len(a->segs), a->speech_seconds, ln, lines);
    if (a->n_bgm || a->n_applause || a->n_laughter) {
        uw_str_append(&u, "声音里还听到：");
        if (a->n_bgm) uw_str_append(&u, "背景音乐 ");
        if (a->n_applause) uw_str_append(&u, "掌声 ");
        if (a->n_laughter) uw_str_append(&u, "笑声 ");
        uw_str_append(&u, "\n");
    }
    uw_str_append(&u, "\n");
    uw_free(lines);
    return u.ptr;
}

static int analyze_main(void *user) {
    VJob *j = (VJob *)user;
    if (!j->refresh && load_cached(j)) { j->cached = true; j->ok = true; uw_atomic_store32(&j->done, 1); return 0; }
    job_progress(j, "扫描画面 0%%");
    char err[256];
    bool want_speech = speech_wanted(j);
    j->res = vs_analyze(j->clips, j->nclips, j->depth, want_speech, analyze_progress, j, &j->cancel, err, sizeof err);
    if (!j->res) { snprintf(j->err, sizeof j->err, "%s", err); uw_atomic_store32(&j->done, 1); return 0; }
    vs_drop_samples(j->res);
    /* the speech is recognised on its own thread while the storyboards are made and the text in the frames is read */
    if (want_speech && !j->res->has_audio) snprintf(j->speech_note, sizeof j->speech_note, "视频没有声音");
    else if (want_speech && uw_vec_len(j->res->audio) > ASR_RATE / 2) j->asr_th = uw_thread_start("uw-asr", asr_main, j);
    char *js = vs_to_json(j->res);
    char *dp = uw_path_join(j->dir, "dossier.json");
    uw_write_file(dp, js, strlen(js));
    uw_free(dp);
    uw_free(js);
    /* storyboards */
    job_progress(j, "制作故事板");
    VsReader *rd = vs_reader_new(j->clips, j->nclips);
    SbImage *imgs = NULL;
    int ni = sb_build(rd, j->res, j->dir, &imgs, analyze_progress, j, &j->cancel);
    vs_reader_free(rd);
    if (j->cancel || ni == 0) {
        snprintf(j->err, sizeof j->err, "%s", j->cancel ? "已取消" : "无法从视频里取出画面");
        sb_free(imgs);
        if (j->asr_th) { j->cancel = 1; uw_thread_join(j->asr_th); j->asr_th = NULL; }
        uw_atomic_store32(&j->done, 1);
        return 0;
    }
    /* text in the frames: found locally (PP-OCRv5), small text enlarged for the vision model, clean lines as hints */
    char *ocr_hints = read_text(j, &imgs);
    ni = (int)uw_vec_len(imgs);
    char *speech = speech_collect(j);
    if (j->cancel) {
        snprintf(j->err, sizeof j->err, "已取消");
        uw_free(ocr_hints);
        uw_free(speech);
        sb_free(imgs);
        uw_atomic_store32(&j->done, 1);
        return 0;
    }
    /* ask */
    UwStr u = { 0 };
    char *sum = vs_summary_text(j->res), *tab = sb_frame_table(j->res);
    uw_str_appendf(&u, "%s- 画面编号与时间：%s\n\n图片：", sum, tab);
    for (int i = 0; i < ni; i++) uw_str_appendf(&u, "%s第 %d 张是%s", i ? "；" : "", i + 1, imgs[i].caption);
    uw_str_appendf(&u, "。故事板里每格下方印着编号和时间码；文字特写里每块左侧印着它来自的画面编号。\n\n");
    if (ocr_hints && ocr_hints[0])
        uw_str_appendf(&u, "本机文字识别（PP-OCRv5）在各画面里找到的文字（可能有错字，只作参考，一律以图片为准）：\n%s\n", ocr_hints);
    uw_free(ocr_hints);
    uw_str_append(&u, speech);
    uw_free(speech);
    if (j->focus[0]) uw_str_appendf(&u, "用户特别关心：%s\n\n", j->focus);
    uw_str_append(&u, k_overview_schema);
    uw_free(sum);
    uw_free(tab);
    VisionImg *vi = (VisionImg *)uw_alloc(sizeof(VisionImg) * (size_t)ni);
    for (int i = 0; i < ni; i++) { vi[i].jpg = imgs[i].jpg; vi[i].len = imgs[i].len; j->img_kb += imgs[i].len / 1024; }
    j->nimages = ni;
    {   /* kept next to the storyboards: exactly what the AI was told (the "what the AI saw" viewer, debugging) */
        char *pp = uw_path_join(j->dir, "overview_prompt.txt");
        uw_write_file(pp, u.ptr, u.len);
        uw_free(pp);
    }
    job_progress(j, "AI 正在看 %d 张画面", ni);
    VisionReply rep;
    bool ok = vision_ask(&j->target, "overview", k_overview_system, u.ptr, vi, ni, true, 8000, &j->hc, &rep, j->err, sizeof j->err);
    uw_free(vi);
    sb_free(imgs);
    uw_free(u.ptr);
    if (ok) {
        yyjson_doc *bd = vision_parse_json(rep.text);
        if (!bd) { snprintf(j->err, sizeof j->err, "AI 的回答不是有效的 JSON"); ok = false; }
        else {
            char *bs = yyjson_write(bd, 0, NULL);
            j->brief = uw_strdup(bs);
            free(bs);
            yyjson_doc_free(bd);
            j->tok_in = rep.prompt_tokens;
            j->tok_out = rep.completion_tokens;
            j->ai_seconds = rep.seconds;
            zoom_closer(j);                 /* frames the AI could not read: once more at full size */
            /* cache: brief + how it was made */
            yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
            yyjson_mut_val *o = yyjson_mut_obj(d);
            yyjson_mut_obj_add_int(d, o, "depth", (int)j->depth);
            yyjson_mut_obj_add_strcpy(d, o, "focus", j->focus);
            yyjson_mut_obj_add_strcpy(d, o, "model", j->target.model[0] ? j->target.model : "mock");
            yyjson_mut_obj_add_int(d, o, "images", ni);
            yyjson_mut_obj_add_int(d, o, "prompt_tokens", rep.prompt_tokens);
            yyjson_mut_obj_add_int(d, o, "completion_tokens", rep.completion_tokens);
            yyjson_mut_obj_add_real(d, o, "seconds", r2(rep.seconds));
            yyjson_mut_obj_add_bool(d, o, "speech", j->speech != NULL);
            yyjson_mut_obj_add_strcpy(d, o, "speech_note", j->speech_note);
            yyjson_doc *b2 = yyjson_read(j->brief, strlen(j->brief), 0);
            yyjson_mut_obj_add_val(d, o, "brief", yyjson_val_mut_copy(d, yyjson_doc_get_root(b2)));
            yyjson_mut_doc_set_root(d, o);
            char *out = yyjson_mut_write(d, YYJSON_WRITE_PRETTY_TWO_SPACES, NULL);
            char *bp = uw_path_join(j->dir, "brief.json");
            uw_write_file(bp, out, strlen(out));
            uw_free(bp);
            free(out);
            yyjson_doc_free(b2);
            yyjson_mut_doc_free(d);
        }
    }
    vision_reply_free(&rep);
    j->ok = ok;
    uw_atomic_store32(&j->done, 1);
    return 0;
}

static void *analyze_start(ApiCall *c) {
    VJob *j = UW_NEW(VJob);
    j->kind = JOB_ANALYZE;
    j->nclips = snapshot_clips(c, &j->clips);
    if (!j->nclips || !need_target(c, j)) { job_free(j); return NULL; }
    const char *dp = api_str(c, "depth");
    j->depth = dp && !strcmp(dp, "quick") ? VS_QUICK : dp && !strcmp(dp, "detailed") ? VS_DETAILED : VS_STANDARD;
    snprintf(j->focus, sizeof j->focus, "%s", api_str(c, "focus") ? api_str(c, "focus") : "");
    j->refresh = api_bool(c, "refresh", false);
    vs_cache_key(j->clips, j->nclips, j->key);
    j->dir = vs_cache_dir(j->key);
    j->t_started = uw_time_now();
    if (!g_settings.ai_vision_notice) { g_settings.ai_vision_notice = true; settings_save(); }
    job_progress(j, "准备");
    j->th = uw_thread_start("uw-vision", analyze_main, j);
    return j;
}

static yyjson_mut_val *measured_json(yyjson_mut_doc *d, const VsResult *r) {
    yyjson_mut_val *m = yyjson_mut_obj(d);
    char hx[8];
    yyjson_mut_obj_add_real(d, m, "duration", r2(r->duration));
    yyjson_mut_val *pal = yyjson_mut_arr(d);
    for (int i = 0; i < r->npal; i++) {
        yyjson_mut_val *p = yyjson_mut_obj(d);
        hexc(r->palette[i].c, hx);
        yyjson_mut_obj_add_strcpy(d, p, "hex", hx);
        yyjson_mut_obj_add_real(d, p, "share", r2(r->palette[i].ratio));
        yyjson_mut_arr_append(pal, p);
    }
    yyjson_mut_obj_add_val(d, m, "palette", pal);
    hexc(r->edge_l, hx); yyjson_mut_obj_add_strcpy(d, m, "edge_left", hx);
    hexc(r->edge_r, hx); yyjson_mut_obj_add_strcpy(d, m, "edge_right", hx);
    hexc(r->first_color, hx); yyjson_mut_obj_add_strcpy(d, m, "first_frame_color", hx);
    hexc(r->last_color, hx); yyjson_mut_obj_add_strcpy(d, m, "last_frame_color", hx);
    yyjson_mut_obj_add_real(d, m, "brightness", r2(r->bright_mean));
    yyjson_mut_obj_add_real(d, m, "saturation", r2(r->sat_mean));
    yyjson_mut_obj_add_strcpy(d, m, "warmth", r->warm_mean < -0.04f ? "偏冷" : r->warm_mean > 0.04f ? "偏暖" : "中性");
    yyjson_mut_obj_add_strcpy(d, m, "motion", r->motion_mean < 0.03f ? "平静" : r->motion_mean < 0.08f ? "适中" : "强烈");
    yyjson_mut_obj_add_real(d, m, "cuts_per_min", r2(r->cuts_per_min));
    yyjson_mut_obj_add_int(d, m, "shots", (i64)uw_vec_len(r->segs));
    if (r->has_audio && r->bpm > 0 && r->bpm_conf > 1.3f) yyjson_mut_obj_add_real(d, m, "music_bpm", round(r->bpm));
    yyjson_mut_obj_add_bool(d, m, "has_audio", r->has_audio);
    yyjson_mut_val *kt = yyjson_mut_arr(d);
    for (size_t i = 0; i < uw_vec_len(r->picks); i++) yyjson_mut_arr_add_real(d, kt, r2(r->picks[i].t));
    yyjson_mut_obj_add_val(d, m, "frames_seen", kt);
    return m;
}

static bool analyze_finish(void *st, ApiCall *c) {
    VJob *j = (VJob *)st;
    bool ok = j->ok && j->brief && j->res;
    if (!ok) api_fail(c, "%s", j->err[0] ? j->err : "分析失败");
    else {
        yyjson_doc *bd = yyjson_read(j->brief, strlen(j->brief), 0);
        OUT_STR("analysis_id", j->key);
        OUT_BOOL("cached", j->cached);
        OUT_INT("images_sent", j->nimages);
        OUT_REAL("seconds", r2(uw_time_now() - j->t_started));
        if (!j->cached) {
            OUT_INT("prompt_tokens", j->tok_in);
            OUT_INT("completion_tokens", j->tok_out);
            if (j->ocr_note[0]) OUT_STR("text_reading", j->ocr_note);
            else {
                yyjson_mut_val *tr = yyjson_mut_obj(c->doc);
                yyjson_mut_obj_add_int(c->doc, tr, "frames_ocr", j->ocr_frames);
                yyjson_mut_obj_add_int(c->doc, tr, "lines_found", j->ocr_lines);
                yyjson_mut_obj_add_int(c->doc, tr, "closeup_images", j->closeups);
                yyjson_mut_obj_add_int(c->doc, tr, "frames_reread", j->zoomed);
                OUT_VAL("text_reading", tr);
            }
        }
        if (j->speech) {
            yyjson_mut_val *sp = yyjson_mut_obj(c->doc);
            yyjson_mut_obj_add_int(c->doc, sp, "lines", (i64)uw_vec_len(j->speech->segs));
            yyjson_mut_obj_add_real(c->doc, sp, "speech_seconds", r2(j->speech->speech_seconds));
            yyjson_mut_obj_add_strcpy(c->doc, sp, "language", j->speech->language);
            if (!j->cached) yyjson_mut_obj_add_real(c->doc, sp, "recognition_seconds", r2(j->speech->seconds));
            yyjson_mut_obj_add_strcpy(c->doc, sp, "note", "声音在本机识别成文字（SenseVoice），已和画面一起交给 AI；brief 里的 narration_summary / key_lines 来自它");
            OUT_VAL("speech", sp);
        } else if (j->speech_note[0]) OUT_STR("speech", j->speech_note);
        OUT_VAL("measured", measured_json(c->doc, j->res));
        if (bd) OUT_VAL("brief", yyjson_val_mut_copy(c->doc, yyjson_doc_get_root(bd)));
        OUT_STR("storyboard_dir", j->dir);
        OUT_STR("note", "颜色以 measured 为准（程序测量）。brief 由 AI 看故事板得出：读到的文字 confidence 低的不要直接上墙；"
                        "有 uncertain 时可用 inspect_video 细看；设计完成后用 review_design 检查。");
        if (bd) yyjson_doc_free(bd);
        /* remember it for inspect_video / review_design */
        snprintf(g_last.key, sizeof g_last.key, "%s", j->key);
        uw_free(g_last.dir);
        g_last.dir = uw_strdup(j->dir);
        vs_free(g_last.dossier);
        g_last.dossier = j->res;
        j->res = NULL;
        uw_free(g_last.brief);
        g_last.brief = uw_strdup(j->brief);
        asr_free(g_last.speech);
        g_last.speech = j->speech;
        j->speech = NULL;
    }
    job_free(j);
    return ok;
}

/* ---- inspect_video ------------------------------------------------------------------------------------------- */
static int inspect_main(void *user) {
    VJob *j = (VJob *)user;
    VsReader *rd = vs_reader_new(j->clips, j->nclips);
    SbImage im;
    memset(&im, 0, sizeof im);
    f32 aspect = 16.0f / 9.0f;
    {   /* aspect of the picture at t0 */
        u8 *px = NULL;
        int w, h;
        if (vs_reader_grab(rd, j->t0, 320, 320, &px, &w, &h)) { aspect = (f32)w / (f32)h; uw_free(px); }
    }
    job_progress(j, "取画面");
    bool single = uw_vec_len(j->times) == 1;
    bool ok = single ? sb_frame(rd, j->times[0], aspect, &im) : sb_sheet(rd, j->times, (int)uw_vec_len(j->times), 1, aspect, &im, &j->cancel);
    vs_reader_free(rd);
    if (!ok) { snprintf(j->err, sizeof j->err, "%s", j->cancel ? "已取消" : "无法取出这段画面"); uw_atomic_store32(&j->done, 1); return 0; }
    if (j->dir) {               /* keep it for the "what the AI saw" viewer */
        char nm[64];
        snprintf(nm, sizeof nm, "inspect_%d.jpg", (int)(j->t0 * 10));
        char *p = uw_path_join(j->dir, nm);
        uw_write_file(p, im.jpg, im.len);
        uw_free(p);
    }
    UwStr u = { 0 };
    if (single) uw_str_appendf(&u, "下面是视频第 %.1f 秒的一张高清画面。\n", j->times[0]);
    else {
        uw_str_appendf(&u, "下面是视频 %.1f–%.1f 秒的 %d 张画面拼成的故事板，每格下方印着编号和时间：", j->t0, j->t1, (int)uw_vec_len(j->times));
        for (size_t i = 0; i < uw_vec_len(j->times); i++) uw_str_appendf(&u, "%s#%d=%.1fs", i ? " " : "", (int)i + 1, j->times[i]);
        uw_str_append(&u, "\n");
    }
    if (j->context[0]) uw_str_appendf(&u, "已知背景：%s\n", j->context);
    if (j->speech_ctx && j->speech_ctx[0])
        uw_str_appendf(&u, "这段时间里视频的声音（本机语音识别，可能有错字，专有名词以画面为准）：\n%s", j->speech_ctx);
    uw_str_appendf(&u, "\n问题：%s\n\n请直接回答，引用画面编号或时间；读文字时照原文写；看不清就说看不清，不要猜。", j->question);
    VisionImg vi = { im.jpg, im.len };
    j->nimages = 1;
    j->img_kb = im.len / 1024;
    job_progress(j, "AI 正在细看");
    VisionReply rep;
    ok = vision_ask(&j->target, "inspect", "你在帮展厅设计师查看一段视频的画面。只根据图片回答。", u.ptr, &vi, 1, false, 2000, &j->hc, &rep, j->err, sizeof j->err);
    uw_free(u.ptr);
    sb_image_free(&im);
    if (ok) { j->answer = uw_strdup(rep.text); j->tok_in = rep.prompt_tokens; j->tok_out = rep.completion_tokens; }
    vision_reply_free(&rep);
    j->ok = ok;
    uw_atomic_store32(&j->done, 1);
    return 0;
}

static bool in_transition(const VsResult *r, f64 t) {
    for (size_t i = 0; r && i < uw_vec_len(r->trans); i++) if (t >= r->trans[i].t0 - 0.1 && t <= r->trans[i].t1 + 0.1) return true;
    return false;
}

static void *inspect_start(ApiCall *c) {
    VJob *j = UW_NEW(VJob);
    j->kind = JOB_INSPECT;
    if (!api_has(c, "start")) { api_fail(c, "缺少 start（秒）"); job_free(j); return NULL; }
    const char *q = api_str(c, "question");
    if (!q || !q[0]) { api_fail(c, "缺少 question（想确认什么）"); job_free(j); return NULL; }
    j->nclips = snapshot_clips(c, &j->clips);
    if (!j->nclips || !need_target(c, j)) { job_free(j); return NULL; }
    f64 dur = vs_total_duration(j->clips, j->nclips);
    j->t0 = UW_CLAMP(api_num(c, "start", 0), 0.0, UW_MAX(dur - 0.05, 0.0));
    j->t1 = UW_CLAMP(api_num(c, "end", j->t0), j->t0, dur);
    int n = (int)UW_CLAMP(api_num(c, "frames", 9), 4, 12);
    if (j->t1 - j->t0 < 0.6) uw_vec_push(j->times, j->t0);       /* one large frame: reading small text */
    else {
        for (int i = 0; i < n; i++) {
            f64 t = j->t0 + (j->t1 - j->t0) * (i + 0.5) / n;
            for (int k = 0; k < 6 && in_transition(g_last.dossier, t); k++) t += 0.2;     /* step out of a dissolve */
            uw_vec_push(j->times, UW_MIN(t, j->t1));
        }
    }
    snprintf(j->question, sizeof j->question, "%s", q);
    vs_cache_key(j->clips, j->nclips, j->key);
    if (g_last.brief) {
        yyjson_doc *b = yyjson_read(g_last.brief, strlen(g_last.brief), 0);
        const char *s = yyjson_get_str(yyjson_obj_get(yyjson_doc_get_root(b), "subject"));
        if (s) snprintf(j->context, sizeof j->context, "这段视频是：%s", s);
        if (b) yyjson_doc_free(b);
        j->dir = uw_strdup(g_last.dir);
    }
    if (g_last.speech && !strcmp(g_last.key, j->key)) {      /* same video as the last analysis */
        UwStr sc = { 0 };
        for (size_t i = 0; i < uw_vec_len(g_last.speech->segs) && sc.len < 1500; i++) {
            const AsrSeg *sg = &g_last.speech->segs[i];
            if (sg->t1 < j->t0 - 3 || sg->t0 > j->t1 + 3) continue;
            uw_str_appendf(&sc, "[%d:%02d] %s\n", (int)sg->t0 / 60, (int)sg->t0 % 60, sg->text);
        }
        j->speech_ctx = sc.ptr;
    }
    j->t_started = uw_time_now();
    job_progress(j, "准备");
    j->th = uw_thread_start("uw-vision", inspect_main, j);
    return j;
}

static bool inspect_finish(void *st, ApiCall *c) {
    VJob *j = (VJob *)st;
    bool ok = j->ok && j->answer;
    if (!ok) api_fail(c, "%s", j->err[0] ? j->err : "细看失败");
    else {
        OUT_STR("answer", j->answer);
        yyjson_mut_val *ts = yyjson_mut_arr(c->doc);
        for (size_t i = 0; i < uw_vec_len(j->times); i++) yyjson_mut_arr_add_real(c->doc, ts, r2(j->times[i]));
        OUT_VAL("frames", ts);
        OUT_REAL("seconds", r2(uw_time_now() - j->t_started));
    }
    job_free(j);
    return ok;
}

/* ---- review_design ------------------------------------------------------------------------------------------- */
static const char *k_review_system =
    "你是展厅多媒体的资深视觉设计师，正在检查一套三面墙融合投影的设计：中墙播放主视频，左右墙和中墙两侧区域是为这段视频做的配套设计。"
    "请严格、具体地挑问题，每个问题都给出可以直接执行的改法。只输出一个 JSON 对象。";

static int review_main(void *user) {
    VJob *j = (VJob *)user;
    UwStr u = { 0 };
    uw_str_appendf(&u, "画布 %d×1080，左墙 0–%d，中墙 %d–%d（主视频画面框 x=%.0f–%.0f），右墙 %d–%d；中墙两侧区域各宽约 %.0f 像素。\n",
                   j->proj->canvas_w, j->split[0], j->split[0], j->split[1], j->vf.x, j->vf.x + j->vf.w, j->split[1], j->proj->canvas_w, j->bar_w);
    uw_str_appendf(&u, "第 1 张图：整张画布在视频的 %d 个时间点的样子（从上到下：", j->nrt);
    for (int i = 0; i < j->nrt; i++) uw_str_appendf(&u, "%s%.1f 秒%s", i ? "、" : "", j->rtimes[i], j->rtimes[i] < 0.05 ? "（开场首帧）" : "");
    uw_str_append(&u, "）。\n第 2 张图：第一个时间点的左右两个墙角放大（左：左墙右端 + 中墙左侧区域 + 视频左边缘；右：对称）。\n");
    /* the job's own copies (g_last belongs to the main thread); cut on character boundaries */
    if (j->brief) uw_str_appendf(&u, "\n主视频简报（AI 先前看视频得出）：%.*s\n", (int)vision_utf8_prefix(j->brief, 1500), j->brief);
    if (j->design_text) uw_str_appendf(&u, "\n当前设计（程序描述）：\n%.*s\n", (int)vision_utf8_prefix(j->design_text, 3000), j->design_text);
    if (j->focus[0]) uw_str_appendf(&u, "\n用户特别关心：%s\n", j->focus);
    uw_str_append(&u,
        "\n按这些方面检查：1 配色与视频在每个时间点是否协调；2 墙角是否自然衔接（中墙两侧区域与视频边缘、与左右墙）；"
        "3 文字是否清楚（字号、对比度、是否越界或被裁切）；4 两侧是否抢了视频的风头（太亮、太花、动效太多）；5 风格是否与视频一致；"
        "6 开场首帧（0.0 秒那一行）是否完整好看：观众最先看到它，每次循环开头也会看到；入场动画还没开始时背景层是透明的，常常露出灰色或空白的底色——这算问题。\n"
        "输出 JSON：{\"score\": 1~10, \"summary\": \"总体评价（60 字内）\", \"issues\": [{\"region\": \"left|right|bar_left|bar_right|center|all\", "
        "\"problem\": \"问题\", \"fix\": \"具体改法（颜色写色号、位置写方向）\", \"severity\": \"high|medium|low\"}], \"good\": [\"做得好的地方\"]}，"
        "issues 最多 8 条，按严重程度排序。");
    VisionImg vi[2];
    for (int i = 0; i < j->nrimgs; i++) { vi[i].jpg = j->rimgs[i].jpg; vi[i].len = j->rimgs[i].len; }
    job_progress(j, "AI 正在检查效果图");
    VisionReply rep;
    bool ok = vision_ask(&j->target, "review", k_review_system, u.ptr, vi, j->nrimgs, true, 4000, &j->hc, &rep, j->err, sizeof j->err);
    uw_free(u.ptr);
    if (ok) {
        yyjson_doc *d = vision_parse_json(rep.text);
        if (!d) { snprintf(j->err, sizeof j->err, "AI 的回答不是有效的 JSON"); ok = false; }
        else { char *s = yyjson_write(d, 0, NULL); j->review = uw_strdup(s); free(s); yyjson_doc_free(d); }
        j->tok_in = rep.prompt_tokens;
        j->tok_out = rep.completion_tokens;
    }
    vision_reply_free(&rep);
    j->ok = ok;
    uw_atomic_store32(&j->done, 1);
    return 0;
}

static void blit_scaled(u8 *dst, int dw, int dh, int x, int y, int w, int h, const u8 *src, int sw, int sh, int sx, int sy, int cw, int ch) {
    UW_UNUSED(sh);
    u8 *tmp = (u8 *)uw_alloc((size_t)w * h * 4);
    vs_resize_rgba(src + ((size_t)sy * sw + sx) * 4, cw, ch, sw * 4, tmp, w, h);
    for (int yy = 0; yy < h && y + yy < dh; yy++) memcpy(dst + ((size_t)(y + yy) * dw + x) * 4, tmp + (size_t)yy * w * 4, (size_t)UW_MIN(w, dw - x) * 4);
    uw_free(tmp);
}

/* the two review images from the rendered canvases */
static void build_review_images(VJob *j) {
    const int W = 1800, LH = 28;
    int cw = j->sw[0], ch = j->sh[0];
    int sh = (int)((f64)W * ch / cw);
    int H = j->nrt * (sh + LH);
    u8 *px = (u8 *)uw_alloc((size_t)W * H * 4);
    for (size_t i = 0; i < (size_t)W * H; i++) px[i * 4 + 3] = 255;
    for (int i = 0; i < j->nrt; i++) {
        if (!j->shots[i]) continue;
        blit_scaled(px, W, H, 0, i * (sh + LH), W, sh, j->shots[i], j->sw[i], j->sh[i], 0, 0, j->sw[i], j->sh[i]);
        char lab[32];
        int m = (int)(j->rtimes[i] / 60);
        snprintf(lab, sizeof lab, "#%d %02d:%04.1f", i + 1, m, j->rtimes[i] - m * 60);
        sb_draw_label(px, W, H, 6, i * (sh + LH) + sh + 4, lab, 3, 0xFFFFFF);
    }
    if (sb_encode_jpg(px, W, H, 85, &j->rimgs[0])) { snprintf(j->rimgs[0].name, sizeof j->rimgs[0].name, "review_canvas.jpg"); j->nrimgs = 1; }
    uw_free(px);
    /* corners of the first shot */
    if (j->shots[0]) {
        int lx0 = UW_MAX(0, j->split[0] - 900), lx1 = UW_MIN(cw, (int)(j->vf.x + 540));
        int rx0 = UW_MAX(0, (int)(j->vf.x + j->vf.w - 540)), rx1 = UW_MIN(cw, j->split[1] + 900);
        int th = 600;
        int lw = (int)((f64)(lx1 - lx0) * th / ch), rw = (int)((f64)(rx1 - rx0) * th / ch);
        if (lx1 > lx0 + 8 && rx1 > rx0 + 8) {
            int W2 = lw + 24 + rw;
            u8 *p2 = (u8 *)uw_alloc((size_t)W2 * th * 4);
            for (size_t i = 0; i < (size_t)W2 * th; i++) p2[i * 4 + 3] = 255;
            blit_scaled(p2, W2, th, 0, 0, lw, th, j->shots[0], cw, ch, lx0, 0, lx1 - lx0, ch);
            blit_scaled(p2, W2, th, lw + 24, 0, rw, th, j->shots[0], cw, ch, rx0, 0, rx1 - rx0, ch);
            if (sb_encode_jpg(p2, W2, th, 88, &j->rimgs[1])) { snprintf(j->rimgs[1].name, sizeof j->rimgs[1].name, "review_corners.jpg"); j->nrimgs = 2; }
            uw_free(p2);
        }
    }
    if (g_last.dir)
        for (int i = 0; i < j->nrimgs; i++) { char *p = uw_path_join(g_last.dir, j->rimgs[i].name); uw_write_file(p, j->rimgs[i].jpg, j->rimgs[i].len); uw_free(p); }
}

static void *review_start(ApiCall *c) {
    VJob *j = UW_NEW(VJob);
    j->kind = JOB_REVIEW;
    if (!need_target(c, j)) { job_free(j); return NULL; }
    j->proj = project_clone(E->proj);
    if (!j->proj || !uw_vec_len(j->proj->clips)) { api_fail(c, "播放列表里没有视频"); job_free(j); return NULL; }
    f64 dur = project_timeline_duration(j->proj);
    yyjson_val *ts = api_val(c, "times");
    size_t i, n;
    yyjson_val *it;
    yyjson_arr_foreach(ts, i, n, it) if (j->nrt < 3 && yyjson_is_num(it)) j->rtimes[j->nrt++] = UW_CLAMP(yyjson_get_num(it), 0.0, UW_MAX(dur - 0.1, 0.0));
    if (!j->nrt && g_last.dossier && fabs(g_last.dossier->duration - dur) < 1.0)     /* the analysed hero frames: different looks */
        for (size_t k = 0; k < uw_vec_len(g_last.dossier->picks) && j->nrt < 3; k++)
            if (g_last.dossier->picks[k].hero) j->rtimes[j->nrt++] = g_last.dossier->picks[k].t;
    if (!j->nrt) { j->rtimes[0] = dur * 0.15; j->rtimes[1] = dur * 0.5; j->rtimes[2] = dur * 0.85; j->nrt = 3; }
    {   /* plus the opening frame: what the audience sees first (and at every loop start) */
        bool have0 = false;
        for (int k = 0; k < j->nrt; k++) if (j->rtimes[k] < 0.05) have0 = true;
        if (!have0) j->rtimes[j->nrt++] = 0.0;
    }
    snprintf(j->focus, sizeof j->focus, "%s", api_str(c, "focus") ? api_str(c, "focus") : "");
    if (g_last.brief) j->brief = uw_strdup(g_last.brief);
    char *desc = api_exec_json("describe_canvas", NULL);
    j->design_text = uw_strdup(desc ? desc : "");
    free(desc);
    j->vf = project_video_frame(j->proj);
    j->split[0] = j->proj->split[0];
    j->split[1] = j->proj->split[1];
    j->bar_w = project_bar_width(j->proj);
    j->ren = offline_render_new(j->proj);
    offline_render_seek(j->ren, j->rtimes[0]);
    j->t_started = uw_time_now();
    job_progress(j, "渲染效果图 1/%d", j->nrt);
    return j;
}

static bool job_step(void *st, char *progress, size_t n) {
    VJob *j = (VJob *)st;
    if (j->kind == JOB_LOOK) look_step(j);
    if (j->kind == JOB_REVIEW && !j->rendered) {      /* GPU work: main thread, one poll per frame */
        if (j->cancel) { snprintf(j->err, sizeof j->err, "已取消"); j->rendered = true; uw_atomic_store32(&j->done, 1); }
        else {
            u8 *px;
            int w, h;
            int r = offline_render_poll(j->ren, &px, &w, &h);
            if (r != 0) {
                if (r > 0) { j->shots[j->ri] = px; j->sw[j->ri] = w; j->sh[j->ri] = h; }
                if (++j->ri < j->nrt) { offline_render_seek(j->ren, j->rtimes[j->ri]); job_progress(j, "渲染效果图 %d/%d", j->ri + 1, j->nrt); }
                else {
                    j->rendered = true;
                    offline_render_free(j->ren);
                    j->ren = NULL;
                    if (!j->shots[0]) { snprintf(j->err, sizeof j->err, "渲染效果图超时（视频解码没有就绪）"); uw_atomic_store32(&j->done, 1); }
                    else {
                        build_review_images(j);
                        j->th = uw_thread_start("uw-vision", review_main, j);
                    }
                }
            }
        }
    }
    uw_mutex_lock(&j->lock);
    f64 el = uw_time_now() - j->t_started;
    snprintf(progress, n, "%s · %.0f 秒", j->progress, el);
    uw_mutex_unlock(&j->lock);
    return uw_atomic_load32(&j->done) != 0;
}

/* ---- look_at: a chosen part of the canvas or of the window ---------------------------------------------------- */
static void px_line(u8 *px, int W, int H, int x0, int y0, int x1, int y1, f32 a) {     /* axis-aligned, blended white */
    for (int y = UW_MAX(y0, 0); y <= y1 && y < H; y++)
        for (int x = UW_MAX(x0, 0); x <= x1 && x < W; x++) {
            u8 *p = px + ((size_t)y * W + x) * 4;
            for (int k = 0; k < 3; k++) p[k] = (u8)(p[k] + (255 - p[k]) * a);
        }
}

/* crops lk_rect out of a picture and lays it out for the vision model: a very wide strip is cut into pieces stacked
   top to bottom (a 7:1 wall strip shrunk to one image would be a few pixels high), each labelled with its x range */
static bool look_compose(VJob *j, const u8 *src, int sw, int sh) {
    int x0 = (int)UW_CLAMP(j->lk_rect.x, 0, sw - 8), y0 = (int)UW_CLAMP(j->lk_rect.y, 0, sh - 8);
    int cw = (int)UW_CLAMP(j->lk_rect.w, 8, sw - x0), ch = (int)UW_CLAMP(j->lk_rect.h, 8, sh - y0);
    j->lk_rect = (UwRect){ (f32)x0, (f32)y0, (f32)cw, (f32)ch };
    f32 aspect = (f32)cw / (f32)ch;
    int segs = aspect > 3.2f ? UW_MIN(4, (int)ceilf(aspect / 2.4f)) : 1;
    int segw = cw / segs;
    const int LH = segs > 1 ? 26 : 0;
    f32 k = UW_MIN((f32)j->lk_max / (f32)UW_MAX(segw, ch), 2.0f);          /* small crops are enlarged at most 2x */
    if (segs > 1) k = UW_MIN(k, (f32)j->lk_max / (f32)(segs * ch));        /* the stack must fit the size too */
    int W = UW_MAX(16, (int)(segw * k)), SH = UW_MAX(16, (int)(ch * k)), H = segs * (SH + LH);
    u8 *px = (u8 *)uw_alloc((size_t)W * H * 4);
    for (size_t i = 0; i < (size_t)W * H; i++) { px[i * 4] = px[i * 4 + 1] = px[i * 4 + 2] = 20; px[i * 4 + 3] = 255; }
    for (int s = 0; s < segs; s++) {
        int sx = x0 + s * segw, yy = s * (SH + LH);
        blit_scaled(px, W, H, 0, yy, W, SH, src, sw, sh, sx, y0, segw, ch);
        if (j->lk_grid) {
            /* labelled lines at round canvas coordinates, about 6 across */
            static const int steps[] = { 10, 20, 50, 100, 200, 500, 1000, 2000 };
            int step = 2000;
            for (int q = 0; q < 8; q++) if (segw / steps[q] <= 7) { step = steps[q]; break; }
            for (int gx = (sx / step + 1) * step; gx < sx + segw; gx += step) {
                int X = (int)((gx - sx) * k);
                px_line(px, W, H, X, yy, X, yy + SH - 1, 0.45f);
                char lab[16];
                snprintf(lab, sizeof lab, "%d", gx);
                sb_draw_label(px, W, H, X + 3, yy + 3, lab, 2, 0xFFE066);
            }
            for (int gy = (y0 / step + 1) * step; gy < y0 + ch; gy += step) {
                int Y = yy + (int)((gy - y0) * k);
                px_line(px, W, H, 0, Y, W - 1, Y, 0.45f);
                char lab[16];
                snprintf(lab, sizeof lab, "%d", gy);
                sb_draw_label(px, W, H, 3, Y + 3, lab, 2, 0x66E0FF);
            }
        }
        if (segs > 1) {
            char lab[48];
            snprintf(lab, sizeof lab, "%d/%d  X %d-%d", s + 1, segs, sx, sx + segw);
            sb_draw_label(px, W, H, 6, yy + SH + 4, lab, 2, 0xFFFFFF);
        }
    }
    bool ok = sb_encode_jpg(px, W, H, 88, &j->rimgs[0]);
    uw_free(px);
    if (!ok) return false;
    j->nrimgs = 1;
    j->lk_segs = segs;
    j->lk_iw = W;
    j->lk_ih = H;
    char *dir = vs_cache_dir("looks"), nm[64];
    snprintf(nm, sizeof nm, "look_%lld.jpg", (long long)(uw_time_now() * 1000));
    char *p = uw_path_join(dir, nm);
    uw_write_file(p, j->rimgs[0].jpg, j->rimgs[0].len);
    snprintf(j->lk_file, sizeof j->lk_file, "%s", p);
    uw_free(p);
    uw_free(dir);
    return true;
}

static int look_main(void *user) {
    VJob *j = (VJob *)user;
    UwStr u = { 0 };
    if (j->lk_window) uw_str_appendf(&u, "下面是展厅编播软件编辑器窗口的截图（%s）。\n", j->lk_what);
    else if (j->lk_pw > 0) uw_str_appendf(&u, "下面是用户提供的一张图片（%s，%d×%d 像素）。\n", j->lk_what, j->lk_pw, j->lk_ph);
    else {
        uw_str_appendf(&u, "下面是展厅画布在第 %.1f 秒的渲染结果（%s）。整张画布 %d×%d 像素：左墙 X 0–%d，中墙 X %d–%d，右墙 X %d–%d。"
                           "图里是画布上 X %d–%d、Y %d–%d 的部分。\n", j->lk_time, j->lk_what, j->lk_cw, j->lk_ch, j->lk_split[0], j->lk_split[0],
                       j->lk_split[1], j->lk_split[1], j->lk_cw, (int)j->lk_rect.x, (int)(j->lk_rect.x + j->lk_rect.w), (int)j->lk_rect.y,
                       (int)(j->lk_rect.y + j->lk_rect.h));
        if (j->lk_segs > 1) uw_str_appendf(&u, "这一部分很宽，所以从左到右切成 %d 段、自上而下排列，每段下方标着它的 X 范围。\n", j->lk_segs);
        if (j->lk_grid) uw_str_append(&u, "图上的细线是坐标参考线，黄字是画布 X 坐标，蓝字是画布 Y 坐标；回答位置时请用这些坐标。\n");
    }
    uw_str_appendf(&u, "\n要看的问题：%s\n\n请直接回答，只说图里确实能看到的；看不清就说看不清。指出问题时说明在画面的什么位置。", j->question);
    VisionImg vi = { j->rimgs[0].jpg, j->rimgs[0].len };
    j->nimages = 1;
    job_progress(j, "AI 正在看这块画面");
    VisionReply rep;
    bool ok = vision_ask(&j->target, "look", "你在帮展厅设计师检查画面效果。只根据图片回答，简洁、具体。", u.ptr, &vi, 1, false, 1500, &j->hc, &rep, j->err, sizeof j->err);
    uw_free(u.ptr);
    if (ok) { j->answer = uw_strdup(rep.text); j->tok_in = rep.prompt_tokens; j->tok_out = rep.completion_tokens; }
    vision_reply_free(&rep);
    j->ok = ok;
    uw_atomic_store32(&j->done, 1);
    return 0;
}

static bool rect_arg(ApiCall *c, const char *key, UwRect *out) {
    yyjson_val *a = api_val(c, key);
    if (!yyjson_is_arr(a) || yyjson_arr_size(a) != 4) return false;
    f64 v[4];
    for (int k = 0; k < 4; k++) v[k] = yyjson_get_num(yyjson_arr_get(a, (size_t)k));
    if (v[2] < 8 || v[3] < 8) return false;
    *out = (UwRect){ (f32)v[0], (f32)v[1], (f32)v[2], (f32)v[3] };
    return true;
}

static void *look_start(ApiCall *c) {
    VJob *j = UW_NEW(VJob);
    j->kind = JOB_LOOK;
    if (!need_target(c, j)) { job_free(j); return NULL; }
    const char *q = api_str(c, "question"), *target = api_str(c, "target");
    snprintf(j->question, sizeof j->question, "%s", q && q[0] ? q : "描述这块画面里看到的内容，并指出明显的问题（文字是否清楚、有没有被裁切或重叠、配色是否协调）。");
    j->lk_max = (int)UW_CLAMP(api_num(c, "max_size", 1280), 256, 2048);
    j->lk_grid = api_bool(c, "grid", false);
    j->lk_window = target && !strcmp(target, "window");
    if (target && !strcmp(target, "image")) {
        /* a picture: an image asset of the project, or a file (attachments the user pasted into the chat) */
        const char *aid = api_str(c, "asset"), *path = api_str(c, "path");
        const UwAsset *a = aid ? project_find_asset(E->proj, aid) : NULL;
        if (aid && !a) { api_fail(c, "找不到素材 %s（list_assets 查看）", aid); job_free(j); return NULL; }
        if (a && a->type != UW_ASSET_IMAGE) { api_fail(c, "素材 %s 不是图片", aid); job_free(j); return NULL; }
        if (a) path = a->src_path;
        if (!path || !path[0]) { api_fail(c, "target=image 需要 asset（图片素材 ID）或 path（图片文件）"); job_free(j); return NULL; }
        if (!image_load_rgba(path, &j->lk_pw, &j->lk_ph, &j->lk_px)) { api_fail(c, "无法读取图片 %s", path); job_free(j); return NULL; }
        j->lk_rect = (UwRect){ 0, 0, (f32)j->lk_pw, (f32)j->lk_ph };
        snprintf(j->lk_what, sizeof j->lk_what, "%s", a && a->name ? a->name : uw_path_filename(path));
        j->t_started = uw_time_now();
        job_progress(j, "读取图片");
        return j;
    }
    if (j->lk_window) {
        /* a panel of the editor, or any rectangle of the window */
        const char *panel = api_str(c, "panel");
        if (!panel || !panel[0]) panel = "all";
        UwRect all = ui_rect_of(CLAY_ID("root")), r = all;
        UwRect centre = ui_rect_of(CLAY_ID("centre")), card = ui_rect_of(CLAY_ID("canvas-card"));
        if (!strcmp(panel, "left")) r = ui_rect_of(CLAY_ID("left"));
        else if (!strcmp(panel, "canvas")) r = card;
        else if (!strcmp(panel, "timeline")) r = (UwRect){ centre.x, card.y + card.h, centre.w, centre.y + centre.h - (card.y + card.h) };
        else if (!strcmp(panel, "inspector")) r = ui_rect_of(CLAY_ID("right"));
        else if (!strcmp(panel, "ai")) r = ui_rect_of(CLAY_ID("ai"));
        else if (strcmp(panel, "all")) { api_fail(c, "panel 只能是 all / left / canvas / timeline / inspector / ai"); job_free(j); return NULL; }
        bool custom = rect_arg(c, "rect", &r);
        if (r.w < 8 || r.h < 8) { api_fail(c, "界面的「%s」部分现在没有显示（面板可能被收起）", panel); job_free(j); return NULL; }
        j->lk_rect = r;
        snprintf(j->lk_what, sizeof j->lk_what, "%s", custom ? "指定的矩形" : !strcmp(panel, "all") ? "整个窗口" : !strcmp(panel, "left") ? "左侧面板" :
                 !strcmp(panel, "canvas") ? "画布预览区" : !strcmp(panel, "timeline") ? "时间轴" : !strcmp(panel, "inspector") ? "右侧属性面板" : "AI 助手面板");
        if (!ui_host_capture_request()) { api_fail(c, "现在没有编辑器窗口（命令行模式），只能看画布：target 用 canvas"); job_free(j); return NULL; }
        j->t_started = uw_time_now();
        job_progress(j, "截取界面");
        return j;
    }
    /* the canvas: a region, a layer, or any rectangle, at a time */
    j->proj = project_clone(E->proj);
    if (!j->proj) { api_fail(c, "没有打开的项目"); job_free(j); return NULL; }
    UwProject *p = j->proj;
    j->lk_cw = p->canvas_w;
    j->lk_ch = p->canvas_h;
    j->lk_split[0] = p->split[0];
    j->lk_split[1] = p->split[1];
    UwRect r = { 0, 0, (f32)p->canvas_w, (f32)p->canvas_h };
    const char *region = api_str(c, "region"), *layer = api_str(c, "layer");
    snprintf(j->lk_what, sizeof j->lk_what, "整张画布");
    if (layer && layer[0]) {
        bool found = false;
        for (int w = 0; w < UW_REGION_COUNT && !found; w++)
            for (size_t i = 0; i < uw_vec_len(p->walls[w].layers) && !found; i++) {
                const UwLayer *l = &p->walls[w].layers[i];
                if (strcmp(l->id, layer) && !(l->name && !strcmp(l->name, layer))) continue;
                UwRect wr = project_wall_rect(p, (UwWallId)w);
                f32 lw = UW_MAX(l->w * UW_MAX(l->scale, 0.05f), 40.0f), lh = UW_MAX(l->h * UW_MAX(l->scale, 0.05f), 40.0f);
                f32 mx = UW_MAX(lw * 0.25f, 60.0f), my = UW_MAX(lh * 0.25f, 60.0f);          /* some surroundings */
                r = (UwRect){ wr.x + l->x - lw * 0.5f - mx, wr.y + l->y - lh * 0.5f - my, lw + mx * 2, lh + my * 2 };
                snprintf(j->lk_what, sizeof j->lk_what, "%s上的图层「%s」和它周围", project_wall_name((UwWallId)w), l->name ? l->name : l->id);
                found = true;
            }
        if (!found) { api_fail(c, "找不到图层 %s（list_layers 查看）", layer); job_free(j); return NULL; }
    } else if (region && region[0] && strcmp(region, "all")) {
        int w = !strcmp(region, "left") ? UW_WALL_LEFT : !strcmp(region, "center") ? UW_WALL_CENTER : !strcmp(region, "right") ? UW_WALL_RIGHT :
                !strcmp(region, "bar_left") ? UW_ZONE_BAR_LEFT : !strcmp(region, "bar_right") ? UW_ZONE_BAR_RIGHT : -1;
        if (!strcmp(region, "video")) { r = project_video_frame(p); snprintf(j->lk_what, sizeof j->lk_what, "中墙的视频画面框"); }
        else if (!strcmp(region, "corner_left") || !strcmp(region, "corner_right")) {
            /* where a side wall meets the centre wall: the place colours have to blend */
            bool left = !strcmp(region, "corner_left");
            f32 sx = (f32)(left ? p->split[0] : p->split[1]);
            r = (UwRect){ sx - 900, 0, 1800, (f32)p->canvas_h };
            j->lk_seam_x = (int)sx;
            snprintf(j->lk_what, sizeof j->lk_what, "%s与中墙相接的墙角两侧", left ? "左墙" : "右墙");
        } else if (w < 0) { api_fail(c, "region 只能是 all / left / center / right / bar_left / bar_right / video / corner_left / corner_right"); job_free(j); return NULL; }
        else {
            r = project_wall_rect(p, (UwWallId)w);
            if (r.w < 8) { api_fail(c, "「%s」现在宽度为 0（没有这个区域）", project_wall_name((UwWallId)w)); job_free(j); return NULL; }
            snprintf(j->lk_what, sizeof j->lk_what, "%s", project_wall_name((UwWallId)w));
        }
    }
    if (rect_arg(c, "rect", &r)) snprintf(j->lk_what, sizeof j->lk_what, "指定的矩形");
    j->lk_rect = r;
    f64 dur = project_timeline_duration(p);
    f64 t = api_num(c, "time", -1);
    if (t < 0) {                     /* no time given: the playhead, but not the opening seconds where layers are still flying in */
        t = editor_time();
        if (t < 2.5) t = UW_MIN(2.5, dur * 0.5);
    }
    j->lk_time = UW_CLAMP(t, 0.0, UW_MAX(dur - 0.05, 0.0));
    j->ren = offline_render_new(p);
    offline_render_seek(j->ren, j->lk_time);
    j->t_started = uw_time_now();
    job_progress(j, "渲染画面");
    return j;
}

/* Brightness and colour on both sides of a wall corner, measured from the rendered canvas: a vision model cannot judge a subtle
 * step reliably (it says "hard edge" and "continuous" about the same picture), numbers can. */
static void seam_measure(VJob *j, const u8 *px, int w, int h) {
    f64 sum[2][3] = { { 0 } };
    int band = 64, x0 = j->lk_seam_x;
    for (int side = 0; side < 2; side++)
        for (int y = 0; y < h; y += 2)
            for (int x = 0; x < band; x++) {
                const u8 *q = px + ((size_t)y * w + (side ? x0 + 4 + x : x0 - 4 - band + x)) * 4;
                for (int c = 0; c < 3; c++) sum[side][c] += q[c];
            }
    f64 n = (f64)band * ((h + 1) / 2), luma[2];
    int rgb[2][3];
    for (int side = 0; side < 2; side++) {
        for (int c = 0; c < 3; c++) rgb[side][c] = (int)(sum[side][c] / n + 0.5);
        luma[side] = 0.2126 * rgb[side][0] + 0.7152 * rgb[side][1] + 0.0722 * rgb[side][2];
    }
    f64 dl = luma[1] - luma[0];
    f64 dc = sqrt((f64)(rgb[0][0] - rgb[1][0]) * (rgb[0][0] - rgb[1][0]) + (f64)(rgb[0][1] - rgb[1][1]) * (rgb[0][1] - rgb[1][1]) +
                  (f64)(rgb[0][2] - rgb[1][2]) * (rgb[0][2] - rgb[1][2]));
    const char *verdict = dc < 6 ? "衔接自然，不需要再改" : dc < 14 ? "有轻微差别，现场基本看不出，可以接受" : "差别明显，需要让两侧底色一致";
    snprintf(j->lk_seam, sizeof j->lk_seam,
             "程序实测（墙角 x=%d 两侧各 %d px 的平均值）：左侧 #%02X%02X%02X 亮度 %.0f，右侧 #%02X%02X%02X 亮度 %.0f，亮度差 %+.0f，色差 %.0f（0~255）。结论：%s。",
             x0, band, rgb[0][0], rgb[0][1], rgb[0][2], luma[0], rgb[1][0], rgb[1][1], rgb[1][2], luma[1], dl, dc, verdict);
}

/* main thread, once per frame, until the picture is there and handed to the vision thread */
static void look_step(VJob *j) {
    if (j->rendered) return;
    if (j->cancel) { snprintf(j->err, sizeof j->err, "已取消"); j->rendered = true; uw_atomic_store32(&j->done, 1); return; }
    u8 *px = NULL;
    int w = 0, h = 0;
    if (j->lk_px) {
        px = j->lk_px;
        j->lk_px = NULL;
        w = j->lk_pw;
        h = j->lk_ph;
    } else if (j->lk_window) {
        if (!ui_host_capture_take(&px, &w, &h)) {
            if (uw_time_now() - j->t_started > 5) { snprintf(j->err, sizeof j->err, "截取界面超时"); j->rendered = true; uw_atomic_store32(&j->done, 1); }
            return;
        }
    } else {
        int r = offline_render_poll(j->ren, &px, &w, &h);
        if (r == 0) return;
        offline_render_free(j->ren);
        j->ren = NULL;
        if (r < 0 || !px) { snprintf(j->err, sizeof j->err, "渲染画面超时（视频解码没有就绪）"); j->rendered = true; uw_atomic_store32(&j->done, 1); return; }
    }
    j->rendered = true;
    if (!j->lk_window && j->lk_seam_x > 80 && j->lk_seam_x < w - 80) seam_measure(j, px, w, h);
    bool ok = look_compose(j, px, w, h);
    uw_free(px);
    if (!ok) { snprintf(j->err, sizeof j->err, "无法生成图片"); uw_atomic_store32(&j->done, 1); return; }
    j->th = uw_thread_start("uw-vision", look_main, j);
}

static bool look_finish(void *st, ApiCall *c) {
    VJob *j = (VJob *)st;
    bool ok = j->ok && j->answer;
    if (!ok) api_fail(c, "%s", j->err[0] ? j->err : "查看失败");
    else {
        OUT_STR("answer", j->answer);
        OUT_STR("looked_at", j->lk_what);
        if (j->lk_seam[0]) OUT_STR("corner_measured", j->lk_seam);
        OUT_STR("target", j->lk_window ? "window" : j->lk_pw > 0 ? "image" : "canvas");
        yyjson_mut_val *ra = yyjson_mut_arr(c->doc);
        yyjson_mut_arr_add_int(c->doc, ra, (i64)j->lk_rect.x);
        yyjson_mut_arr_add_int(c->doc, ra, (i64)j->lk_rect.y);
        yyjson_mut_arr_add_int(c->doc, ra, (i64)j->lk_rect.w);
        yyjson_mut_arr_add_int(c->doc, ra, (i64)j->lk_rect.h);
        OUT_VAL("rect", ra);
        if (!j->lk_window) OUT_REAL("time", r2(j->lk_time));
        yyjson_mut_val *sz = yyjson_mut_arr(c->doc);
        yyjson_mut_arr_add_int(c->doc, sz, j->lk_iw);
        yyjson_mut_arr_add_int(c->doc, sz, j->lk_ih);
        OUT_VAL("image_size", sz);
        OUT_INT("image_kb", j->rimgs[0].len / 1024);
        OUT_STR("image_file", j->lk_file);
        OUT_REAL("seconds", r2(uw_time_now() - j->t_started));
    }
    job_free(j);
    return ok;
}

static bool review_finish(void *st, ApiCall *c) {
    VJob *j = (VJob *)st;
    bool ok = j->ok && j->review;
    if (!ok) api_fail(c, "%s", j->err[0] ? j->err : "检查失败");
    else {
        yyjson_doc *d = yyjson_read(j->review, strlen(j->review), 0);
        if (d) OUT_VAL("review", yyjson_val_mut_copy(c->doc, yyjson_doc_get_root(d)));
        if (d) yyjson_doc_free(d);
        yyjson_mut_val *ts = yyjson_mut_arr(c->doc);
        for (int i = 0; i < j->nrt; i++) yyjson_mut_arr_add_real(c->doc, ts, r2(j->rtimes[i]));
        OUT_VAL("times", ts);
        OUT_REAL("seconds", r2(uw_time_now() - j->t_started));
        OUT_STR("note", "按 issues 的 fix 修改后，可以再 review_design 一次确认（最多 2 轮）。");
    }
    job_free(j);
    return ok;
}

static bool job_finish(void *st, ApiCall *c) {
    VJob *j = (VJob *)st;
    if (j->kind == JOB_ANALYZE) return analyze_finish(st, c);
    if (j->kind == JOB_INSPECT) return inspect_finish(st, c);
    if (j->kind == JOB_LOOK) return look_finish(st, c);
    return review_finish(st, c);
}

static const ApiAsync k_analyze = { analyze_start, job_step, job_finish, job_cancel };
static const ApiAsync k_inspect = { inspect_start, job_step, job_finish, job_cancel };
static const ApiAsync k_review = { review_start, job_step, job_finish, job_cancel };
static const ApiAsync k_look = { look_start, job_step, job_finish, job_cancel };

/* ---- capture_video_still ------------------------------------------------------------------------------------- */
static void box_blur(u8 *px, int w, int h, int r) {
    u8 *tmp = (u8 *)uw_alloc((size_t)w * h * 4);
    for (int pass = 0; pass < 3; pass++) {
        for (int y = 0; y < h; y++)          /* horizontal */
            for (int c = 0; c < 3; c++) {
                int acc = 0;
                for (int x = -r; x <= r; x++) acc += px[((size_t)y * w + UW_CLAMP(x, 0, w - 1)) * 4 + c];
                for (int x = 0; x < w; x++) {
                    tmp[((size_t)y * w + x) * 4 + c] = (u8)(acc / (2 * r + 1));
                    acc += px[((size_t)y * w + UW_MIN(x + r + 1, w - 1)) * 4 + c] - px[((size_t)y * w + UW_MAX(x - r, 0)) * 4 + c];
                }
            }
        for (int x = 0; x < w; x++)          /* vertical */
            for (int c = 0; c < 3; c++) {
                int acc = 0;
                for (int y = -r; y <= r; y++) acc += tmp[((size_t)UW_CLAMP(y, 0, h - 1) * w + x) * 4 + c];
                for (int y = 0; y < h; y++) {
                    px[((size_t)y * w + x) * 4 + c] = (u8)(acc / (2 * r + 1));
                    acc += tmp[((size_t)UW_MIN(y + r + 1, h - 1) * w + x) * 4 + c] - tmp[((size_t)UW_MAX(y - r, 0) * w + x) * 4 + c];
                }
            }
    }
    uw_free(tmp);
}

static bool cmd_capture_still(ApiCall *c) {
    VsClip *clips = NULL;
    int n = snapshot_clips(c, &clips);
    if (!n) return false;
    f64 t = api_num(c, "time", 0);
    const char *style = api_str(c, "style") ? api_str(c, "style") : "plain";
    VsReader *rd = vs_reader_new(clips, n);
    u8 *px = NULL;
    int w = 0, h = 0;
    bool ok = vs_reader_grab(rd, t, 3840, 2160, &px, &w, &h);
    vs_reader_free(rd);
    uw_vec_free(clips);
    if (!ok) return api_fail(c, "无法取出 %.1f 秒的画面", t);
    if (!strcmp(style, "blur") || !strcmp(style, "dark")) box_blur(px, w, h, UW_MAX(2, w / 120));
    if (!strcmp(style, "dark"))
        for (size_t i = 0; i < (size_t)w * h; i++) for (int k = 0; k < 3; k++) px[i * 4 + k] = (u8)(px[i * 4 + k] * 0.45f);
    char *base = uw_localappdata_dir();
    char *dir = uw_path_join(base, "stills");
    uw_mkdirs(dir);
    char nm[96];
    snprintf(nm, sizeof nm, "%s_%s_%.1fs_%08x.jpg", api_str(c, "name") ? api_str(c, "name") : "视频截图", style, t, uw_hash_str(E->path ? E->path : "new") ^ (u32)(uw_time_now() * 1000));
    char *path = uw_path_join(dir, nm);
    SbImage im;
    memset(&im, 0, sizeof im);
    ok = sb_encode_jpg(px, w, h, 92, &im) && uw_write_file(path, im.jpg, im.len);
    sb_image_free(&im);
    uw_free(px);
    uw_free(base);
    uw_free(dir);
    if (!ok) { uw_free(path); return api_fail(c, "保存截图失败"); }
    size_t before = uw_vec_len(E->proj->assets);
    editor_import_quiet(true);
    editor_import(&path, 1, false);
    editor_import_quiet(false);
    uw_free(path);
    if (uw_vec_len(E->proj->assets) <= before) return api_fail(c, "导入截图失败");
    const UwAsset *a = &E->proj->assets[uw_vec_len(E->proj->assets) - 1];
    OUT_STR("asset", a->id);
    OUT_STR("name", a->name);
    OUT_INT("width", w);
    OUT_INT("height", h);
    OUT_STR("next", "用 set_wall_background (type=image, asset=这个 ID) 或 add_image_layer 使用它；保存项目时会打包进 .uwv。");
    return true;
}

/* ---- apply_palette (OKLab) ----------------------------------------------------------------------------------- */
typedef struct { f32 L, a, b; } Lab;
static f32 s2l(f32 c) { return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f); }
static f32 l2s(f32 c) { c = uw_saturate(c); return c <= 0.0031308f ? 12.92f * c : 1.055f * powf(c, 1 / 2.4f) - 0.055f; }
static Lab to_ok(UwColor c) {
    f32 r = s2l(c.r), g = s2l(c.g), b = s2l(c.b);
    f32 l = cbrtf(0.4122214708f * r + 0.5363325363f * g + 0.0514459929f * b);
    f32 m = cbrtf(0.2119034982f * r + 0.6806995451f * g + 0.1073969566f * b);
    f32 s = cbrtf(0.0883024619f * r + 0.2817188376f * g + 0.6299787005f * b);
    Lab o = { 0.2104542553f * l + 0.7936177850f * m - 0.0040720468f * s, 1.9779984951f * l - 2.4285922050f * m + 0.4505937099f * s,
              0.0259040371f * l + 0.7827717662f * m - 0.8086757660f * s };
    return o;
}
static UwColor from_ok(Lab o, f32 alpha) {
    f32 l = o.L + 0.3963377774f * o.a + 0.2158037573f * o.b, m = o.L - 0.1055613458f * o.a - 0.0638541728f * o.b, s = o.L - 0.0894841775f * o.a - 1.2914855480f * o.b;
    l = l * l * l; m = m * m * m; s = s * s * s;
    return uw_rgba(l2s(4.0767416621f * l - 3.3077115913f * m + 0.2309699292f * s), l2s(-1.2684380046f * l + 2.6097574011f * m - 0.3413193965f * s),
                   l2s(-0.0041960863f * l - 0.7034186147f * m + 1.7076147010f * s), alpha);
}
static f32 chroma(Lab o) { return sqrtf(o.a * o.a + o.b * o.b); }
static f32 rel_lum(UwColor c) { return 0.2126f * s2l(c.r) + 0.7152f * s2l(c.g) + 0.0722f * s2l(c.b); }
static f32 contrast(UwColor a, UwColor b) { f32 x = rel_lum(a), y = rel_lum(b); return (UW_MAX(x, y) + 0.05f) / (UW_MIN(x, y) + 0.05f); }

typedef struct PalCtx { Lab chrom[8]; int nc; Lab all[8]; int na; UwColor raw[8]; } PalCtx;
static int cmp_lab(const void *a, const void *b) { f32 x = ((const Lab *)a)->L, y = ((const Lab *)b)->L; return x < y ? -1 : x > y; }

/* q: rank of the colour among the design's colours (0 darkest .. 1 lightest) */
static UwColor remap(const PalCtx *p, UwColor src, f32 q, bool is_bg) {
    Lab s = to_ok(src);
    if (chroma(s) < 0.04f) {           /* neutrals keep their lightness; dark backgrounds take a hint of the darkest hue */
        if (is_bg && s.L < 0.35f && p->na) {
            Lab d = p->all[0];
            f32 k = chroma(d) > 1e-4f ? UW_MIN(chroma(d), 0.05f) / chroma(d) : 0;
            Lab o = { s.L * 0.6f + d.L * 0.4f, d.a * k, d.b * k };
            return from_ok(o, src.a);
        }
        return src;
    }
    const Lab *set = p->nc ? p->chrom : p->all;
    int n = p->nc ? p->nc : p->na;
    if (!n) return src;
    Lab t = set[UW_CLAMP((int)lroundf(q * (n - 1)), 0, n - 1)];
    Lab o = { 0.5f * s.L + 0.5f * t.L, t.a, t.b };
    return from_ok(o, src.a);
}

typedef struct ColRef { UwColor *c; bool is_bg, is_text; int wall; } ColRef;

static bool cmd_apply_palette(ApiCall *c) {
    PalCtx p;
    memset(&p, 0, sizeof p);
    yyjson_val *cols = api_val(c, "colors");
    size_t i, n;
    yyjson_val *it;
    yyjson_arr_foreach(cols, i, n, it) {
        const char *h = yyjson_get_str(it);
        if (!h || p.na >= 8) continue;
        UwColor col;
        if (!refl_color_from_hex(h, &col)) continue;
        Lab l = to_ok(col);
        p.all[p.na++] = l;
        if (chroma(l) >= 0.04f) p.chrom[p.nc++] = l;
    }
    if (p.na < 2) return api_fail(c, "colors 至少要 2 个颜色（#RRGGBB），通常用 analyze_video 测量到的 palette");
    qsort(p.all, (size_t)p.na, sizeof(Lab), cmp_lab);
    qsort(p.chrom, (size_t)p.nc, sizeof(Lab), cmp_lab);
    bool walls[UW_REGION_COUNT] = { 0 };
    yyjson_val *rg = api_val(c, "regions");
    if (yyjson_arr_size(rg)) yyjson_arr_foreach(rg, i, n, it) { int w = wall_from_name(yyjson_get_str(it)); if (w >= 0) walls[w] = true; }
    else for (int w = 0; w < UW_REGION_COUNT; w++) walls[w] = w != UW_WALL_CENTER;
    /* every colour of the chosen regions */
    ColRef *refs = NULL;
    for (int w = 0; w < UW_REGION_COUNT; w++) {
        if (!walls[w] || E->proj->walls[w].mode == UW_REGION_LOCKED) continue;
        UwWall *wl = &E->proj->walls[w];
        UwWallBg *bg = &wl->bg;
        if (bg->type == UW_BG_COLOR || bg->type == UW_BG_GRADIENT) {
            ColRef r1 = { &bg->c1, true, false, w }, r2c = { &bg->c2, true, false, w };
            uw_vec_push(refs, r1);
            if (bg->type == UW_BG_GRADIENT) uw_vec_push(refs, r2c);
        }
        if (bg->type == UW_BG_EFFECT) for (int k = 0; k < 4; k++) { ColRef r = { &bg->fx_colors[k], true, false, w }; uw_vec_push(refs, r); }
        for (size_t li = 0; li < uw_vec_len(wl->layers); li++) {
            UwLayer *l = &wl->layers[li];
            if (l->type == UW_LAYER_TEXT) {
                ColRef a = { &l->text.color, false, true, w };
                uw_vec_push(refs, a);
                if (l->text.gradient) { ColRef b = { &l->text.color2, false, true, w }; uw_vec_push(refs, b); }
                if (l->text.stroke > 0) { ColRef s = { &l->text.stroke_color, false, false, w }; uw_vec_push(refs, s); }
            } else if (l->type == UW_LAYER_SHAPE) {
                ColRef s = { &l->shape_color, false, false, w };
                uw_vec_push(refs, s);
            } else if (l->type == UW_LAYER_EFFECT) {
                for (int k = 0; k < 4; k++) { ColRef r = { &l->fx_colors[k], false, false, w }; uw_vec_push(refs, r); }
            }
        }
    }
    int nr = (int)uw_vec_len(refs);
    if (!nr) { uw_vec_free(refs); return api_fail(c, "所选区域里没有可以改色的颜色（背景是图片 / 视频，或区域已锁定）"); }
    /* rank by lightness, map, then keep text readable against its region's background */
    f32 *L = (f32 *)uw_alloc(sizeof(f32) * (size_t)nr);
    for (int k = 0; k < nr; k++) L[k] = to_ok(*refs[k].c).L;
    UwColor *out = (UwColor *)uw_alloc(sizeof(UwColor) * (size_t)nr);
    for (int k = 0; k < nr; k++) {
        int below = 0;
        for (int q = 0; q < nr; q++) below += L[q] < L[k];
        f32 q = nr > 1 ? (f32)below / (nr - 1) : 0.5f;
        out[k] = remap(&p, *refs[k].c, q, refs[k].is_bg);
    }
    int fixed = 0;
    for (int k = 0; k < nr; k++) {
        if (!refs[k].is_text) continue;
        UwColor bgc = uw_rgba(0.04f, 0.05f, 0.08f, 1);
        for (int q = 0; q < nr; q++) if (refs[q].is_bg && refs[q].wall == refs[k].wall) { bgc = out[q]; break; }
        if (contrast(out[k], bgc) >= 3.0f) continue;
        UwColor best = out[k];
        f32 bc = 0;
        for (int q = 0; q < p.na; q++) { UwColor t = from_ok(p.all[q], out[k].a); f32 cr = contrast(t, bgc); if (cr > bc) { bc = cr; best = t; } }
        UwColor wht = uw_rgba(1, 1, 1, out[k].a), blk = uw_rgba(0.02f, 0.02f, 0.03f, out[k].a);
        if (bc < 4.5f) best = contrast(wht, bgc) >= contrast(blk, bgc) ? wht : blk;
        out[k] = best;
        fixed++;
    }
    for (int k = 0; k < nr; k++) *refs[k].c = out[k];
    uw_free(L);
    uw_free(out);
    uw_vec_free(refs);
    editor_changed(false);
    OUT_INT("colors_changed", nr);
    OUT_INT("text_contrast_fixed", fixed);
    OUT_STR("note", "图片、视频背景和图片图层不会改色；需要时用 capture_video_still 或预设库里配色相近的图片替换。");
    return true;
}

/* ---- registration -------------------------------------------------------------------------------------------- */
#define S(x) x
static const ApiCmd k_cmds[] = {
    { "analyze_video", "看懂视频", API_READ,
      "看懂主视频（播放列表）：程序在本机逐帧分析（镜头、颜色、视频左右边缘色、亮度、节奏），挑出有代表性的画面拼成故事板，"
      "同时在本机把视频里的讲话识别成带时间的讲稿（装了语音识别组件时；声音不离开电脑），再请看图模型一起看，"
      "返回「视频简报」(主题、章节、读到的文字、讲了什么 narration_summary、可上墙的原句 key_lines、风格、情绪、设计建议) 和测量数据。"
      "耗时约半分钟到一分钟，结果有缓存。为视频定制模板时第一步调用。",
      S("{\"type\":\"object\",\"properties\":{\"source\":{\"type\":\"string\",\"description\":\"默认 playlist；也可以是一个视频素材 ID\"},"
        "\"depth\":{\"type\":\"string\",\"enum\":[\"quick\",\"standard\",\"detailed\"],\"description\":\"看多少画面，默认 standard\"},"
        "\"focus\":{\"type\":\"string\",\"description\":\"用户特别关心的方面，例如“片中出现的公司名”\"},"
        "\"refresh\":{\"type\":\"boolean\",\"description\":\"忽略缓存重新分析\"}}}"), NULL, &k_analyze },
    { "inspect_video", "看懂视频", API_READ,
      "细看视频的一段：在 start–end 秒之间取 4~12 张画面拼成一张高清故事板（start 与 end 相差不到 0.6 秒时取一张大图，适合读小字），"
      "然后回答 question。用于确认 analyze_video 里 uncertain 的内容、读出标题或机构名。",
      S("{\"type\":\"object\",\"properties\":{\"start\":{\"type\":\"number\"},\"end\":{\"type\":\"number\"},\"question\":{\"type\":\"string\"},"
        "\"frames\":{\"type\":\"integer\",\"minimum\":4,\"maximum\":12}},\"required\":[\"start\",\"question\"]}"), NULL, &k_inspect },
    { "review_design", "看懂视频", API_READ,
      "检查当前设计的实际效果：在视频的几个时间点渲染整张画布（默认取 analyze_video 里色调差异最大的画面），连同两个墙角的放大图交给看图模型，"
      "另外总会带上开场首帧（0 秒），检查入场动画开始前画面是否完整。返回评分和问题清单（每条带具体改法）。定制模板完成后调用，按问题修改，最多 2 轮。",
      S("{\"type\":\"object\",\"properties\":{\"times\":{\"type\":\"array\",\"items\":{\"type\":\"number\"},\"maxItems\":3},"
        "\"focus\":{\"type\":\"string\"}}}"), NULL, &k_review },
    { "look_at", "看懂视频", API_READ,
      "亲眼看一块画面：由你决定看哪里、多大、什么时间。target=image 看一张图片：asset 给图片素材 ID，或 path 给图片文件（用户贴进对话的附件就用它）。target=canvas（默认）看墙面画布的渲染结果：region 选一面墙或区域"
      "（left / center / right / bar_left / bar_right / video / corner_left / corner_right / all），或 layer 给图层 ID / 名称（自动带上周围一圈），"
      "或 rect [x,y,宽,高]（画布像素）任意框选；time 是时间（秒；不给时取当前播放头，并避开开头入场动画的那两秒；time:0 = 开场首帧，观众最先看到的画面，每次循环开头也是它）。target=window 看软件界面：panel 选 "
      "left / canvas / timeline / inspector / ai / all，或 rect（窗口像素）。程序只截这一块并缩放到合适大小（max_size，默认 1280），"
      "很宽的范围会自动切段排列；grid=true 叠加画布坐标参考线，方便说出准确位置。question 写要确认什么，返回看图模型的回答。"
      "只看需要确认的那一块，比整屏截图清楚得多；改完文字、位置、配色后用它确认效果。"
      "看墙角 (corner_left / corner_right) 时结果里带 corner_measured：程序量出的墙角两侧颜色和亮度差，墙角是否有硬边以它为准。",
      S("{\"type\":\"object\",\"properties\":{\"target\":{\"type\":\"string\",\"enum\":[\"canvas\",\"window\",\"image\"]},\"asset\":{\"type\":\"string\"},\"path\":{\"type\":\"string\"},"
        "\"region\":{\"type\":\"string\",\"enum\":[\"all\",\"left\",\"center\",\"right\",\"bar_left\",\"bar_right\",\"video\",\"corner_left\",\"corner_right\"]},"
        "\"layer\":{\"type\":\"string\",\"description\":\"图层 ID 或名称\"},"
        "\"rect\":{\"type\":\"array\",\"items\":{\"type\":\"number\"},\"minItems\":4,\"maxItems\":4,\"description\":\"[x,y,宽,高]\"},"
        "\"time\":{\"type\":\"number\"},"
        "\"panel\":{\"type\":\"string\",\"enum\":[\"all\",\"left\",\"canvas\",\"timeline\",\"inspector\",\"ai\"]},"
        "\"max_size\":{\"type\":\"number\",\"description\":\"图片长边像素，256~2048\"},"
        "\"grid\":{\"type\":\"boolean\"},"
        "\"question\":{\"type\":\"string\",\"description\":\"想确认什么\"}}}"), NULL, &k_look },
    { "capture_video_still", "看懂视频", API_MEDIA,
      "把主视频某一秒的画面存为图片素材（可选 blur 模糊 / dark 压暗），用作墙面背景或图层，营造与视频一致的氛围。",
      S("{\"type\":\"object\",\"properties\":{\"time\":{\"type\":\"number\"},\"style\":{\"type\":\"string\",\"enum\":[\"plain\",\"blur\",\"dark\"]},"
        "\"name\":{\"type\":\"string\"}},\"required\":[\"time\"]}"), cmd_capture_still, NULL },
    { "apply_palette", "看懂视频", 0,
      "按给定调色板给设计重新配色：区域里的背景色、渐变、动效配色、文字和形状颜色按明暗顺序换成新颜色，中性色（黑白灰）基本保留，"
      "文字自动保证与背景的对比度。常用于套用内置模板后换成视频的配色（colors 用 analyze_video 测量到的 palette）。",
      S("{\"type\":\"object\",\"properties\":{\"colors\":{\"type\":\"array\",\"items\":{\"type\":\"string\"},\"minItems\":2,\"maxItems\":8},"
        "\"regions\":{\"type\":\"array\",\"items\":{\"type\":\"string\",\"enum\":[\"left\",\"center\",\"right\",\"bar_left\",\"bar_right\"]},"
        "\"description\":\"默认除中墙外的全部区域\"}},\"required\":[\"colors\"]}"), cmd_apply_palette, NULL },
};

void api_register_vision(void) { api_register(k_cmds, (int)UW_ARRAY_COUNT(k_cmds)); }

/* for the "what the AI saw" viewer */
const char *vision_last_dir(void) { return g_last.dir; }
