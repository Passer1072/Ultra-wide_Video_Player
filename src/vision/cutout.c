#include "cutout.h"
#include "components.h"
#include "../base/thread.h"
#include "onnxruntime_c_api.h"
#include <math.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/* ---- colour ------------------------------------------------------------------------------------------------------ */
static f32 cdist(const u8 *p, const f32 bg[3]) {
    f32 dr = p[0] - bg[0], dg = p[1] - bg[1], db = p[2] - bg[2];
    return sqrtf(dr * dr + dg * dg + db * db) / 441.67f;      /* 0..1 */
}

/* the most common colour on the border (4 bits per channel), averaged; returns how much of the border has it */
static f32 border_color(const u8 *px, int w, int h, f32 tol, f32 bg[3], f32 *transparent) {
    static u32 hist[4096];
    memset(hist, 0, sizeof hist);
    int n = 0, ntrans = 0;
#define BORDER_EACH(body) \
    for (int x = 0; x < w; x++) { const u8 *p = px + (size_t)x * 4; body; p = px + ((size_t)(h - 1) * w + x) * 4; body; } \
    for (int y = 1; y < h - 1; y++) { const u8 *p = px + (size_t)y * w * 4; body; p = px + ((size_t)y * w + w - 1) * 4; body; }
    BORDER_EACH({ n++; if (p[3] < 128) ntrans++; else hist[(p[0] >> 4) << 8 | (p[1] >> 4) << 4 | (p[2] >> 4)]++; })
    *transparent = n ? (f32)ntrans / n : 0;
    int best = 0;
    for (int i = 1; i < 4096; i++) if (hist[i] > hist[best]) best = i;
    f64 acc[3] = { 0 };
    int cnt = 0;
    BORDER_EACH({ if (p[3] >= 128 && ((p[0] >> 4) << 8 | (p[1] >> 4) << 4 | (p[2] >> 4)) == best) { acc[0] += p[0]; acc[1] += p[1]; acc[2] += p[2]; cnt++; } })
    if (!cnt) { bg[0] = bg[1] = bg[2] = 255; return 0; }
    for (int k = 0; k < 3; k++) bg[k] = (f32)(acc[k] / cnt);
    int same = 0;
    BORDER_EACH({ if (p[3] >= 128 && cdist(p, bg) <= tol) same++; })
#undef BORDER_EACH
    return n ? (f32)same / n : 0;
}

static f32 cutout_color(u8 *px, int w, int h, f32 tol, const f32 bg[3]) {
    size_t n = (size_t)w * h;
    u8 *mark = (u8 *)uw_alloc(n);              /* 1 = background */
    int *queue = (int *)uw_alloc(n * sizeof(int));
    size_t qh = 0, qt = 0;
#define PUSH(i) do { int i_ = (i); const u8 *p_ = px + (size_t)i_ * 4; if (!mark[i_] && (p_[3] < 16 || cdist(p_, bg) <= tol)) { mark[i_] = 1; queue[qt++] = i_; } } while (0)
    for (int x = 0; x < w; x++) { PUSH(x); PUSH((h - 1) * w + x); }
    for (int y = 0; y < h; y++) { PUSH(y * w); PUSH(y * w + w - 1); }
    while (qh < qt) {
        int i = queue[qh++], x = i % w, y = i / w;
        if (x > 0) PUSH(i - 1);
        if (x < w - 1) PUSH(i + 1);
        if (y > 0) PUSH(i - w);
        if (y < h - 1) PUSH(i + w);
    }
#undef PUSH
    uw_free(queue);
    /* holes: closed areas of exactly the background colour (the inside of an "O", the gaps of a lattice) go too */
    if (qt > n / 50)
        for (size_t i = 0; i < n; i++) {
            const u8 *p = px + i * 4;
            if (!mark[i] && p[3] >= 16 && cdist(p, bg) <= tol * 0.5f) mark[i] = 1;
        }
    /* soft edge: pixels next to the background keep only the part of them that is not the background colour */
    size_t removed = 0;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            size_t i = (size_t)y * w + x;
            u8 *p = px + i * 4;
            if (mark[i]) { p[3] = 0; removed++; continue; }
            bool edge = false;
            for (int dy = -2; dy <= 2 && !edge; dy++)
                for (int dx = -2; dx <= 2; dx++) {
                    int xx = x + dx, yy = y + dy;
                    if (xx < 0 || yy < 0 || xx >= w || yy >= h) continue;
                    if (mark[(size_t)yy * w + xx]) { edge = true; break; }
                }
            if (!edge) continue;
            f32 a = uw_saturate((cdist(p, bg) - tol * 0.6f) / UW_MAX(tol * 1.6f, 0.02f));
            if (a >= 0.999f) continue;
            if (a > 0.02f)
                for (int k = 0; k < 3; k++) p[k] = (u8)UW_CLAMP((p[k] - bg[k] * (1 - a)) / a, 0.0f, 255.0f);   /* take the background out of the colour */
            p[3] = (u8)(p[3] * a);
        }
    uw_free(mark);
    return (f32)removed / (f32)n;
}

/* ---- model -------------------------------------------------------------------------------------------------------- */
#define NET 320
static UwMutex g_lock;
static bool g_tried, g_ok;
static char g_err[256];
static const OrtApi *O;
static OrtEnv *g_env;
static OrtSession *g_net;
static OrtMemoryInfo *g_mem;
static char g_in[64], g_out[64];

#define CHECK(expr) do { OrtStatus *st_ = (expr); if (st_) { snprintf(g_err, sizeof g_err, "抠图模型：%s", O->GetErrorMessage(st_)); O->ReleaseStatus(st_); goto fail; } } while (0)

static bool init_locked(void) {
    if (g_tried) return g_ok;
    g_tried = true;
    char path[1024];
    OrtSessionOptions *so = NULL;
    OrtAllocator *al = NULL;
    char *nm = NULL;
    if (!comp_file(COMP_MATTING, "u2netp.onnx", path, sizeof path)) { snprintf(g_err, sizeof g_err, "AI 抠图组件未安装（设置 › 本地 AI 组件）"); return false; }
    void *ort_mod = NULL, *sh = NULL;
    if (!comp_load_runtime(&ort_mod, &sh, g_err, sizeof g_err)) return false;
    typedef const OrtApiBase *(ORT_API_CALL *GetBase)(void);
    GetBase gb = (GetBase)(void *)GetProcAddress((HMODULE)ort_mod, "OrtGetApiBase");
    if (!gb) { snprintf(g_err, sizeof g_err, "onnxruntime.dll 不可用"); return false; }
    O = gb()->GetApi(ORT_API_VERSION);
    if (!O) { snprintf(g_err, sizeof g_err, "ONNX Runtime 版本不匹配"); return false; }
    CHECK(O->CreateEnv(ORT_LOGGING_LEVEL_ERROR, "uw-cutout", &g_env));
    CHECK(O->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &g_mem));
    CHECK(O->CreateSessionOptions(&so));
    {
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        CHECK(O->SetIntraOpNumThreads(so, (int)UW_CLAMP(si.dwNumberOfProcessors / 2, 2, 8)));
    }
    CHECK(O->SetSessionGraphOptimizationLevel(so, ORT_ENABLE_ALL));
    {
        wchar_t *wp = uw_utf8_to_wide(path);
        OrtStatus *st = O->CreateSession(g_env, wp, so, &g_net);
        uw_free(wp);
        if (st) { snprintf(g_err, sizeof g_err, "抠图模型：%s", O->GetErrorMessage(st)); O->ReleaseStatus(st); goto fail; }
    }
    CHECK(O->GetAllocatorWithDefaultOptions(&al));
    CHECK(O->SessionGetInputName(g_net, 0, al, &nm));
    snprintf(g_in, sizeof g_in, "%s", nm);
    O->AllocatorFree(al, nm);
    CHECK(O->SessionGetOutputName(g_net, 0, al, &nm));
    snprintf(g_out, sizeof g_out, "%s", nm);
    O->AllocatorFree(al, nm);
    O->ReleaseSessionOptions(so);
    UW_LOGI("cutout: model ready (%s -> %s)", g_in, g_out);
    g_ok = true;
    return true;
fail:
    if (so) O->ReleaseSessionOptions(so);
    return false;
}

bool cutout_ai_available(char *why, size_t n) {
    uw_mutex_lock(&g_lock);
    bool ok = init_locked();
    if (!ok && why) snprintf(why, n, "%s", g_err);
    uw_mutex_unlock(&g_lock);
    return ok;
}

static f32 sample_bilinear(const f32 *m, int mw, int mh, f32 fx, f32 fy) {
    int x0 = UW_CLAMP((int)floorf(fx), 0, mw - 1), y0 = UW_CLAMP((int)floorf(fy), 0, mh - 1);
    int x1 = UW_MIN(x0 + 1, mw - 1), y1 = UW_MIN(y0 + 1, mh - 1);
    f32 tx = uw_saturate(fx - x0), ty = uw_saturate(fy - y0);
    f32 a = m[y0 * mw + x0] * (1 - tx) + m[y0 * mw + x1] * tx, b = m[y1 * mw + x0] * (1 - tx) + m[y1 * mw + x1] * tx;
    return a * (1 - ty) + b * ty;
}

static bool cutout_ai(u8 *px, int w, int h, f32 *removed, char *err, size_t errn) {
    bool ok = false;
    f32 *in = NULL;
    OrtValue *iv = NULL, *ov = NULL;
    uw_mutex_lock(&g_lock);
    if (!init_locked()) goto fail;
    /* 320 x 320, area-averaged, RGB / max, ImageNet mean and deviation (what rembg feeds this model) */
    in = (f32 *)uw_alloc((size_t)3 * NET * NET * sizeof(f32));
    f32 maxv = 1;
    for (int y = 0; y < NET; y++) {
        int y0 = (int)((i64)y * h / NET), y1 = UW_MAX((int)((i64)(y + 1) * h / NET), y0 + 1);
        for (int x = 0; x < NET; x++) {
            int x0 = (int)((i64)x * w / NET), x1 = UW_MAX((int)((i64)(x + 1) * w / NET), x0 + 1);
            f64 acc[3] = { 0 };
            int cnt = 0;
            for (int yy = y0; yy < y1 && yy < h; yy++)
                for (int xx = x0; xx < x1 && xx < w; xx++) {
                    const u8 *p = px + ((size_t)yy * w + xx) * 4;
                    f32 a = p[3] / 255.0f;                         /* transparent parts count as white */
                    for (int k = 0; k < 3; k++) acc[k] += p[k] * a + 255.0f * (1 - a);
                    cnt++;
                }
            for (int k = 0; k < 3; k++) {
                f32 v = cnt ? (f32)(acc[k] / cnt) : 255.0f;
                in[(size_t)k * NET * NET + (size_t)y * NET + x] = v;
                if (v > maxv) maxv = v;
            }
        }
    }
    static const f32 mean[3] = { 0.485f, 0.456f, 0.406f }, dev[3] = { 0.229f, 0.224f, 0.225f };
    for (int k = 0; k < 3; k++)
        for (int i = 0; i < NET * NET; i++) { f32 *v = &in[(size_t)k * NET * NET + i]; *v = (*v / maxv - mean[k]) / dev[k]; }
    const i64 shape[4] = { 1, 3, NET, NET };
    const char *in_name = g_in, *out_name = g_out;
    CHECK(O->CreateTensorWithDataAsOrtValue(g_mem, in, (size_t)3 * NET * NET * sizeof(f32), shape, 4, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &iv));
    CHECK(O->Run(g_net, NULL, &in_name, (const OrtValue *const *)&iv, 1, &out_name, 1, &ov));
    f32 *m = NULL;
    CHECK(O->GetTensorMutableData(ov, (void **)&m));
    f32 lo = m[0], hi = m[0];
    for (int i = 1; i < NET * NET; i++) { if (m[i] < lo) lo = m[i]; if (m[i] > hi) hi = m[i]; }
    f32 span = UW_MAX(hi - lo, 1e-6f);
    for (int i = 0; i < NET * NET; i++) m[i] = (m[i] - lo) / span;
    size_t gone = 0;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            f32 a = sample_bilinear(m, NET, NET, (x + 0.5f) * NET / w - 0.5f, (y + 0.5f) * NET / h - 0.5f);
            a = uw_saturate((a - 0.12f) / 0.72f);                /* firm up the soft, low-resolution mask */
            a = a * a * (3 - 2 * a);
            u8 *p = px + ((size_t)y * w + x) * 4;
            p[3] = (u8)(p[3] * a);
            if (p[3] < 8) gone++;
        }
    *removed = (f32)gone / ((f32)w * h);
    ok = true;
fail:
    if (!ok && err) snprintf(err, errn, "%s", g_err);
    if (iv) O->ReleaseValue(iv);
    if (ov) O->ReleaseValue(ov);
    uw_free(in);
    uw_mutex_unlock(&g_lock);
    return ok;
}

bool cutout_run(u8 *rgba, int w, int h, CutoutMethod method, f32 tolerance, CutoutInfo *info, char *err, size_t errn) {
    CutoutInfo ci;
    memset(&ci, 0, sizeof ci);
    if (!rgba || w < 4 || h < 4) { if (err) snprintf(err, errn, "图片太小"); return false; }
    f32 tol = tolerance > 0.001f ? UW_CLAMP(tolerance, 0.01f, 0.6f) : 0.12f;
    f32 bg[3], transparent = 0;
    ci.border_uniform = border_color(rgba, w, h, tol, bg, &transparent);
    for (int k = 0; k < 3; k++) ci.bg[k] = (u8)bg[k];
    if (transparent > 0.6f && method != CUTOUT_AI) {
        if (err) snprintf(err, errn, "这张图片的背景已经是透明的");
        return false;
    }
    bool use_ai = method == CUTOUT_AI;
    if (method == CUTOUT_AUTO && ci.border_uniform < 0.85f) {
        char why[200];
        if (cutout_ai_available(why, sizeof why)) use_ai = true;
        else {
            if (err) snprintf(err, errn, "这张图片的背景不是单一颜色，需要 AI 抠图：%s", why);
            return false;
        }
    }
    if (use_ai) {
        if (!cutout_ai(rgba, w, h, &ci.removed, err, errn)) return false;
        ci.used = CUTOUT_AI;
    } else {
        ci.removed = cutout_color(rgba, w, h, tol, bg);
        ci.used = CUTOUT_COLOR;
        if (ci.removed < 0.02f) { if (err) snprintf(err, errn, "没有找到可以去掉的纯色背景（边缘颜色 #%02X%02X%02X）；可以调大容差，或改用 AI 抠图", ci.bg[0], ci.bg[1], ci.bg[2]); return false; }
    }
    if (ci.removed > 0.985f) { if (err) snprintf(err, errn, "整张图片几乎都被当成了背景，没有修改；请调小容差或换一种方式"); return false; }
    if (info) *info = ci;
    return true;
}
