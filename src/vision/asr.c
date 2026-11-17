#include "asr.h"
#include "components.h"
#include "../base/thread.h"
#include "sherpa-onnx/c-api/c-api.h"       /* types only: the DLL is loaded by components.c after a SHA-256 check */
#include "yyjson.h"
#include <math.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

typedef const SherpaOnnxOfflineRecognizer *(*FnCreateRec)(const SherpaOnnxOfflineRecognizerConfig *);
typedef void (*FnDestroyRec)(const SherpaOnnxOfflineRecognizer *);
typedef const SherpaOnnxOfflineStream *(*FnCreateStream)(const SherpaOnnxOfflineRecognizer *);
typedef void (*FnDestroyStream)(const SherpaOnnxOfflineStream *);
typedef void (*FnAccept)(const SherpaOnnxOfflineStream *, int32_t, const float *, int32_t);
typedef void (*FnDecode)(const SherpaOnnxOfflineRecognizer *, const SherpaOnnxOfflineStream *);
typedef const SherpaOnnxOfflineRecognizerResult *(*FnGetResult)(const SherpaOnnxOfflineStream *);
typedef void (*FnDestroyResult)(const SherpaOnnxOfflineRecognizerResult *);
typedef const SherpaOnnxVoiceActivityDetector *(*FnCreateVad)(const SherpaOnnxVadModelConfig *, float);
typedef void (*FnDestroyVad)(const SherpaOnnxVoiceActivityDetector *);
typedef void (*FnVadAccept)(const SherpaOnnxVoiceActivityDetector *, const float *, int32_t);
typedef int32_t (*FnVadEmpty)(const SherpaOnnxVoiceActivityDetector *);
typedef const SherpaOnnxSpeechSegment *(*FnVadFront)(const SherpaOnnxVoiceActivityDetector *);
typedef void (*FnVadPop)(const SherpaOnnxVoiceActivityDetector *);
typedef void (*FnDestroySeg)(const SherpaOnnxSpeechSegment *);
typedef void (*FnVadFlush)(const SherpaOnnxVoiceActivityDetector *);

static struct {
    FnCreateRec create_rec; FnDestroyRec destroy_rec; FnCreateStream create_stream; FnDestroyStream destroy_stream;
    FnAccept accept; FnDecode decode; FnGetResult get_result; FnDestroyResult destroy_result;
    FnCreateVad create_vad; FnDestroyVad destroy_vad; FnVadAccept vad_accept; FnVadEmpty vad_empty; FnVadFront vad_front;
    FnVadPop vad_pop; FnDestroySeg destroy_seg; FnVadFlush vad_flush;
} S;

static UwMutex g_lock;
static bool g_tried, g_ok;
static char g_err[256];

static bool bind_locked(void) {
    if (g_tried) return g_ok;
    g_tried = true;
    void *ort = NULL, *sh = NULL;
    if (!comp_load_runtime(&ort, &sh, g_err, sizeof g_err)) return false;
    HMODULE m = (HMODULE)sh;
#define BIND(field, name) do { FARPROC fp_ = GetProcAddress(m, name); \
        if (!fp_) { snprintf(g_err, sizeof g_err, "sherpa-onnx 运行环境缺少 %s", name); return false; } \
        memcpy(&S.field, &fp_, sizeof fp_); } while (0)
    BIND(create_rec, "SherpaOnnxCreateOfflineRecognizer");
    BIND(destroy_rec, "SherpaOnnxDestroyOfflineRecognizer");
    BIND(create_stream, "SherpaOnnxCreateOfflineStream");
    BIND(destroy_stream, "SherpaOnnxDestroyOfflineStream");
    BIND(accept, "SherpaOnnxAcceptWaveformOffline");
    BIND(decode, "SherpaOnnxDecodeOfflineStream");
    BIND(get_result, "SherpaOnnxGetOfflineStreamResult");
    BIND(destroy_result, "SherpaOnnxDestroyOfflineRecognizerResult");
    BIND(create_vad, "SherpaOnnxCreateVoiceActivityDetector");
    BIND(destroy_vad, "SherpaOnnxDestroyVoiceActivityDetector");
    BIND(vad_accept, "SherpaOnnxVoiceActivityDetectorAcceptWaveform");
    BIND(vad_empty, "SherpaOnnxVoiceActivityDetectorEmpty");
    BIND(vad_front, "SherpaOnnxVoiceActivityDetectorFront");
    BIND(vad_pop, "SherpaOnnxVoiceActivityDetectorPop");
    BIND(destroy_seg, "SherpaOnnxDestroySpeechSegment");
    BIND(vad_flush, "SherpaOnnxVoiceActivityDetectorFlush");
#undef BIND
    g_ok = true;
    return true;
}

bool asr_available(char *why, size_t n) {
    if (!comp_ready(COMP_ASR)) { if (why) snprintf(why, n, "语音识别组件未安装（设置 › 本地 AI 组件）"); return false; }
    uw_mutex_lock(&g_lock);
    bool ok = bind_locked();
    if (!ok && why) snprintf(why, n, "%s", g_err);
    uw_mutex_unlock(&g_lock);
    return ok;
}

/* sherpa-onnx opens files with the C runtime's narrow-string functions, which read the path in the ANSI code page (not
   UTF-8). A path that code page cannot express (user names in another script) goes in as its 8.3 short name. */
static bool crt_path(CompId c, const char *file, char *out, size_t n, char *err, size_t errn) {
    char utf8[1024];
    if (!comp_file(c, file, utf8, sizeof utf8)) { snprintf(err, errn, "缺少语音识别文件 %s", file); return false; }
    if (GetACP() == CP_UTF8) { snprintf(out, n, "%s", utf8); return true; }
    wchar_t *w = uw_utf8_to_wide(utf8);
    BOOL lossy = FALSE;
    int k = WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, w, -1, out, (int)n, NULL, &lossy);
    if (k <= 0 || lossy) {
        wchar_t sw[1024];
        DWORD sl = GetShortPathNameW(w, sw, 1024);
        lossy = FALSE;
        k = sl > 0 && sl < 1024 ? WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, sw, -1, out, (int)n, NULL, &lossy) : 0;
    }
    uw_free(w);
    if (k <= 0 || lossy) { snprintf(err, errn, "语音识别模型所在的文件夹名称无法被识别引擎读取：%s", utf8); return false; }
    return true;
}

/* "<|zh|>" -> "zh" */
static void tag(const char *s, char *out, size_t n) {
    size_t k = 0;
    for (; s && *s && k + 1 < n; s++) {
        if (*s == '<' || *s == '|' || *s == '>') continue;
        out[k++] = (char)(*s >= 'A' && *s <= 'Z' ? *s + 32 : *s);
    }
    out[k] = 0;
}

/* how much is said: CJK characters + Latin words / numbers (punctuation and spaces do not count). Lines under 3 are
   noise the recogniser makes out of music and breaths ("The.", "嗯。") */
static int words_in(const char *s) {
    int n = 0;
    bool in_word = false;
    for (const u8 *p = (const u8 *)s; *p; p++) {
        bool alnum = (*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z');
        if (alnum && !in_word) n++;
        in_word = alnum || (in_word && *p == '\'');
        if (*p >= 0xE0 && *p < 0xF0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
            u32 cp = ((u32)(*p & 0x0F) << 12) | ((u32)(p[1] & 0x3F) << 6) | (u32)(p[2] & 0x3F);
            /* kana, CJK ideographs, hangul - not the CJK / full-width punctuation around them */
            if ((cp >= 0x3040 && cp <= 0x30FF) || (cp >= 0x3400 && cp <= 0x9FFF) || (cp >= 0xAC00 && cp <= 0xD7AF) || (cp >= 0xF900 && cp <= 0xFAFF)) n++;
            p += 2;
        }
    }
    return n;
}

static int utf8_len(const char *s) { int n = 0; for (; *s; s++) n += ((u8)*s & 0xC0) != 0x80; return n; }

static void finish(AsrResult *r) {
    static const char *langs[] = { "zh", "en", "ja", "ko", "yue" };
    f64 dur[5] = { 0 };
    r->speech_seconds = 0;
    r->nchars = 0;
    r->n_bgm = r->n_applause = r->n_laughter = 0;
    for (size_t i = 0; i < uw_vec_len(r->segs); i++) {
        AsrSeg *s = &r->segs[i];
        r->speech_seconds += s->t1 - s->t0;
        r->nchars += utf8_len(s->text);
        for (int k = 0; k < 5; k++) if (!strcmp(s->lang, langs[k])) dur[k] += s->t1 - s->t0;
        if (!strcmp(s->event, "bgm")) r->n_bgm++;
        else if (!strcmp(s->event, "applause")) r->n_applause++;
        else if (!strcmp(s->event, "laughter")) r->n_laughter++;
    }
    int best = -1;
    for (int k = 0; k < 5; k++) if (dur[k] > 0 && (best < 0 || dur[k] > dur[best])) best = k;
    snprintf(r->language, sizeof r->language, "%s", best >= 0 ? langs[best] : "");
}

AsrResult *asr_run(const f32 *pcm, size_t n, AsrProgress cb, void *user, volatile long *cancel, char *err, size_t errn) {
    char why[256];
    if (!asr_available(why, sizeof why)) { snprintf(err, errn, "%s", why); return NULL; }
    if (!pcm || n < ASR_RATE / 2) { snprintf(err, errn, "没有可识别的声音"); return NULL; }
    char model[1024], tokens[1024], vadp[1024];
    if (!crt_path(COMP_ASR, "model.int8.onnx", model, sizeof model, err, errn) || !crt_path(COMP_ASR, "tokens.txt", tokens, sizeof tokens, err, errn) ||
        !crt_path(COMP_ASR, "silero_vad.onnx", vadp, sizeof vadp, err, errn)) return NULL;
    uw_mutex_lock(&g_lock);
    f64 t_start = uw_time_now();
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    int threads = (int)UW_CLAMP(si.dwNumberOfProcessors / 2, 2, 6);
    const SherpaOnnxOfflineRecognizer *rec = NULL;
    const SherpaOnnxVoiceActivityDetector *vad = NULL;
    AsrResult *r = NULL;

    SherpaOnnxOfflineRecognizerConfig rc;
    memset(&rc, 0, sizeof rc);
    rc.feat_config.sample_rate = ASR_RATE;
    rc.feat_config.feature_dim = 80;
    rc.model_config.sense_voice.model = model;
    rc.model_config.sense_voice.language = "auto";
    rc.model_config.sense_voice.use_itn = 1;            /* punctuation, numbers as digits */
    rc.model_config.tokens = tokens;
    rc.model_config.num_threads = threads;
    rc.model_config.provider = "cpu";
    rc.decoding_method = "greedy_search";
    rec = S.create_rec(&rc);
    if (!rec) { snprintf(err, errn, "语音识别模型无法载入（可在 设置 › 本地 AI 组件 里校验或重新下载）"); goto done; }

    SherpaOnnxVadModelConfig vc;
    memset(&vc, 0, sizeof vc);
    vc.silero_vad.model = vadp;
    vc.silero_vad.threshold = 0.5f;
    vc.silero_vad.min_silence_duration = 0.4f;
    vc.silero_vad.min_speech_duration = 0.25f;
    vc.silero_vad.window_size = 512;
    vc.silero_vad.max_speech_duration = 18.0f;          /* long talk is cut into lines the prompt can quote */
    vc.sample_rate = ASR_RATE;
    vc.num_threads = 1;
    vc.provider = "cpu";
    vad = S.create_vad(&vc, 40.0f);
    if (!vad) { snprintf(err, errn, "语音检测模型无法载入（可在 设置 › 本地 AI 组件 里校验或重新下载）"); goto done; }

    r = UW_NEW(AsrResult);
    r->audio_seconds = (f64)n / ASR_RATE;
    const int WIN = 512;
    bool flushed = false;
    for (size_t pos = 0; !flushed;) {
        if (cancel && *cancel) { snprintf(err, errn, "已取消"); asr_free(r); r = NULL; goto done; }
        if (pos + WIN <= n) { S.vad_accept(vad, pcm + pos, WIN); pos += WIN; }
        else { S.vad_flush(vad); flushed = true; }
        while (!S.vad_empty(vad)) {
            const SherpaOnnxSpeechSegment *sg = S.vad_front(vad);
            if (sg && sg->n > ASR_RATE / 5) {
                const SherpaOnnxOfflineStream *st = S.create_stream(rec);
                S.accept(st, ASR_RATE, sg->samples, sg->n);
                S.decode(rec, st);
                const SherpaOnnxOfflineRecognizerResult *res = S.get_result(st);
                if (res && res->text && words_in(res->text) >= 3) {
                    AsrSeg s;
                    memset(&s, 0, sizeof s);
                    s.t0 = (f64)sg->start / ASR_RATE;
                    s.t1 = s.t0 + (f64)sg->n / ASR_RATE;
                    const char *tx = res->text;
                    while (*tx == ' ') tx++;
                    s.text = uw_strdup(tx);
                    tag(res->lang, s.lang, sizeof s.lang);
                    tag(res->emotion, s.emotion, sizeof s.emotion);
                    tag(res->event, s.event, sizeof s.event);
                    uw_vec_push(r->segs, s);
                }
                if (res) S.destroy_result(res);
                S.destroy_stream(st);
            }
            if (sg) S.destroy_seg(sg);
            S.vad_pop(vad);
            if (cancel && *cancel) break;
        }
        if (cb && (pos / WIN) % 64 == 0) cb(user, (f32)((f64)pos / (f64)n));
    }
    if (cancel && *cancel) { snprintf(err, errn, "已取消"); asr_free(r); r = NULL; goto done; }
    finish(r);
    /* a few words "in another language" inside a talk are the recogniser guessing at noise */
    if (r->language[0]) {
        size_t k = 0;
        for (size_t i = 0; i < uw_vec_len(r->segs); i++) {
            AsrSeg *s = &r->segs[i];
            if (s->lang[0] && strcmp(s->lang, r->language) && words_in(s->text) < 6) { uw_free(s->text); continue; }
            r->segs[k++] = *s;
        }
        if (k != uw_vec_len(r->segs)) { uw_vec_hdr(r->segs)->len = k; finish(r); }
    }
    r->seconds = uw_time_now() - t_start;
    UW_LOGI("asr: %.1fs of audio -> %d lines, %.1fs of speech, %d chars, language %s, %.1fs (%d threads)", r->audio_seconds, (int)uw_vec_len(r->segs),
            r->speech_seconds, r->nchars, r->language[0] ? r->language : "-", r->seconds, threads);
done:
    if (vad) S.destroy_vad(vad);
    if (rec) S.destroy_rec(rec);
    uw_mutex_unlock(&g_lock);
    return r;
}

void asr_free(AsrResult *r) {
    if (!r) return;
    for (size_t i = 0; i < uw_vec_len(r->segs); i++) uw_free(r->segs[i].text);
    uw_vec_free(r->segs);
    uw_free(r);
}

char *asr_to_json(const AsrResult *r) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_obj_add_int(d, o, "version", 1);
    yyjson_mut_obj_add_strcpy(d, o, "engine", "SenseVoice-Small int8 + silero VAD (sherpa-onnx)");
    yyjson_mut_obj_add_real(d, o, "audio_seconds", r->audio_seconds);
    yyjson_mut_obj_add_real(d, o, "seconds", r->seconds);
    yyjson_mut_val *a = yyjson_mut_arr(d);
    for (size_t i = 0; i < uw_vec_len(r->segs); i++) {
        const AsrSeg *s = &r->segs[i];
        yyjson_mut_val *e = yyjson_mut_obj(d);
        yyjson_mut_obj_add_real(d, e, "t0", round(s->t0 * 100) / 100);
        yyjson_mut_obj_add_real(d, e, "t1", round(s->t1 * 100) / 100);
        yyjson_mut_obj_add_strcpy(d, e, "text", s->text);
        yyjson_mut_obj_add_strcpy(d, e, "lang", s->lang);
        yyjson_mut_obj_add_strcpy(d, e, "emotion", s->emotion);
        yyjson_mut_obj_add_strcpy(d, e, "event", s->event);
        yyjson_mut_arr_append(a, e);
    }
    yyjson_mut_obj_add_val(d, o, "segments", a);
    char *js = yyjson_mut_write(d, YYJSON_WRITE_PRETTY_TWO_SPACES, NULL);
    char *out = uw_strdup(js ? js : "{}");
    free(js);
    yyjson_mut_doc_free(d);
    return out;
}

AsrResult *asr_from_json(const char *json, size_t n) {
    yyjson_doc *d = yyjson_read(json, n, 0);
    yyjson_val *o = d ? yyjson_doc_get_root(d) : NULL;
    yyjson_val *a = yyjson_obj_get(o, "segments");
    if (!yyjson_is_arr(a) || yyjson_get_int(yyjson_obj_get(o, "version")) != 1) { if (d) yyjson_doc_free(d); return NULL; }
    AsrResult *r = UW_NEW(AsrResult);
    r->audio_seconds = yyjson_get_num(yyjson_obj_get(o, "audio_seconds"));
    r->seconds = yyjson_get_num(yyjson_obj_get(o, "seconds"));
    size_t i, m;
    yyjson_val *e;
    yyjson_arr_foreach(a, i, m, e) {
        const char *tx = yyjson_get_str(yyjson_obj_get(e, "text"));
        if (!tx || !tx[0]) continue;
        AsrSeg s;
        memset(&s, 0, sizeof s);
        s.t0 = yyjson_get_num(yyjson_obj_get(e, "t0"));
        s.t1 = yyjson_get_num(yyjson_obj_get(e, "t1"));
        s.text = uw_strdup(tx);
        const char *v;
        if ((v = yyjson_get_str(yyjson_obj_get(e, "lang"))) != NULL) snprintf(s.lang, sizeof s.lang, "%s", v);
        if ((v = yyjson_get_str(yyjson_obj_get(e, "emotion"))) != NULL) snprintf(s.emotion, sizeof s.emotion, "%s", v);
        if ((v = yyjson_get_str(yyjson_obj_get(e, "event"))) != NULL) snprintf(s.event, sizeof s.event, "%s", v);
        uw_vec_push(r->segs, s);
    }
    yyjson_doc_free(d);
    finish(r);
    return r;
}

char *asr_prompt_text(const AsrResult *r, int max_chars) {
    UwStr u = { 0 };
    int ns = r ? (int)uw_vec_len(r->segs) : 0;
    if (!ns) return uw_strdup("");
    /* too long: keep both ends whole and thin the middle evenly, so every part of the film still has lines */
    int total = 0;
    for (int i = 0; i < ns; i++) total += utf8_len(r->segs[i].text) + 8;
    int keep_ends = UW_MIN(4, ns / 2);
    f64 stride = 1;
    if (total > max_chars && ns > keep_ends * 2) stride = UW_MAX(1.0, (f64)total / UW_MAX(1, max_chars));
    f64 next = keep_ends;
    int skipped = 0;
    for (int i = 0; i < ns; i++) {
        bool end = i < keep_ends || i >= ns - keep_ends;
        if (!end) {
            if (i + 1e-9 < next) { skipped++; continue; }
            next += stride;
        }
        const AsrSeg *s = &r->segs[i];
        int sec = (int)s->t0;
        uw_str_appendf(&u, "[%d:%02d] %s\n", sec / 60, sec % 60, s->text);
    }
    if (skipped) uw_str_appendf(&u, "（讲稿较长，中间均匀略去了 %d 句）\n", skipped);
    return u.ptr ? u.ptr : uw_strdup("");
}
