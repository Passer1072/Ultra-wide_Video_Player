#include "ocr.h"
#include "components.h"
#include "../base/thread.h"
#include "onnxruntime_c_api.h"
#include <math.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static UwMutex g_lock;
static bool g_tried, g_ok;
static char g_err[256];
static const OrtApi *O;
static OrtEnv *g_env;
static OrtSession *g_det, *g_rec;
static OrtMemoryInfo *g_mem;
static char g_det_in[64], g_det_out[64], g_rec_in[64], g_rec_out[64];
static char **g_dict;            /* vec: index 0 = CTC blank */

#define CHECK(expr) do { OrtStatus *st_ = (expr); if (st_) { snprintf(g_err, sizeof g_err, "OCR: %s", O->GetErrorMessage(st_)); O->ReleaseStatus(st_); goto fail; } } while (0)

static OrtSession *open_session(const char *file, char *in_name, char *out_name) {
    char path[1024];
    if (!comp_file(COMP_OCR, file, path, sizeof path)) { snprintf(g_err, sizeof g_err, "缺少文字识别模型 %s", file); return NULL; }
    OrtSessionOptions *so = NULL;
    OrtSession *s = NULL;
    OrtAllocator *al = NULL;
    char *nm = NULL;
    CHECK(O->CreateSessionOptions(&so));
    {
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        CHECK(O->SetIntraOpNumThreads(so, (int)UW_CLAMP(si.dwNumberOfProcessors / 2, 2, 8)));
    }
    CHECK(O->SetSessionGraphOptimizationLevel(so, ORT_ENABLE_ALL));
    {
        wchar_t *w = uw_utf8_to_wide(path);
        OrtStatus *st = O->CreateSession(g_env, w, so, &s);
        uw_free(w);
        if (st) { snprintf(g_err, sizeof g_err, "OCR 模型 %s：%s", file, O->GetErrorMessage(st)); O->ReleaseStatus(st); goto fail; }
    }
    CHECK(O->GetAllocatorWithDefaultOptions(&al));
    CHECK(O->SessionGetInputName(s, 0, al, &nm));
    snprintf(in_name, 64, "%s", nm);
    O->AllocatorFree(al, nm);
    nm = NULL;
    CHECK(O->SessionGetOutputName(s, 0, al, &nm));
    snprintf(out_name, 64, "%s", nm);
    O->AllocatorFree(al, nm);
    O->ReleaseSessionOptions(so);
    return s;
fail:
    if (so) O->ReleaseSessionOptions(so);
    if (s) O->ReleaseSession(s);
    return NULL;
}

/* character table: the "character" entry of the recognition model's metadata, one character per line */
static bool load_dict(void) {
    OrtModelMetadata *md = NULL;
    OrtAllocator *al = NULL;
    char *val = NULL;
    CHECK(O->GetAllocatorWithDefaultOptions(&al));
    CHECK(O->SessionGetModelMetadata(g_rec, &md));
    CHECK(O->ModelMetadataLookupCustomMetadataMap(md, al, "character", &val));
    O->ReleaseModelMetadata(md);
    md = NULL;
    if (!val) { snprintf(g_err, sizeof g_err, "OCR 识别模型里没有字符表"); return false; }
    uw_vec_push(g_dict, uw_strdup(""));          /* blank */
    for (char *p = val; *p;) {
        char *e = strchr(p, '\n');
        size_t n = e ? (size_t)(e - p) : strlen(p);
        if (n && p[n - 1] == '\r') n--;
        char *s = (char *)uw_alloc(n + 1);
        memcpy(s, p, n);
        uw_vec_push(g_dict, s);
        if (!e) break;
        p = e + 1;
    }
    uw_vec_push(g_dict, uw_strdup(" "));         /* use_space_char */
    O->AllocatorFree(al, val);
    return true;
fail:
    if (md) O->ReleaseModelMetadata(md);
    return false;
}

static bool init_locked(void) {
    if (g_tried) return g_ok;
    g_tried = true;
    if (!comp_ready(COMP_OCR)) { snprintf(g_err, sizeof g_err, "文字识别组件未安装（设置 › 本地 AI 组件）"); return false; }
    void *ort_mod = NULL, *sh = NULL;
    if (!comp_load_runtime(&ort_mod, &sh, g_err, sizeof g_err)) return false;
    typedef const OrtApiBase *(ORT_API_CALL *GetBase)(void);
    GetBase gb = (GetBase)(void *)GetProcAddress((HMODULE)ort_mod, "OrtGetApiBase");
    if (!gb) { snprintf(g_err, sizeof g_err, "onnxruntime.dll 不可用"); return false; }
    O = gb()->GetApi(ORT_API_VERSION);
    if (!O) { snprintf(g_err, sizeof g_err, "ONNX Runtime 版本不匹配"); return false; }
    CHECK(O->CreateEnv(ORT_LOGGING_LEVEL_ERROR, "uw-ocr", &g_env));
    CHECK(O->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &g_mem));
    g_det = open_session("ch_PP-OCRv5_det_mobile.onnx", g_det_in, g_det_out);
    if (!g_det) return false;
    g_rec = open_session("ch_PP-OCRv5_rec_mobile.onnx", g_rec_in, g_rec_out);
    if (!g_rec || !load_dict()) return false;
    UW_LOGI("ocr: ready (%d characters)", (int)uw_vec_len(g_dict));
    g_ok = true;
    return true;
fail:
    return false;
}

bool ocr_available(char *why, size_t n) {
    uw_mutex_lock(&g_lock);
    bool ok = init_locked();
    if (!ok && why) snprintf(why, n, "%s", g_err);
    uw_mutex_unlock(&g_lock);
    return ok;
}

/* ---- inference helpers --------------------------------------------------------------------------------------- */
static OrtValue *run1(OrtSession *s, const char *in, const char *out, f32 *data, const i64 *shape, int nd, f32 **res, i64 *dims, size_t *nd_out) {
    OrtValue *iv = NULL, *ov = NULL;
    size_t count = 1;
    for (int i = 0; i < nd; i++) count *= (size_t)shape[i];
    OrtStatus *st = O->CreateTensorWithDataAsOrtValue(g_mem, data, count * sizeof(f32), shape, (size_t)nd, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &iv);
    if (st) { snprintf(g_err, sizeof g_err, "OCR: %s", O->GetErrorMessage(st)); O->ReleaseStatus(st); return NULL; }
    st = O->Run(s, NULL, &in, (const OrtValue *const *)&iv, 1, &out, 1, &ov);
    O->ReleaseValue(iv);
    if (st) { snprintf(g_err, sizeof g_err, "OCR: %s", O->GetErrorMessage(st)); O->ReleaseStatus(st); return NULL; }
    OrtTensorTypeAndShapeInfo *ti = NULL;
    O->GetTensorTypeAndShape(ov, &ti);
    O->GetDimensionsCount(ti, nd_out);
    if (*nd_out > 4) *nd_out = 4;
    O->GetDimensions(ti, dims, *nd_out);
    O->ReleaseTensorTypeAndShapeInfo(ti);
    O->GetTensorMutableData(ov, (void **)res);
    return ov;
}

/* bilinear sample of an RGBA image into a CHW float tensor (BGR order, as PaddleOCR was trained on cv2 images) */
static void to_tensor(const u8 *rgba, int iw, int ih, int sx, int sy, int sw, int sh, f32 *dst, int dw, int dh, int dst_w_total,
                      const f32 mean[3], const f32 inv_std[3]) {
    for (int y = 0; y < dh; y++) {
        f32 fy = sy + (y + 0.5f) * sh / dh - 0.5f;
        int y0 = UW_CLAMP((int)floorf(fy), 0, ih - 1), y1 = UW_MIN(y0 + 1, ih - 1);
        f32 ty = uw_saturate(fy - y0);
        for (int x = 0; x < dw; x++) {
            f32 fx = sx + (x + 0.5f) * sw / dw - 0.5f;
            int x0 = UW_CLAMP((int)floorf(fx), 0, iw - 1), x1 = UW_MIN(x0 + 1, iw - 1);
            f32 tx = uw_saturate(fx - x0);
            for (int c = 0; c < 3; c++) {
                int ch = 2 - c;                                   /* B, G, R */
                f32 a = rgba[((size_t)y0 * iw + x0) * 4 + ch], b = rgba[((size_t)y0 * iw + x1) * 4 + ch];
                f32 cc = rgba[((size_t)y1 * iw + x0) * 4 + ch], d = rgba[((size_t)y1 * iw + x1) * 4 + ch];
                f32 v = (a + (b - a) * tx) * (1 - ty) + (cc + (d - cc) * tx) * ty;
                dst[(size_t)c * dh * dst_w_total + (size_t)y * dst_w_total + x] = (v / 255.0f - mean[c]) * inv_std[c];
            }
        }
    }
}

typedef struct Box { int x0, y0, x1, y1; f32 score; } Box;
static int cmp_box(const void *a, const void *b) {
    const Box *p = (const Box *)a, *q = (const Box *)b;
    int dy = ((p->y0 + p->y1) - (q->y0 + q->y1)) / 2;
    int lh = UW_MIN(p->y1 - p->y0, q->y1 - q->y0) / 2;
    if (abs(dy) > lh) return dy;                      /* different rows */
    return p->x0 - q->x0;
}

static bool ocr_locked(const u8 *rgba, int w, int h, OcrLine **out) {
    /* ---- detection ---- */
    /* like PaddleOCR / RapidOCR: the short side at least 736 (small text in phone footage needs the upscale), long side <= 2048 */
    f64 sc = UW_MAX(1.0, 736.0 / UW_MIN(w, h));
    if (UW_MAX(w, h) * sc > 1280) sc = 1280.0 / UW_MAX(w, h);      /* detection only finds boxes: 1280 is enough and 2x faster */
    int dw = UW_MAX(32, (int)(w * sc + 16) / 32 * 32), dh = UW_MAX(32, (int)(h * sc + 16) / 32 * 32);
    static const f32 dmean[3] = { 0.485f, 0.456f, 0.406f }, dstd[3] = { 1 / 0.229f, 1 / 0.224f, 1 / 0.225f };
    f32 *t = (f32 *)uw_alloc(sizeof(f32) * 3 * (size_t)dw * dh);
    to_tensor(rgba, w, h, 0, 0, w, h, t, dw, dh, dw, dmean, dstd);
    i64 shape[4] = { 1, 3, dh, dw }, dims[4] = { 0 };
    size_t nd = 0;
    f32 *prob = NULL;
    OrtValue *ov = run1(g_det, g_det_in, g_det_out, t, shape, 4, &prob, dims, &nd);
    uw_free(t);
    if (!ov) return false;
    int pw = (int)dims[nd - 1], ph = (int)dims[nd - 2];
    /* binary map -> connected components (4-neighbour flood fill) -> boxes */
    u8 *bin = (u8 *)uw_alloc((size_t)pw * ph);
    for (int i = 0; i < pw * ph; i++) bin[i] = prob[i] > 0.3f;
    int *stack = (int *)uw_alloc(sizeof(int) * (size_t)pw * ph);
    Box *boxes = NULL;
    for (int i = 0; i < pw * ph; i++) {
        if (bin[i] != 1) continue;
        int sp = 0, cnt = 0;
        f64 sum = 0;
        Box b = { pw, ph, 0, 0, 0 };
        stack[sp++] = i;
        bin[i] = 2;
        while (sp) {
            int k = stack[--sp], x = k % pw, y = k / pw;
            cnt++;
            sum += prob[k];
            if (x < b.x0) b.x0 = x;
            if (x > b.x1) b.x1 = x;
            if (y < b.y0) b.y0 = y;
            if (y > b.y1) b.y1 = y;
            const int nb[4] = { k - 1, k + 1, k - pw, k + pw };
            const bool okn[4] = { x > 0, x < pw - 1, y > 0, y < ph - 1 };
            for (int q = 0; q < 4; q++) if (okn[q] && bin[nb[q]] == 1) { bin[nb[q]] = 2; stack[sp++] = nb[q]; }
        }
        b.score = (f32)(sum / cnt);
        int bw = b.x1 - b.x0 + 1, bh = b.y1 - b.y0 + 1;
        if (b.score < 0.5f || UW_MIN(bw, bh) < 3) continue;
        /* unclip (DB): grow by area * ratio / perimeter */
        f32 d = (f32)(bw * bh) * 1.6f / (2.0f * (bw + bh));
        b.x0 = (int)UW_MAX(0, b.x0 - d); b.y0 = (int)UW_MAX(0, b.y0 - d);
        b.x1 = (int)UW_MIN(pw - 1, b.x1 + d); b.y1 = (int)UW_MIN(ph - 1, b.y1 + d);
        /* back to image pixels */
        b.x0 = b.x0 * w / pw; b.x1 = (b.x1 + 1) * w / pw; b.y0 = b.y0 * h / ph; b.y1 = (b.y1 + 1) * h / ph;
        uw_vec_push(boxes, b);
    }
    O->ReleaseValue(ov);
    uw_free(bin);
    uw_free(stack);
    if (uw_vec_len(boxes)) qsort(boxes, uw_vec_len(boxes), sizeof(Box), cmp_box);
    /* ---- recognition, one line at a time ---- */
    static const f32 rmean[3] = { 0.5f, 0.5f, 0.5f }, rstd[3] = { 2.0f, 2.0f, 2.0f };
    for (size_t bi = 0; bi < uw_vec_len(boxes) && bi < 80; bi++) {
        Box *b = &boxes[bi];
        int cw = b->x1 - b->x0, ch = b->y1 - b->y0;
        if (cw < 4 || ch < 4) continue;
        int rw = UW_CLAMP((int)ceilf(48.0f * cw / ch), 16, 1600);
        f32 *rt = (f32 *)uw_alloc(sizeof(f32) * 3 * 48 * (size_t)rw);
        to_tensor(rgba, w, h, b->x0, b->y0, cw, ch, rt, rw, 48, rw, rmean, rstd);
        i64 rs[4] = { 1, 3, 48, rw }, rd[4] = { 0 };
        size_t rnd = 0;
        f32 *pr = NULL;
        OrtValue *rv = run1(g_rec, g_rec_in, g_rec_out, rt, rs, 4, &pr, rd, &rnd);
        uw_free(rt);
        if (!rv) continue;
        int T = (int)rd[1], C = (int)rd[2];
        OcrLine line;
        memset(&line, 0, sizeof line);
        size_t tl = 0;
        f64 csum = 0;
        int ccount = 0, last = -1;
        for (int s = 0; s < T; s++) {
            const f32 *row = pr + (size_t)s * C;
            int best = 0;
            for (int k = 1; k < C; k++) if (row[k] > row[best]) best = k;
            if (best != 0 && best != last && best < (int)uw_vec_len(g_dict)) {
                const char *ch8 = g_dict[best];
                size_t l = strlen(ch8);
                if (tl + l < sizeof line.text - 1) { memcpy(line.text + tl, ch8, l); tl += l; }
                csum += row[best];
                ccount++;
            }
            last = best;
        }
        O->ReleaseValue(rv);
        line.text[tl] = 0;
        if (!ccount) continue;
        line.conf = (f32)(csum / ccount);
        line.x = (f32)b->x0; line.y = (f32)b->y0; line.w = (f32)cw; line.h = (f32)ch;
        uw_vec_push(*out, line);
    }
    uw_vec_free(boxes);
    return true;
}

bool ocr_run(const u8 *rgba, int w, int h, OcrLine **out, char *err, size_t errn) {
    *out = NULL;
    uw_mutex_lock(&g_lock);
    bool ok = init_locked() && ocr_locked(rgba, w, h, out);
    if (!ok) snprintf(err, errn, "%s", g_err);
    uw_mutex_unlock(&g_lock);
    return ok;
}

void ocr_shutdown(void) {
    uw_mutex_lock(&g_lock);
    if (O) {
        if (g_det) O->ReleaseSession(g_det);
        if (g_rec) O->ReleaseSession(g_rec);
        if (g_mem) O->ReleaseMemoryInfo(g_mem);
        if (g_env) O->ReleaseEnv(g_env);
    }
    g_det = g_rec = NULL;
    g_mem = NULL;
    g_env = NULL;
    for (size_t i = 0; i < uw_vec_len(g_dict); i++) uw_free(g_dict[i]);
    uw_vec_free(g_dict);
    g_dict = NULL;
    g_tried = g_ok = false;
    uw_mutex_unlock(&g_lock);
}
