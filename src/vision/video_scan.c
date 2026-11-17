#include "video_scan.h"
#include "../project/package.h"
#include "yyjson.h"
#include <math.h>

/* ---- reader --------------------------------------------------------------------------------------------------- */
struct VsReader {
    VsClip    *clips;            /* vec copy */
    int        n;
    UwPackage *pk;
    char       pk_path[520];
    int        rot[256];         /* -1 = unknown */
};

f64 vs_total_duration(const VsClip *clips, int n) {
    f64 end = 0;
    for (int i = 0; i < n; i++) end = UW_MAX(end, clips[i].start + (clips[i].out - clips[i].in));
    return end;
}

int vs_clip_at(const VsClip *clips, int n, f64 t, f64 *src_t) {
    for (int i = 0; i < n; i++) {
        f64 len = clips[i].out - clips[i].in;
        if (t >= clips[i].start - 1e-6 && t < clips[i].start + len) { if (src_t) *src_t = clips[i].in + (t - clips[i].start); return i; }
    }
    if (n > 0 && t >= vs_total_duration(clips, n)) { if (src_t) *src_t = UW_MAX(clips[n - 1].in, clips[n - 1].out - 0.04); return n - 1; }
    if (n > 0 && t < clips[0].start) { if (src_t) *src_t = clips[0].in; return 0; }
    return -1;
}

VsReader *vs_reader_new(const VsClip *clips, int n) {
    VsReader *r = UW_NEW(VsReader);
    for (int i = 0; i < n; i++) uw_vec_push(r->clips, clips[i]);
    r->n = n;
    for (int i = 0; i < (int)UW_ARRAY_COUNT(r->rot); i++) r->rot[i] = -1;
    return r;
}

void vs_reader_free(VsReader *r) {
    if (!r) return;
    if (r->pk) package_close(r->pk);
    uw_vec_free(r->clips);
    uw_free(r);
}

bool vs_reader_open(VsReader *r, int i, UwMediaIo *io, const char **path) {
    if (i < 0 || i >= r->n) return false;
    const VsClip *c = &r->clips[i];
    memset(io, 0, sizeof *io);
    if (!c->blob[0]) { *path = c->path; return uw_file_exists(c->path); }
    if (!r->pk || strcmp(r->pk_path, c->path)) {
        if (r->pk) package_close(r->pk);
        char err[256];
        r->pk = package_open(c->path, err, sizeof err);     /* our own handle: the editor may close its package meanwhile */
        snprintf(r->pk_path, sizeof r->pk_path, "%s", c->path);
        if (!r->pk) { UW_LOGW("vision: cannot open package %s: %s", c->path, err); return false; }
    }
    *path = NULL;
    return package_blob_io(r->pk, c->blob, io);
}

static int reader_rotation(VsReader *r, int i) {
    if (i < 0 || i >= (int)UW_ARRAY_COUNT(r->rot)) return 0;
    if (r->rot[i] >= 0) return r->rot[i];
    UwMediaIo io;
    const char *path;
    MediaInfo mi;
    memset(&mi, 0, sizeof mi);
    if (vs_reader_open(r, i, &io, &path)) media_probe(path, path ? NULL : &io, &mi);
    r->rot[i] = mi.rotation;
    return mi.rotation;
}

bool vs_reader_grab(VsReader *r, f64 t, int max_w, int max_h, u8 **rgba, int *w, int *h) {
    *rgba = NULL;
    f64 src;
    int i = vs_clip_at(r->clips, r->n, t, &src);
    if (i < 0) return false;
    int rot = reader_rotation(r, i);
    bool swap = rot == 90 || rot == 270;
    UwMediaIo io;
    const char *path;
    if (!vs_reader_open(r, i, &io, &path)) return false;
    if (!media_thumbnail(path, path ? NULL : &io, src, swap ? max_h : max_w, swap ? max_w : max_h, rgba, w, h)) return false;
    if (rot) media_rotate_rgba(rgba, w, h, rot);
    return true;
}

/* ---- image helpers ------------------------------------------------------------------------------------------- */
void vs_resize_rgba(const u8 *src, int sw, int sh, int sstride, u8 *dst, int dw, int dh) {
    for (int y = 0; y < dh; y++) {
        int y0 = (int)((i64)y * sh / dh), y1 = (int)((i64)(y + 1) * sh / dh);
        if (y1 <= y0) y1 = y0 + 1;
        for (int x = 0; x < dw; x++) {
            int x0 = (int)((i64)x * sw / dw), x1 = (int)((i64)(x + 1) * sw / dw);
            if (x1 <= x0) x1 = x0 + 1;
            u32 acc[4] = { 0 }, cnt = 0;
            for (int yy = y0; yy < y1 && yy < sh; yy++) {
                const u8 *p = src + (size_t)yy * sstride + (size_t)x0 * 4;
                for (int xx = x0; xx < x1 && xx < sw; xx++, p += 4) { acc[0] += p[0]; acc[1] += p[1]; acc[2] += p[2]; acc[3] += p[3]; cnt++; }
            }
            u8 *d = dst + ((size_t)y * dw + x) * 4;
            for (int c = 0; c < 4; c++) d[c] = (u8)(cnt ? acc[c] / cnt : 0);
        }
    }
}

static f32 hdist(const f32 *a, const f32 *b) {
    f32 s = 0;
    for (int i = 0; i < VS_HBINS; i++) s += fabsf(a[i] - b[i]);
    return 0.5f * s;
}

static f32 sdist(const u8 *a, const u8 *b) {
    u32 s = 0;
    for (int i = 0; i < VS_SW * VS_SH; i++) s += (u32)abs((int)a[i] - (int)b[i]);
    return (f32)s / (VS_SW * VS_SH * 255.0f);
}

/* combined visual distance 0..1 (structure + colour) */
static f32 vdist(const VsSample *a, const VsSample *b) { return UW_MIN(sdist(a->gray, b->gray) * 4.0f + hdist(a->hist, b->hist), 1.0f); }
static bool vsame(const VsSample *a, const VsSample *b) { return sdist(a->gray, b->gray) < 0.025f && hdist(a->hist, b->hist) < 0.12f; }

/* ---- scanning ------------------------------------------------------------------------------------------------- */
typedef struct ScanCtx {
    VsResult      *r;
    const VsClip  *clip;
    int            ci;
    f64            total, done_before;
    VsProgress     cb;
    void          *user;
    bool           keep_audio;
    f64            last_progress;
    /* audio */
    f64           *sec_sq;          /* vec: sum of squares per timeline second */
    i64           *sec_n;
    f32           *onset;           /* vec: energy per 512-sample hop */
    f64            hop_acc;
    int            hop_n;
    f64            all_sq;
    i64            all_n;
} ScanCtx;

static void features(ScanCtx *s, VsSample *v, const u8 *px, int w, int h) {
    const int n = w * h;
    f32 *gray = (f32 *)uw_alloc((size_t)n * sizeof(f32));
    f64 lsum = 0, lsq = 0, ssum = 0, rgs = 0, rgq = 0, ybs = 0, ybq = 0, warm = 0;
    memset(v->hist, 0, sizeof v->hist);
    for (int i = 0; i < n; i++) {
        int r = px[i * 4], g = px[i * 4 + 1], b = px[i * 4 + 2];
        int mx = UW_MAX(r, UW_MAX(g, b)), mn = UW_MIN(r, UW_MIN(g, b));
        f32 d = (f32)(mx - mn);
        f32 hue = 0;
        if (d > 0) {
            if (mx == r) hue = fmodf((g - b) / d, 6.0f);
            else if (mx == g) hue = (b - r) / d + 2.0f;
            else hue = (r - g) / d + 4.0f;
            if (hue < 0) hue += 6.0f;
        }
        f32 sat = mx > 0 ? d / mx : 0;
        int hi = UW_CLAMP((int)(hue / 6.0f * 16), 0, 15), si = UW_CLAMP((int)(sat * 4), 0, 3), vi = UW_CLAMP(mx * 4 / 256, 0, 3);
        v->hist[hi * 16 + si * 4 + vi] += 1.0f;
        f32 y = 0.299f * r + 0.587f * g + 0.114f * b;
        gray[i] = y;
        lsum += y; lsq += (f64)y * y; ssum += sat;
        f32 rg = (f32)(r - g), yb = 0.5f * (r + g) - b;
        rgs += rg; rgq += (f64)rg * rg; ybs += yb; ybq += (f64)yb * yb;
        warm += r - b;
    }
    for (int i = 0; i < VS_HBINS; i++) v->hist[i] /= (f32)n;
    f64 lm = lsum / n;
    v->luma = (f32)(lm / 255.0);
    v->contrast = (f32)(sqrt(UW_MAX(0.0, lsq / n - lm * lm)) / 255.0);
    v->sat = (f32)(ssum / n);
    f64 mrg = rgs / n, myb = ybs / n;
    f64 srg = sqrt(UW_MAX(0.0, rgq / n - mrg * mrg)), syb = sqrt(UW_MAX(0.0, ybq / n - myb * myb));
    v->colorful = (f32)((sqrt(srg * srg + syb * syb) + 0.3 * sqrt(mrg * mrg + myb * myb)) / 255.0);
    v->warm = (f32)(warm / n / 255.0);
    /* sharpness: variance of the Laplacian */
    f64 ls = 0, lq = 0;
    int ln = 0;
    for (int y = 1; y < h - 1; y++)
        for (int x = 1; x < w - 1; x++) {
            int i = y * w + x;
            f32 l = 4 * gray[i] - gray[i - 1] - gray[i + 1] - gray[i - w] - gray[i + w];
            ls += l; lq += (f64)l * l; ln++;
        }
    v->sharp = ln ? (f32)(lq / ln - (ls / ln) * (ls / ln)) : 0;
    uw_free(gray);
    /* structure + colour thumbnails */
    u8 gray_rgba[VS_SW * VS_SH * 4], tiny_rgba[VS_TW * VS_TH * 4];
    vs_resize_rgba(px, w, h, w * 4, gray_rgba, VS_SW, VS_SH);
    vs_resize_rgba(px, w, h, w * 4, tiny_rgba, VS_TW, VS_TH);
    for (int i = 0; i < VS_SW * VS_SH; i++) v->gray[i] = (u8)((299 * gray_rgba[i * 4] + 587 * gray_rgba[i * 4 + 1] + 114 * gray_rgba[i * 4 + 2]) / 1000);
    for (int i = 0; i < VS_TW * VS_TH; i++) { v->tiny[i * 3] = tiny_rgba[i * 4]; v->tiny[i * 3 + 1] = tiny_rgba[i * 4 + 1]; v->tiny[i * 3 + 2] = tiny_rgba[i * 4 + 2]; }
    /* edge colours of the visible picture (next to the side areas) */
    int x0 = (int)(s->clip->crop_l * w), x1 = w - (int)(s->clip->crop_r * w);
    if (x1 - x0 < 4) { x0 = 0; x1 = w; }
    int ew = UW_MAX(1, (int)((x1 - x0) * 0.06f));
    for (int side = 0; side < 2; side++) {
        int a = side ? x1 - ew : x0, b = side ? x1 : x0 + ew;
        f64 acc[3] = { 0 };
        int cnt = 0;
        for (int y = 0; y < h; y++)
            for (int x = a; x < b; x++) { const u8 *p = px + ((size_t)y * w + x) * 4; acc[0] += p[0]; acc[1] += p[1]; acc[2] += p[2]; cnt++; }
        UwColor c = uw_rgba((f32)(acc[0] / cnt / 255), (f32)(acc[1] / cnt / 255), (f32)(acc[2] / cnt / 255), 1);
        if (side) v->edge_r = c; else v->edge_l = c;
    }
}

static void push_sample(ScanCtx *s, VsSample *v) {
    VsResult *r = s->r;
    size_t k = uw_vec_len(r->samples);
    if (k > 0) {
        const VsSample *p = &r->samples[k - 1];
        v->hd = hdist(p->hist, v->hist);
        v->pd = sdist(p->gray, v->gray);
        /* flat colours sitting on a histogram bin edge (slides, test patterns) flip bins with compression noise: a
           histogram change without any change of the picture's structure does not count */
        f32 hd = getenv("UW_VS_OLD") ? v->hd : v->hd * UW_CLAMP((v->pd - 0.004f) / 0.004f, 0.0f, 1.0f);
        v->score = 0.6f * hd + 0.4f * UW_MIN(v->pd * 2.5f, 1.0f);
    }
    uw_vec_push(r->samples, *v);
}

static bool on_frame(void *user, f64 t, const u8 *rgba, int w, int h) {
    ScanCtx *s = (ScanCtx *)user;
    f64 tl = s->clip->start + (t - s->clip->in);
    f64 end = s->clip->start + (s->clip->out - s->clip->in);
    if (tl < s->clip->start - 0.05 || tl > end + 0.05) return true;
    VsSample *v = UW_NEW(VsSample);
    v->t = UW_CLAMP(tl, s->clip->start, end);
    v->clip = s->ci;
    features(s, v, rgba, w, h);
    push_sample(s, v);
    uw_free(v);
    if (s->r->width == 0) { s->r->width = w; s->r->height = h; }
    f64 now = uw_time_now();
    if (s->cb && now - s->last_progress > 0.15) {
        s->last_progress = now;
        s->cb(s->user, (f32)(UW_MIN(tl / UW_MAX(s->total, 0.01), 1.0)), "扫描画面");
    }
    return true;
}

static void on_audio(void *user, f64 t, const f32 *mono, int n) {
    ScanCtx *s = (ScanCtx *)user;
    f64 tl0 = s->clip->start + (t - s->clip->in);
    f64 end = s->clip->start + (s->clip->out - s->clip->in);
    for (int i = 0; i < n; i++) {
        f64 tl = tl0 + (f64)i / VS_AUDIO_RATE;
        if (tl < s->clip->start || tl >= end) continue;
        f32 x = mono[i];
        size_t sec = (size_t)tl;
        while (uw_vec_len(s->sec_sq) <= sec) { uw_vec_push(s->sec_sq, 0.0); uw_vec_push(s->sec_n, 0); }
        s->sec_sq[sec] += (f64)x * x;
        s->sec_n[sec]++;
        s->all_sq += (f64)x * x;
        s->all_n++;
        s->hop_acc += (f64)x * x;
        if (++s->hop_n == 512) { uw_vec_push(s->onset, (f32)(s->hop_acc / 512)); s->hop_acc = 0; s->hop_n = 0; }
        if (s->keep_audio) {
            size_t idx = (size_t)llround(tl * VS_AUDIO_RATE);
            if (idx < (size_t)VS_AUDIO_RATE * 60 * 30) {          /* speech recognition: at most 30 minutes */
                while (uw_vec_len(s->r->audio) < idx) uw_vec_push(s->r->audio, 0.0f);
                if (uw_vec_len(s->r->audio) == idx) uw_vec_push(s->r->audio, x);
                else s->r->audio[idx] = x;
            }
        }
    }
}

/* ---- shot detection ------------------------------------------------------------------------------------------- */
static int cmp_f32(const void *a, const void *b) { f32 x = *(const f32 *)a, y = *(const f32 *)b; return x < y ? -1 : x > y; }
static int cmp_int(const void *a, const void *b) { return *(const int *)a - *(const int *)b; }

static void detect(VsResult *r, int **bounds_out, bool **excl_out) {
    VsSample *S = r->samples;
    int n = r->nsamples;
    int *cuts = NULL;
    f32 *nb = NULL;
    for (int i = 1; i < n; i++) {
        uw_vec_clear(nb);
        for (int j = i - 1; j >= 1 && S[i].t - S[j].t <= 1.0; j--) uw_vec_push(nb, S[j].score);
        for (int j = i + 1; j < n && S[j].t - S[i].t <= 1.0; j++) uw_vec_push(nb, S[j].score);
        f32 med = 0;
        if (uw_vec_len(nb)) { qsort(nb, uw_vec_len(nb), sizeof(f32), cmp_f32); med = nb[uw_vec_len(nb) / 2]; }
        f32 sc = S[i].score;
        bool strong = sc >= 0.55f && sc >= S[i - 1].score && (i + 1 >= n || sc >= S[i + 1].score);
        bool clip_change = S[i].clip != S[i - 1].clip;
        if (clip_change || (sc >= 0.25f && sc / UW_MAX(med, 0.02f) >= 3.0f) || strong) {
            if (!clip_change && i < n - 1 && hdist(S[i - 1].hist, S[i + 1].hist) < 0.12f && S[i + 1].score >= 0.2f) continue;   /* flash */
            if (uw_vec_len(cuts) && S[i].t - S[cuts[uw_vec_len(cuts) - 1]].t < 0.5) {     /* one cut over 2-3 samples */
                int *last = &cuts[uw_vec_len(cuts) - 1];
                if (clip_change || (S[i].score > S[*last].score && S[*last].clip == S[i].clip)) *last = i;
            } else uw_vec_push(cuts, i);
        }
    }
    uw_vec_free(nb);
    /* a "cut" that is only the highest point of a longer stretch of change is part of a gradual transition (dissolve,
       fade): it has to stand out from the samples around it */
    for (size_t k = 0; k < uw_vec_len(cuts) && !getenv("UW_VS_OLD");) {
        int c = cuts[k], l = c, rr = c;
        if (S[c].clip != S[c - 1].clip) { k++; continue; }
        while (l - 1 >= 1 && S[l - 1].score >= 0.06f && S[l - 1].clip == S[c].clip) l--;
        while (rr + 1 < n && S[rr + 1].score >= 0.06f && S[rr + 1].clip == S[c].clip) rr++;
        f32 other = 0;
        for (int i = l; i <= rr; i++) if (i != c) other = UW_MAX(other, S[i].score);
        /* 0.9 s: quick animated slide changes (about half a second) stay cuts, as calibrated on real videos */
        if (rr - l >= 4 && S[rr].t - S[l - 1].t >= 0.9 && S[c].score < 2.0f * other) uw_vec_remove(cuts, k);
        else k++;
    }
    if (getenv("UW_VS_DEBUG")) for (int i = 0; i < n; i++) UW_LOGI("vs sample %3d t=%.2f score=%.3f hd=%.3f pd=%.3f luma=%.3f", i, S[i].t, S[i].score, S[i].hd, S[i].pd, S[i].luma);
    bool *iscut = (bool *)uw_alloc((size_t)n + 1);
    for (size_t k = 0; k < uw_vec_len(cuts); k++) { iscut[cuts[k]] = true; uw_vec_push(r->cuts, (S[cuts[k] - 1].t + S[cuts[k]].t) * 0.5); }
    /* gradual transitions: runs of moderate change that add up to a scene change within 0.3-3 s */
    bool *excl = (bool *)uw_alloc((size_t)n + 1);
    int *bounds = NULL;
    for (int i = 1; i < n;) {
        if (S[i].score >= 0.06f && !iscut[i]) {
            int j = i;
            while (j + 1 < n && S[j + 1].score >= 0.06f && !iscut[j + 1]) j++;
            f64 dur = S[j].t - S[i - 1].t;
            if (dur >= 0.3 && dur <= 3.0 && hdist(S[i - 1].hist, S[j].hist) >= 0.35f && (getenv("UW_VS_OLD") || sdist(S[i - 1].gray, S[j].gray) >= 0.008f)) {
                VsSpan sp = { S[i - 1].t, S[j].t };
                size_t nt = uw_vec_len(r->trans);
                if (nt && sp.t0 - r->trans[nt - 1].t1 <= 0.4 && !getenv("UW_VS_OLD")) r->trans[nt - 1].t1 = sp.t1;    /* one transition in two halves (through black) */
                else
                uw_vec_push(r->trans, sp);
                for (int k = UW_MAX(0, i - 1); k <= UW_MIN(n - 1, j + 1); k++) excl[k] = true;
                uw_vec_push(bounds, (i + j + 1) / 2);
            }
            i = j + 1;
        } else i++;
    }
    for (size_t k = 0; k < uw_vec_len(cuts); k++) uw_vec_push(bounds, cuts[k]);
    /* dark gaps (fade through black) */
    for (int k = 0; k < n;) {
        if (S[k].luma < 0.04f) {
            int j = k;
            while (j + 1 < n && S[j + 1].luma < 0.04f) j++;
            for (int q = k; q <= j; q++) excl[q] = true;
            if (k > 0 && j < n - 1) uw_vec_push(bounds, (k + j + 1) / 2);
            k = j + 1;
        } else {
            if (S[k].luma < 0.05f) excl[k] = true;
            k++;
        }
    }
    uw_vec_free(cuts);
    uw_free(iscut);
    if (uw_vec_len(bounds)) qsort(bounds, uw_vec_len(bounds), sizeof(int), cmp_int);
    *bounds_out = bounds;
    *excl_out = excl;
}

static void build_segments(VsResult *r, const int *bounds) {
    VsSample *S = r->samples;
    int n = r->nsamples;
    int *b = NULL;
    for (size_t k = 0; k < uw_vec_len(bounds); k++)
        if (bounds[k] > 0 && bounds[k] < n && (!uw_vec_len(b) || bounds[k] != b[uw_vec_len(b) - 1])) uw_vec_push(b, bounds[k]);
    uw_vec_push(b, n);
    typedef struct { int a, z; } Rg;
    Rg *rg = NULL;
    int start = 0;
    for (size_t k = 0; k < uw_vec_len(b); k++) {
        int e = b[k];
        f64 len = (e < n ? S[e].t : S[n - 1].t + 1.0 / UW_MAX(r->scan_fps, 0.1)) - S[start].t;
        if (len >= 0.5 || e == n) { Rg x = { start, e }; uw_vec_push(rg, x); start = e; }
    }
    if (!uw_vec_len(rg)) { Rg x = { 0, n }; uw_vec_push(rg, x); }
    rg[uw_vec_len(rg) - 1].z = n;
    for (size_t k = 0; k < uw_vec_len(rg); k++) {
        int a = rg[k].a, z = rg[k].z;
        int anchor = a;
        for (int i = a + 1; i <= z; i++) {
            bool last = i == z;
            bool split = !last && S[i].t - S[anchor].t >= 2.0 && hdist(S[anchor].hist, S[i].hist) > 0.35f && S[z - 1].t - S[i].t >= 1.0;
            if (split || last) {
                VsSegment sg;
                memset(&sg, 0, sizeof sg);
                sg.s0 = anchor;
                sg.s1 = i;
                sg.drift = split;
                sg.t0 = S[anchor].t;
                sg.t1 = i < n ? S[i].t : r->duration;
                uw_vec_push(r->segs, sg);
                anchor = i;
            }
        }
    }
    uw_vec_free(rg);
    uw_vec_free(b);
}

/* ---- colour clustering (Lab k-means) -------------------------------------------------------------------------- */
static f32 lin(f32 c) { return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f); }
static void to_lab(const u8 *p, f32 *L) {
    f32 r = lin(p[0] / 255.0f), g = lin(p[1] / 255.0f), b = lin(p[2] / 255.0f);
    f32 x = (0.4124f * r + 0.3576f * g + 0.1805f * b) / 0.95047f, y = 0.2126f * r + 0.7152f * g + 0.0722f * b, z = (0.0193f * r + 0.1192f * g + 0.9505f * b) / 1.08883f;
    f32 fx = x > 0.008856f ? cbrtf(x) : 7.787f * x + 16.0f / 116, fy = y > 0.008856f ? cbrtf(y) : 7.787f * y + 16.0f / 116, fz = z > 0.008856f ? cbrtf(z) : 7.787f * z + 16.0f / 116;
    L[0] = 116 * fy - 16; L[1] = 500 * (fx - fy); L[2] = 200 * (fy - fz);
}

/* rgb: packed RGB pixels; out: k colours sorted by share. Returns the number found. */
static int kmeans_rgb(const u8 *rgb, int npx, int k, VsColor *out) {
    if (npx <= 0) return 0;
    k = UW_MIN(k, npx);
    f32 *lab = (f32 *)uw_alloc((size_t)npx * 3 * sizeof(f32));
    for (int i = 0; i < npx; i++) to_lab(rgb + i * 3, lab + i * 3);
    f32 cen[8][3];
    int *asg = (int *)uw_alloc((size_t)npx * sizeof(int));
    /* deterministic k-means++ */
    u32 seed = 2463534242u;
    int first = npx / 2;
    memcpy(cen[0], lab + first * 3, sizeof cen[0]);
    f32 *dmin = (f32 *)uw_alloc((size_t)npx * sizeof(f32));
    for (int c = 1; c < k; c++) {
        f64 tot = 0;
        for (int i = 0; i < npx; i++) {
            f32 best = 1e30f;
            for (int q = 0; q < c; q++) {
                f32 dx = lab[i * 3] - cen[q][0], dy = lab[i * 3 + 1] - cen[q][1], dz = lab[i * 3 + 2] - cen[q][2];
                best = UW_MIN(best, dx * dx + dy * dy + dz * dz);
            }
            dmin[i] = best;
            tot += best;
        }
        seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5;
        f64 pick = (seed / 4294967296.0) * tot, acc = 0;
        int sel = npx - 1;
        for (int i = 0; i < npx; i++) { acc += dmin[i]; if (acc >= pick) { sel = i; break; } }
        memcpy(cen[c], lab + sel * 3, sizeof cen[c]);
    }
    uw_free(dmin);
    for (int it = 0; it < 12; it++) {
        f64 sum[8][3] = { { 0 } };
        int cnt[8] = { 0 };
        for (int i = 0; i < npx; i++) {
            f32 best = 1e30f;
            int bi = 0;
            for (int q = 0; q < k; q++) {
                f32 dx = lab[i * 3] - cen[q][0], dy = lab[i * 3 + 1] - cen[q][1], dz = lab[i * 3 + 2] - cen[q][2];
                f32 d = dx * dx + dy * dy + dz * dz;
                if (d < best) { best = d; bi = q; }
            }
            asg[i] = bi;
            sum[bi][0] += lab[i * 3]; sum[bi][1] += lab[i * 3 + 1]; sum[bi][2] += lab[i * 3 + 2];
            cnt[bi]++;
        }
        for (int q = 0; q < k; q++) if (cnt[q]) for (int d = 0; d < 3; d++) cen[q][d] = (f32)(sum[q][d] / cnt[q]);
    }
    f64 rs[8][3] = { { 0 } };
    int cnt[8] = { 0 };
    for (int i = 0; i < npx; i++) { int q = asg[i]; rs[q][0] += rgb[i * 3]; rs[q][1] += rgb[i * 3 + 1]; rs[q][2] += rgb[i * 3 + 2]; cnt[q]++; }
    int m = 0;
    for (int q = 0; q < k; q++) {
        if (!cnt[q]) continue;
        out[m].c = uw_rgba((f32)(rs[q][0] / cnt[q] / 255), (f32)(rs[q][1] / cnt[q] / 255), (f32)(rs[q][2] / cnt[q] / 255), 1);
        out[m].ratio = (f32)cnt[q] / npx;
        m++;
    }
    for (int a = 0; a < m; a++)
        for (int b = a + 1; b < m; b++) if (out[b].ratio > out[a].ratio) { VsColor t = out[a]; out[a] = out[b]; out[b] = t; }
    uw_free(lab);
    uw_free(asg);
    return m;
}

/* packed RGB of up to `limit` pixels taken evenly from samples [s0, s1) */
static u8 *gather_rgb(const VsResult *r, int s0, int s1, int limit, int *npx) {
    int per = VS_TW * VS_TH;
    int ns = UW_MAX(1, s1 - s0);
    int step = UW_MAX(1, (ns * per) / UW_MAX(limit, 1));
    u8 *buf = (u8 *)uw_alloc((size_t)UW_MIN(ns * per, limit + per) * 3 + 3);
    int n = 0;
    i64 idx = 0;
    for (int s = s0; s < s1; s++)
        for (int i = 0; i < per; i++, idx++)
            if (idx % step == 0 && n < limit + per) { memcpy(buf + n * 3, r->samples[s].tiny + i * 3, 3); n++; }
    *npx = n;
    return buf;
}

/* ---- frame choice --------------------------------------------------------------------------------------------- */
typedef struct SelCtx {
    VsResult *r;
    const bool *excl;
    int *seg_of;              /* sample -> segment */
    f32 (*seg_hist)[VS_HBINS];
    f32 sharp_ref;
} SelCtx;

static f32 quality(const SelCtx *x, int k) {
    const VsSample *S = x->r->samples;
    int n = x->r->nsamples;
    f32 rep = 1.0f - hdist(S[k].hist, x->seg_hist[x->seg_of[k]]);
    f32 nxt = k + 1 < n ? S[k + 1].score : 0;
    f32 stab = 1.0f - UW_MIN(1.0f, S[k].score / 0.3f) * 0.5f - UW_MIN(1.0f, nxt / 0.3f) * 0.5f;
    return 0.4f * UW_MIN(1.0f, S[k].sharp / x->sharp_ref) + 0.35f * rep + 0.25f * stab;
}

static int best_in(const SelCtx *x, f64 lo, f64 hi) {
    const VsSample *S = x->r->samples;
    int n = x->r->nsamples, best = -1;
    f32 bq = -1e9f;
    for (int k = 0; k < n; k++) {
        if (S[k].t < lo || S[k].t >= hi || x->excl[k]) continue;
        f32 q = quality(x, k);
        if (q > bq) { bq = q; best = k; }
    }
    if (best < 0) {          /* nothing usable inside: the closest usable frame to the middle */
        f64 mid = (lo + hi) / 2, bd = 1e30;
        for (int k = 0; k < n; k++) if (!x->excl[k] && fabs(S[k].t - mid) < bd) { bd = fabs(S[k].t - mid); best = k; }
    }
    return best;
}

static bool has_int(const int *v, int x) { for (size_t i = 0; i < uw_vec_len(v); i++) if (v[i] == x) return true; return false; }

static void select_frames(VsResult *r, const bool *excl, VsDepth depth) {
    VsSample *S = r->samples;
    int n = r->nsamples;
    int nseg = (int)uw_vec_len(r->segs);
    SelCtx x = { r, excl, (int *)uw_alloc(sizeof(int) * (size_t)n), (f32 (*)[VS_HBINS])uw_alloc(sizeof(f32) * VS_HBINS * (size_t)UW_MAX(nseg, 1)), 1 };
    for (int s = 0; s < nseg; s++) {
        int a = r->segs[s].s0, z = r->segs[s].s1;
        for (int k = a; k < z; k++) { x.seg_of[k] = s; for (int b = 0; b < VS_HBINS; b++) x.seg_hist[s][b] += S[k].hist[b]; }
        for (int b = 0; b < VS_HBINS; b++) x.seg_hist[s][b] /= (f32)UW_MAX(1, z - a);
    }
    {   /* 90th percentile sharpness as the reference */
        f32 *sh = (f32 *)uw_alloc(sizeof(f32) * (size_t)n);
        for (int k = 0; k < n; k++) sh[k] = S[k].sharp;
        qsort(sh, (size_t)n, sizeof(f32), cmp_f32);
        x.sharp_ref = UW_MAX(sh[(n * 9) / 10], 1e-3f);
        uw_free(sh);
    }
    static const int B[3][4] = { { 4, 2, 6, 12 }, { 6, 3, 9, 27 }, { 8, 4, 12, 36 } };
    const int *bb = B[UW_CLAMP((int)depth, 0, 2)];
    int N = (int)lround(bb[0] + bb[1] * sqrt((f64)nseg));
    N = UW_CLAMP(N, bb[2], bb[3]);
    int cap = UW_MIN(bb[3], ((N + 8) / 9) * 9);
    r->budget = N;
    f64 t0 = S[0].t, t1 = S[n - 1].t + 1e-6;
    int *picks = NULL;
    /* 1. uniform in time, snapped to the best frame of each slot */
    for (int q = 0; q < N; q++) {
        int k = best_in(&x, t0 + (t1 - t0) * q / N, t0 + (t1 - t0) * (q + 1) / N);
        if (k >= 0 && !has_int(picks, k)) uw_vec_push(picks, k);
    }
    qsort(picks, uw_vec_len(picks), sizeof(int), cmp_int);
    /* 2. merge near-duplicates (the same picture, or the same shot with only small differences: a subtitle change,
          a slow camera move), then give the freed frames to the gaps whose two ends differ most; inside a gap take
          the frame most different from both ends, never a near copy of them */
#define VS_DUP(a, b) (vsame(&S[a], &S[b]) || (x.seg_of[a] == x.seg_of[b] && vdist(&S[a], &S[b]) < 0.3f))
    int freed = 0;
    {
        int *kept = NULL;
        for (size_t i = 0; i < uw_vec_len(picks); i++)
            if (!uw_vec_len(kept) || !VS_DUP(kept[uw_vec_len(kept) - 1], picks[i])) uw_vec_push(kept, picks[i]);
        freed = (int)(uw_vec_len(picks) - uw_vec_len(kept));
        uw_vec_free(picks);
        picks = kept;
    }
    {
        int *dead = NULL;          /* gaps (by their left frame) that hold nothing new */
        for (int guard = 0; freed > 0 && guard < 4 * N && uw_vec_len(picks) > 1; guard++) {
            f64 bv = 0;
            int ba = -1;
            for (size_t i = 0; i + 1 < uw_vec_len(picks); i++) {
                if (has_int(dead, picks[i])) continue;
                f64 v = vdist(&S[picks[i]], &S[picks[i + 1]]) * (S[picks[i + 1]].t - S[picks[i]].t);
                if (v > bv) { bv = v; ba = (int)i; }
            }
            if (ba < 0) break;
            int a = picks[ba], b = picks[ba + 1], best = -1;
            f32 bs = 0;
            for (int k = a + 1; k < b; k++) {
                if (excl[k] || VS_DUP(k, a) || VS_DUP(k, b)) continue;
                f32 s = UW_MIN(vdist(&S[k], &S[a]), vdist(&S[k], &S[b])) + 0.2f * quality(&x, k);
                if (s > bs) { bs = s; best = k; }
            }
            if (best < 0 || UW_MIN(vdist(&S[best], &S[a]), vdist(&S[best], &S[b])) < 0.15f) { uw_vec_push(dead, a); continue; }
            uw_vec_push(picks, best);
            qsort(picks, uw_vec_len(picks), sizeof(int), cmp_int);
            freed--;
        }
        uw_vec_free(dead);
    }
    /* 3. static, distinct stretches (title cards, slides, captions) */
    typedef struct { int a, z; } Run;
    Run *runs = NULL;
    for (int k = 1; k < n;) {
        if (S[k].score < 0.04f && !excl[k]) {
            int j = k;
            while (j + 1 < n && S[j + 1].score < 0.04f) j++;
            if (S[j].t - S[k].t + 1.0 / UW_MAX(r->scan_fps, 0.1) >= 1.2) { Run rn = { k, j }; uw_vec_push(runs, rn); }
            k = j + 1;
        } else k++;
    }
    bool *is_static = (bool *)uw_alloc((size_t)n + 1);
    while ((int)uw_vec_len(picks) < cap) {        /* free cells of the last sheet */
        int best = -1;
        f64 bv = 0;
        for (size_t q = 0; q < uw_vec_len(runs); q++) {
            int a = runs[q].a, z = runs[q].z, mid = (a + z) / 2;
            bool covered = false;
            for (size_t i = 0; i < uw_vec_len(picks) && !covered; i++)
                covered = (picks[i] >= a && picks[i] <= z) || vsame(&S[mid], &S[picks[i]]) ||
                          (x.seg_of[picks[i]] == x.seg_of[mid] && fabs(S[picks[i]].t - S[mid].t) < 6.0);   /* same shot, nearby */
            if (covered) continue;
            f32 dmin = 1;
            for (size_t i = 0; i < uw_vec_len(picks); i++) dmin = UW_MIN(dmin, vdist(&S[mid], &S[picks[i]]));
            f64 v = UW_MIN(S[z].t - S[a].t + 1.0 / UW_MAX(r->scan_fps, 0.1), 4.0) * dmin;
            if (v > bv) { bv = v; best = mid; }
        }
        if (best < 0) break;
        uw_vec_push(picks, best);
        is_static[best] = true;
        qsort(picks, uw_vec_len(picks), sizeof(int), cmp_int);
    }
    for (int sw = 0; sw < UW_MAX(1, (int)uw_vec_len(picks) / 4) && uw_vec_len(picks) >= 3; sw++) {   /* budget full: swap */
        f32 bd = -1;
        int bmid = -1;
        for (size_t q = 0; q < uw_vec_len(runs); q++) {
            int a = runs[q].a, z = runs[q].z, mid = (a + z) / 2;
            if (S[z].t - S[a].t + 1.0 / UW_MAX(r->scan_fps, 0.1) < 1.5) continue;
            bool covered = false;
            for (size_t i = 0; i < uw_vec_len(picks) && !covered; i++)
                covered = (picks[i] >= a && picks[i] <= z) || (x.seg_of[picks[i]] == x.seg_of[mid] && fabs(S[picks[i]].t - S[mid].t) < 6.0);
            if (covered) continue;
            f32 dmin = 1;
            for (size_t i = 0; i < uw_vec_len(picks); i++) dmin = UW_MIN(dmin, vdist(&S[mid], &S[picks[i]]));
            if (dmin > bd) { bd = dmin; bmid = mid; }
        }
        if (bmid < 0) break;
        f32 rv = 1e9f;
        int ri = -1;
        for (size_t i = 1; i + 1 < uw_vec_len(picks); i++) {
            if (is_static[picks[i]]) continue;
            f32 red = UW_MIN(vdist(&S[picks[i]], &S[picks[i - 1]]), vdist(&S[picks[i]], &S[picks[i + 1]]));
            if (red < rv) { rv = red; ri = (int)i; }
        }
        if (ri < 0 || bd <= 1.5f * rv) break;
        picks[ri] = bmid;
        is_static[bmid] = true;
        qsort(picks, uw_vec_len(picks), sizeof(int), cmp_int);
    }
    /* heroes: the longest segment's frame, then the most different ones (weighted by segment length) */
    int np = (int)uw_vec_len(picks);
    int hero[3] = { -1, -1, -1 }, nh = 0;
    f64 maxw = 0;
    for (int i = 0; i < np; i++) { const VsSegment *g = &r->segs[x.seg_of[picks[i]]]; if (g->t1 - g->t0 > maxw) { maxw = g->t1 - g->t0; hero[0] = i; } }
    if (hero[0] >= 0) nh = 1;
    while (nh < UW_MIN(3, np)) {
        f64 bv = -1;
        int bi = -1;
        for (int i = 0; i < np; i++) {
            bool used = false;
            for (int h = 0; h < nh; h++) used |= hero[h] == i;
            if (used) continue;
            const VsSegment *g = &r->segs[x.seg_of[picks[i]]];
            f32 dmin = 1;
            for (int h = 0; h < nh; h++) dmin = UW_MIN(dmin, hdist(S[picks[i]].hist, S[picks[hero[h]]].hist));
            f64 v = dmin * sqrt((g->t1 - g->t0) / UW_MAX(maxw, 1e-3));
            if (v > bv) { bv = v; bi = i; }
        }
        if (bi < 0) break;
        hero[nh++] = bi;
    }
    for (int i = 0; i < np; i++) {
        VsPick p;
        memset(&p, 0, sizeof p);
        p.sample = picks[i];
        p.t = S[picks[i]].t;
        p.segment = x.seg_of[picks[i]];
        p.static_fill = is_static[picks[i]];
        for (int h = 0; h < nh; h++) p.hero |= hero[h] == i;
        uw_vec_push(r->picks, p);
    }
    uw_free(is_static);
    uw_vec_free(runs);
    uw_vec_free(picks);
    uw_free(x.seg_of);
    uw_free(x.seg_hist);
}

/* ---- global measurements -------------------------------------------------------------------------------------- */
static UwColor median_color(const VsResult *r, bool right, f32 *dev) {
    int n = r->nsamples;
    f32 *ch = (f32 *)uw_alloc(sizeof(f32) * (size_t)n);
    f32 med[3];
    for (int c = 0; c < 3; c++) {
        for (int k = 0; k < n; k++) { UwColor e = right ? r->samples[k].edge_r : r->samples[k].edge_l; ch[k] = c == 0 ? e.r : c == 1 ? e.g : e.b; }
        qsort(ch, (size_t)n, sizeof(f32), cmp_f32);
        med[c] = ch[n / 2];
    }
    f64 d = 0;
    for (int k = 0; k < n; k++) {
        UwColor e = right ? r->samples[k].edge_r : r->samples[k].edge_l;
        d += (fabsf(e.r - med[0]) + fabsf(e.g - med[1]) + fabsf(e.b - med[2])) / 3;
    }
    *dev = (f32)(d / UW_MAX(n, 1));
    uw_free(ch);
    return uw_rgba(med[0], med[1], med[2], 1);
}

static UwColor mean_tiny(const VsSample *s) {
    f64 a[3] = { 0 };
    for (int i = 0; i < VS_TW * VS_TH; i++) for (int c = 0; c < 3; c++) a[c] += s->tiny[i * 3 + c];
    f64 n = VS_TW * VS_TH * 255.0;
    return uw_rgba((f32)(a[0] / n), (f32)(a[1] / n), (f32)(a[2] / n), 1);
}

static void measure(VsResult *r, ScanCtx *s) {
    VsSample *S = r->samples;
    int n = r->nsamples;
    f32 *lv = (f32 *)uw_alloc(sizeof(f32) * (size_t)n);
    f64 sat = 0, col = 0, warm = 0, mot = 0, br = 0;
    for (int k = 0; k < n; k++) { lv[k] = S[k].luma; br += S[k].luma; sat += S[k].sat; col += S[k].colorful; warm += S[k].warm; mot += S[k].score; }
    qsort(lv, (size_t)n, sizeof(f32), cmp_f32);
    r->bright_mean = (f32)(br / n);
    r->bright_p10 = lv[n / 10];
    r->bright_p90 = lv[(n * 9) / 10];
    r->sat_mean = (f32)(sat / n);
    r->colorful_mean = (f32)(col / n);
    r->warm_mean = (f32)(warm / n);
    r->motion_mean = (f32)(mot / n);
    r->cuts_per_min = (f32)(uw_vec_len(r->cuts) / UW_MAX(r->duration / 60.0, 1e-3));
    uw_free(lv);
    r->edge_l = median_color(r, false, &r->edge_l_dev);
    r->edge_r = median_color(r, true, &r->edge_r_dev);
    r->first_color = mean_tiny(&S[0]);
    r->last_color = mean_tiny(&S[n - 1]);
    int npx;
    u8 *px = gather_rgb(r, 0, n, 120000, &npx);
    r->npal = kmeans_rgb(px, npx, 6, r->palette);
    uw_free(px);
    for (size_t g = 0; g < uw_vec_len(r->segs); g++) {
        VsSegment *sg = &r->segs[g];
        f64 l = 0, m = 0;
        for (int k = sg->s0; k < sg->s1; k++) { l += S[k].luma; m += S[k].score; }
        int cnt = UW_MAX(1, sg->s1 - sg->s0);
        sg->luma = (f32)(l / cnt);
        sg->motion = (f32)(m / cnt);
        VsColor c3[3];
        u8 *sp = gather_rgb(r, sg->s0, sg->s1, 6000, &npx);
        int m3 = kmeans_rgb(sp, npx, 3, c3);
        for (int i = 0; i < 3; i++) sg->colors[i] = i < m3 ? c3[i].c : (m3 ? c3[0].c : uw_rgba(0, 0, 0, 1));
        uw_free(sp);
    }
    /* audio: loudness and tempo */
    if (s->all_n > VS_AUDIO_RATE) {
        r->has_audio = true;
        r->loudness_db = (f32)(10.0 * log10(s->all_sq / s->all_n + 1e-12));
        for (size_t k = 0; k < uw_vec_len(s->sec_sq); k++) uw_vec_push(r->loud_curve, (f32)(s->sec_n[k] ? 10.0 * log10(s->sec_sq[k] / s->sec_n[k] + 1e-12) : -120.0));
        int ne = (int)uw_vec_len(s->onset);
        if (ne > 64 && r->loudness_db > -45) {
            f32 *o = (f32 *)uw_alloc(sizeof(f32) * (size_t)ne);
            o[0] = 0;
            for (int k = 1; k < ne; k++) o[k] = UW_MAX(0.0f, logf(s->onset[k] + 1e-9f) - logf(s->onset[k - 1] + 1e-9f));
            f64 hop_rate = (f64)VS_AUDIO_RATE / 512.0, best = 0, mean = 0;
            int nl = 0, best_lag = 0;
            for (int lag = (int)(hop_rate * 60 / 180); lag <= (int)(hop_rate * 60 / 60); lag++) {
                f64 acc = 0;
                for (int k = lag; k < ne; k++) acc += (f64)o[k] * o[k - lag];
                acc /= (ne - lag);
                mean += acc;
                nl++;
                if (acc > best) { best = acc; best_lag = lag; }
            }
            mean /= UW_MAX(nl, 1);
            if (best_lag > 0) { r->bpm = (f32)(60.0 * hop_rate / best_lag); r->bpm_conf = (f32)(best / UW_MAX(mean, 1e-12)); }
            uw_free(o);
        }
    }
}

/* ---- analyse -------------------------------------------------------------------------------------------------- */
VsResult *vs_analyze(const VsClip *clips, int n, VsDepth depth, bool keep_audio, VsProgress cb, void *user,
                     volatile long *cancel, char *err, size_t errn) {
    err[0] = 0;
    if (n <= 0) { snprintf(err, errn, "播放列表里没有视频"); return NULL; }
    f64 t_start = uw_time_now();
    VsResult *r = UW_NEW(VsResult);
    r->duration = vs_total_duration(clips, n);
    /* at most ~3600 samples: 6 per second up to 10 minutes, then fewer */
    r->scan_fps = r->duration <= 600 ? 6.0 : UW_MAX(1.0, 3600.0 / r->duration);
    ScanCtx s;
    memset(&s, 0, sizeof s);
    s.r = r;
    s.total = r->duration;
    s.cb = cb;
    s.user = user;
    s.keep_audio = keep_audio;
    VsReader *rd = vs_reader_new(clips, n);
    for (int i = 0; i < n; i++) {
        if (cancel && *cancel) break;
        s.clip = &clips[i];
        s.ci = i;
        size_t before = uw_vec_len(r->samples);
        UwMediaIo io;
        const char *path;
        if (!vs_reader_open(rd, i, &io, &path)) { UW_LOGW("vision: cannot open clip %d (%s)", i, clips[i].name); continue; }
        MediaScanParams p;
        memset(&p, 0, sizeof p);
        p.path = path;
        p.io = path ? NULL : &io;
        p.t0 = clips[i].in;
        p.t1 = clips[i].out;
        p.fps = r->scan_fps;
        p.max_w = 320;
        p.max_h = 160;
        p.audio_rate = VS_AUDIO_RATE;
        p.on_frame = on_frame;
        p.on_audio = on_audio;
        p.user = &s;
        p.cancel = cancel;
        char e2[256];
        if (!media_scan(&p, NULL, e2, sizeof e2)) UW_LOGW("vision: scan of %s failed: %s", clips[i].name, e2);
        /* still images (or a single decoded frame): repeat it over the clip's duration */
        size_t got = uw_vec_len(r->samples) - before;
        if (got == 1) {
            VsSample one = r->samples[before];
            f64 len = clips[i].out - clips[i].in;
            for (f64 t = clips[i].start + 1.0 / r->scan_fps; t < clips[i].start + len; t += 1.0 / r->scan_fps) {
                VsSample c = one;
                c.t = t;
                c.hd = c.pd = c.score = 0;
                uw_vec_push(r->samples, c);
            }
        }
    }
    vs_reader_free(rd);
    if (cancel && *cancel) { snprintf(err, errn, "已取消"); vs_free(r); uw_vec_free(s.sec_sq); uw_vec_free(s.sec_n); uw_vec_free(s.onset); return NULL; }
    r->nsamples = (int)uw_vec_len(r->samples);
    if (r->nsamples < 2) {
        snprintf(err, errn, "无法读取视频画面");
        vs_free(r);
        uw_vec_free(s.sec_sq); uw_vec_free(s.sec_n); uw_vec_free(s.onset);
        return NULL;
    }
    if (cb) cb(user, 1.0f, "分析镜头");
    int *bounds = NULL;
    bool *excl = NULL;
    detect(r, &bounds, &excl);
    build_segments(r, bounds);
    select_frames(r, excl, depth);
    measure(r, &s);
    uw_vec_free(bounds);
    uw_free(excl);
    uw_vec_free(s.sec_sq);
    uw_vec_free(s.sec_n);
    uw_vec_free(s.onset);
    r->scan_seconds = uw_time_now() - t_start;
    UW_LOGI("vision: %d samples, %d segments, %d cuts, %d frames chosen in %.1f s", r->nsamples, (int)uw_vec_len(r->segs),
            (int)uw_vec_len(r->cuts), (int)uw_vec_len(r->picks), r->scan_seconds);
    return r;
}

void vs_drop_samples(VsResult *r) { if (r) { uw_vec_free(r->samples); r->samples = NULL; } }

void vs_free(VsResult *r) {
    if (!r) return;
    uw_vec_free(r->samples);
    uw_vec_free(r->segs);
    uw_vec_free(r->cuts);
    uw_vec_free(r->trans);
    uw_vec_free(r->picks);
    uw_vec_free(r->loud_curve);
    uw_vec_free(r->audio);
    uw_free(r);
}

/* ---- dossier JSON --------------------------------------------------------------------------------------------- */
static void hex_of(UwColor c, char out[8]) {
    snprintf(out, 8, "#%02X%02X%02X", (int)lroundf(uw_saturate(c.r) * 255), (int)lroundf(uw_saturate(c.g) * 255), (int)lroundf(uw_saturate(c.b) * 255));
}
static UwColor color_of(const char *h) {
    unsigned v = 0;
    if (h && h[0] == '#') sscanf(h + 1, "%06x", &v);
    return uw_hex(v, 1);
}
static f64 r2(f64 v) { return round(v * 100) / 100; }
static f64 r3(f64 v) { return round(v * 1000) / 1000; }

char *vs_to_json(const VsResult *r) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    char hx[8];
    yyjson_mut_obj_add_int(d, o, "version", 1);
    yyjson_mut_obj_add_real(d, o, "duration", r2(r->duration));
    yyjson_mut_obj_add_int(d, o, "width", r->width);
    yyjson_mut_obj_add_int(d, o, "height", r->height);
    yyjson_mut_obj_add_real(d, o, "scan_fps", r2(r->scan_fps));
    yyjson_mut_obj_add_real(d, o, "scan_seconds", r2(r->scan_seconds));
    yyjson_mut_obj_add_bool(d, o, "coarse", r->coarse);
    yyjson_mut_obj_add_int(d, o, "samples", r->nsamples);
    yyjson_mut_obj_add_int(d, o, "budget", r->budget);
    yyjson_mut_val *g = yyjson_mut_obj(d);
    yyjson_mut_obj_add_real(d, g, "brightness", r3(r->bright_mean));
    yyjson_mut_obj_add_real(d, g, "brightness_p10", r3(r->bright_p10));
    yyjson_mut_obj_add_real(d, g, "brightness_p90", r3(r->bright_p90));
    yyjson_mut_obj_add_real(d, g, "saturation", r3(r->sat_mean));
    yyjson_mut_obj_add_real(d, g, "colorfulness", r3(r->colorful_mean));
    yyjson_mut_obj_add_real(d, g, "warmth", r3(r->warm_mean));
    yyjson_mut_obj_add_real(d, g, "motion", r3(r->motion_mean));
    yyjson_mut_obj_add_real(d, g, "cuts_per_min", r2(r->cuts_per_min));
    hex_of(r->edge_l, hx); yyjson_mut_obj_add_strcpy(d, g, "edge_left", hx);
    hex_of(r->edge_r, hx); yyjson_mut_obj_add_strcpy(d, g, "edge_right", hx);
    yyjson_mut_obj_add_real(d, g, "edge_left_change", r3(r->edge_l_dev));
    yyjson_mut_obj_add_real(d, g, "edge_right_change", r3(r->edge_r_dev));
    hex_of(r->first_color, hx); yyjson_mut_obj_add_strcpy(d, g, "first_color", hx);
    hex_of(r->last_color, hx); yyjson_mut_obj_add_strcpy(d, g, "last_color", hx);
    yyjson_mut_obj_add_val(d, o, "measured", g);
    yyjson_mut_val *pal = yyjson_mut_arr(d);
    for (int i = 0; i < r->npal; i++) {
        yyjson_mut_val *c = yyjson_mut_obj(d);
        hex_of(r->palette[i].c, hx);
        yyjson_mut_obj_add_strcpy(d, c, "hex", hx);
        yyjson_mut_obj_add_real(d, c, "ratio", r3(r->palette[i].ratio));
        yyjson_mut_arr_append(pal, c);
    }
    yyjson_mut_obj_add_val(d, o, "palette", pal);
    yyjson_mut_val *au = yyjson_mut_obj(d);
    yyjson_mut_obj_add_bool(d, au, "has_audio", r->has_audio);
    if (r->has_audio) {
        yyjson_mut_obj_add_real(d, au, "loudness_db", r2(r->loudness_db));
        yyjson_mut_obj_add_real(d, au, "bpm", r2(r->bpm));
        yyjson_mut_obj_add_real(d, au, "bpm_confidence", r2(r->bpm_conf));
        yyjson_mut_val *lc = yyjson_mut_arr(d);
        for (size_t k = 0; k < uw_vec_len(r->loud_curve); k++) yyjson_mut_arr_add_real(d, lc, round(r->loud_curve[k] * 10) / 10);
        yyjson_mut_obj_add_val(d, au, "loudness_per_second", lc);
    }
    yyjson_mut_obj_add_val(d, o, "audio", au);
    yyjson_mut_val *cu = yyjson_mut_arr(d);
    for (size_t k = 0; k < uw_vec_len(r->cuts); k++) yyjson_mut_arr_add_real(d, cu, r2(r->cuts[k]));
    yyjson_mut_obj_add_val(d, o, "cuts", cu);
    yyjson_mut_val *tr = yyjson_mut_arr(d);
    for (size_t k = 0; k < uw_vec_len(r->trans); k++) {
        yyjson_mut_val *a = yyjson_mut_arr(d);
        yyjson_mut_arr_add_real(d, a, r2(r->trans[k].t0));
        yyjson_mut_arr_add_real(d, a, r2(r->trans[k].t1));
        yyjson_mut_arr_append(tr, a);
    }
    yyjson_mut_obj_add_val(d, o, "transitions", tr);
    yyjson_mut_val *sg = yyjson_mut_arr(d);
    for (size_t k = 0; k < uw_vec_len(r->segs); k++) {
        const VsSegment *s = &r->segs[k];
        yyjson_mut_val *x = yyjson_mut_obj(d);
        yyjson_mut_obj_add_real(d, x, "t0", r2(s->t0));
        yyjson_mut_obj_add_real(d, x, "t1", r2(s->t1));
        if (s->drift) yyjson_mut_obj_add_bool(d, x, "camera_move", true);
        yyjson_mut_obj_add_real(d, x, "brightness", r3(s->luma));
        yyjson_mut_obj_add_real(d, x, "motion", r3(s->motion));
        yyjson_mut_val *cs = yyjson_mut_arr(d);
        for (int i = 0; i < 3; i++) { hex_of(s->colors[i], hx); yyjson_mut_arr_add_strcpy(d, cs, hx); }
        yyjson_mut_obj_add_val(d, x, "colors", cs);
        yyjson_mut_arr_append(sg, x);
    }
    yyjson_mut_obj_add_val(d, o, "segments", sg);
    yyjson_mut_val *pk = yyjson_mut_arr(d);
    for (size_t k = 0; k < uw_vec_len(r->picks); k++) {
        const VsPick *p = &r->picks[k];
        yyjson_mut_val *x = yyjson_mut_obj(d);
        yyjson_mut_obj_add_real(d, x, "t", r2(p->t));
        yyjson_mut_obj_add_int(d, x, "segment", p->segment);
        if (p->hero) yyjson_mut_obj_add_bool(d, x, "hero", true);
        if (p->static_fill) yyjson_mut_obj_add_bool(d, x, "static", true);
        yyjson_mut_arr_append(pk, x);
    }
    yyjson_mut_obj_add_val(d, o, "frames", pk);
    yyjson_mut_doc_set_root(d, o);
    char *js = yyjson_mut_write(d, YYJSON_WRITE_PRETTY_TWO_SPACES, NULL);
    yyjson_mut_doc_free(d);
    char *out = uw_strdup(js);
    free(js);
    return out;
}

static f64 jget(yyjson_val *o, const char *k) { yyjson_val *v = yyjson_obj_get(o, k); return yyjson_is_num(v) ? yyjson_get_num(v) : 0; }

VsResult *vs_from_json(const char *json, size_t len) {
    yyjson_doc *doc = yyjson_read(json, len, 0);
    if (!doc) return NULL;
    yyjson_val *o = yyjson_doc_get_root(doc);
    if ((int)jget(o, "version") != 1) { yyjson_doc_free(doc); return NULL; }
    VsResult *r = UW_NEW(VsResult);
    r->duration = jget(o, "duration");
    r->width = (int)jget(o, "width");
    r->height = (int)jget(o, "height");
    r->scan_fps = jget(o, "scan_fps");
    r->scan_seconds = jget(o, "scan_seconds");
    r->coarse = yyjson_get_bool(yyjson_obj_get(o, "coarse"));
    r->nsamples = (int)jget(o, "samples");
    r->budget = (int)jget(o, "budget");
    yyjson_val *g = yyjson_obj_get(o, "measured");
    r->bright_mean = (f32)jget(g, "brightness");
    r->bright_p10 = (f32)jget(g, "brightness_p10");
    r->bright_p90 = (f32)jget(g, "brightness_p90");
    r->sat_mean = (f32)jget(g, "saturation");
    r->colorful_mean = (f32)jget(g, "colorfulness");
    r->warm_mean = (f32)jget(g, "warmth");
    r->motion_mean = (f32)jget(g, "motion");
    r->cuts_per_min = (f32)jget(g, "cuts_per_min");
    r->edge_l = color_of(yyjson_get_str(yyjson_obj_get(g, "edge_left")));
    r->edge_r = color_of(yyjson_get_str(yyjson_obj_get(g, "edge_right")));
    r->edge_l_dev = (f32)jget(g, "edge_left_change");
    r->edge_r_dev = (f32)jget(g, "edge_right_change");
    r->first_color = color_of(yyjson_get_str(yyjson_obj_get(g, "first_color")));
    r->last_color = color_of(yyjson_get_str(yyjson_obj_get(g, "last_color")));
    size_t i, n;
    yyjson_val *it;
    yyjson_arr_foreach(yyjson_obj_get(o, "palette"), i, n, it) {
        if (r->npal >= 6) break;
        r->palette[r->npal].c = color_of(yyjson_get_str(yyjson_obj_get(it, "hex")));
        r->palette[r->npal].ratio = (f32)jget(it, "ratio");
        r->npal++;
    }
    yyjson_val *au = yyjson_obj_get(o, "audio");
    r->has_audio = yyjson_get_bool(yyjson_obj_get(au, "has_audio"));
    r->loudness_db = (f32)jget(au, "loudness_db");
    r->bpm = (f32)jget(au, "bpm");
    r->bpm_conf = (f32)jget(au, "bpm_confidence");
    yyjson_arr_foreach(yyjson_obj_get(au, "loudness_per_second"), i, n, it) uw_vec_push(r->loud_curve, (f32)yyjson_get_num(it));
    yyjson_arr_foreach(yyjson_obj_get(o, "cuts"), i, n, it) uw_vec_push(r->cuts, yyjson_get_num(it));
    yyjson_arr_foreach(yyjson_obj_get(o, "transitions"), i, n, it) {
        VsSpan sp = { yyjson_get_num(yyjson_arr_get(it, 0)), yyjson_get_num(yyjson_arr_get(it, 1)) };
        uw_vec_push(r->trans, sp);
    }
    yyjson_arr_foreach(yyjson_obj_get(o, "segments"), i, n, it) {
        VsSegment s;
        memset(&s, 0, sizeof s);
        s.t0 = jget(it, "t0");
        s.t1 = jget(it, "t1");
        s.drift = yyjson_get_bool(yyjson_obj_get(it, "camera_move"));
        s.luma = (f32)jget(it, "brightness");
        s.motion = (f32)jget(it, "motion");
        for (int c = 0; c < 3; c++) s.colors[c] = color_of(yyjson_get_str(yyjson_arr_get(yyjson_obj_get(it, "colors"), (size_t)c)));
        s.s0 = s.s1 = -1;
        uw_vec_push(r->segs, s);
    }
    yyjson_arr_foreach(yyjson_obj_get(o, "frames"), i, n, it) {
        VsPick p;
        memset(&p, 0, sizeof p);
        p.t = jget(it, "t");
        p.segment = (i32)jget(it, "segment");
        p.hero = yyjson_get_bool(yyjson_obj_get(it, "hero"));
        p.static_fill = yyjson_get_bool(yyjson_obj_get(it, "static"));
        p.sample = -1;
        uw_vec_push(r->picks, p);
    }
    yyjson_doc_free(doc);
    return r;
}

static const char *level(f32 v, f32 a, f32 b, const char *lo, const char *mid, const char *hi) { return v < a ? lo : v < b ? mid : hi; }

char *vs_summary_text(const VsResult *r) {
    UwStr s = { 0 };
    char hx[8], h2[8];
    uw_str_appendf(&s, "测量数据（程序在本机逐帧分析得到，数值准确；颜色请以这里为准）：\n");
    uw_str_appendf(&s, "- 时长 %.1f 秒，画面 %d×%d（分析尺寸，比例同原片），镜头 / 段落 %d 个，每分钟切换 %.1f 次%s\n", r->duration, r->width, r->height,
                   (int)uw_vec_len(r->segs), r->cuts_per_min, r->coarse ? "（视频较长，只分析了关键帧）" : "");
    uw_str_appendf(&s, "- 亮度 %.2f（0~1，10%%~90%% 区间 %.2f~%.2f，%s），饱和度 %.2f（%s），色彩丰富度 %.2f，冷暖 %+.2f（%s），运动 %.3f（%s）\n",
                   r->bright_mean, r->bright_p10, r->bright_p90, level(r->bright_mean, 0.25f, 0.6f, "偏暗", "中等", "明亮"), r->sat_mean,
                   level(r->sat_mean, 0.2f, 0.45f, "低饱和", "中等", "高饱和"), r->colorful_mean, r->warm_mean,
                   level(r->warm_mean, -0.04f, 0.04f, "偏冷", "中性", "偏暖"), r->motion_mean, level(r->motion_mean, 0.03f, 0.08f, "平静", "适中", "强烈"));
    uw_str_appendf(&s, "- 主色（按画面占比）：");
    for (int i = 0; i < r->npal; i++) { hex_of(r->palette[i].c, hx); uw_str_appendf(&s, "%s%s %.0f%%", i ? "，" : "", hx, r->palette[i].ratio * 100); }
    hex_of(r->edge_l, hx);
    hex_of(r->edge_r, h2);
    uw_str_appendf(&s, "\n- 画面左边缘平均色 %s（随时间变化 %.2f），右边缘 %s（变化 %.2f）——中墙两侧区域与视频衔接时以它们为底色\n", hx, r->edge_l_dev, h2, r->edge_r_dev);
    hex_of(r->first_color, hx);
    hex_of(r->last_color, h2);
    uw_str_appendf(&s, "- 片头平均色 %s，片尾平均色 %s（循环播放时首尾相接）\n", hx, h2);
    if (r->has_audio) {
        uw_str_appendf(&s, "- 声音：平均响度 %.1f dBFS", r->loudness_db);
        if (r->bpm > 0 && r->bpm_conf > 1.3f) uw_str_appendf(&s, "，节奏约 %.0f BPM（可信度 %.1f）", r->bpm, r->bpm_conf);
        uw_str_appendf(&s, "\n");
    } else uw_str_appendf(&s, "- 没有声音\n");
    uw_str_appendf(&s, "- 段落（时间 / 亮度 / 运动 / 主要颜色）：\n");
    size_t ns = uw_vec_len(r->segs), step = ns > 40 ? (ns + 39) / 40 : 1;
    for (size_t k = 0; k < ns; k += step) {
        const VsSegment *g = &r->segs[k];
        char c0[8], c1[8];
        hex_of(g->colors[0], c0);
        hex_of(g->colors[1], c1);
        uw_str_appendf(&s, "  %.1f–%.1fs%s 亮度%.2f 运动%.3f %s %s\n", g->t0, g->t1, g->drift ? "（运镜）" : "", g->luma, g->motion, c0, c1);
    }
    if (step > 1) uw_str_appendf(&s, "  （段落较多，每 %d 个列出一个）\n", (int)step);
    if (uw_vec_len(r->trans)) {
        uw_str_appendf(&s, "- 渐变转场：");
        for (size_t k = 0; k < uw_vec_len(r->trans) && k < 20; k++) uw_str_appendf(&s, "%s%.1f–%.1fs", k ? "，" : "", r->trans[k].t0, r->trans[k].t1);
        uw_str_appendf(&s, "\n");
    }
    return s.ptr;
}
