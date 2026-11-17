#include "components.h"
#include "../ai/http.h"
#include "../base/thread.h"
#include "bzlib.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>
#include <stdio.h>

/* ---- the pinned component list -------------------------------------------------------------------------------- */
typedef struct CompFile {
    const char *name;
    i64         size;
    const char *sha256;
    const char *urls[3];        /* plain downloads, tried in order */
    bool        in_archive;     /* also inside the component's .tar.bz2 package (matched by file name) */
} CompFile;

typedef struct CompDef {
    const char *id, *title, *desc, *license, *license_url, *source;
    CompFile    files[4];
    int         nfiles;
    const char *archive_url;    /* official package (fallback) */
    i64         archive_size;
    const char *archive_sha256;
    bool        ships_with_app;
} CompDef;

#define HF_SV "csukuangfj/sherpa-onnx-sense-voice-zh-en-ja-ko-yue-2024-07-17/resolve/main/"
#define MS_OCR "https://www.modelscope.cn/models/RapidAI/RapidOCR/resolve/v3.10.0/onnx/PP-OCRv5/"

static const CompDef k_comps[COMP_COUNT] = {
    [COMP_RUNTIME] = {
        "runtime", "运行环境（ONNX Runtime + sherpa-onnx）",
        "语音识别和文字识别共用的本地推理引擎。随软件打包；缺失或损坏时可以在这里重新下载。",
        "ONNX Runtime：MIT；sherpa-onnx：Apache-2.0", "https://github.com/k2-fsa/sherpa-onnx/blob/master/LICENSE",
        "GitHub k2-fsa/sherpa-onnx v2.0.1（Windows x64）",
        { { "onnxruntime.dll", 17799168, "7f66f939a881baf4f46a2216496798edf4a1429878b646d12674aa62f27d8a25", { NULL }, true },
          { "onnxruntime_providers_shared.dll", 104960, "551d0e1fe4c227d8542314ba718d52f4379e0c7bfe729a37c59833a884e27b4d", { NULL }, true },
          { "sherpa-onnx-c-api.dll", 3667968, "ee2af9f49b8fc5dae135ad20c0b955cbab90d17b79cc1ad0db91e03b24962f68", { NULL }, true } }, 3,
        "https://github.com/k2-fsa/sherpa-onnx/releases/download/v2.0.1/sherpa-onnx-v2.0.1-win-x64-shared-MT-Release-no-tts.tar.bz2",
        25567228, "a644dfe2f7944afec9a356d2557c0452380f20ffcf2f8c704653cfce37558596", true },
    [COMP_ASR] = {
        "asr", "语音识别（SenseVoice）",
        "在本机把视频里的讲话转成文字（中 / 英 / 粤 / 日 / 韩，带标点），声音不会离开电脑。AI 看视频时会同时参考讲稿。",
        "SenseVoiceSmall：FunASR 模型许可 1.1（须注明出处：FunAudioLLM / 阿里巴巴通义实验室）；silero VAD：MIT",
        "https://github.com/modelscope/FunASR/blob/main/MODEL_LICENSE",
        "hf-mirror / Hugging Face（csukuangfj）、GitHub k2-fsa/sherpa-onnx",
        { { "model.int8.onnx", 239233841, "c71f0ce00bec95b07744e116345e33d8cbbe08cef896382cf907bf4b51a2cd51",
            { "https://hf-mirror.com/" HF_SV "model.int8.onnx", "https://huggingface.co/" HF_SV "model.int8.onnx", NULL }, true },
          { "tokens.txt", 315894, "f449eb28dc567533d7fa59be34e2abca8784f771850c78a47fb731a31429a1dc",
            { "https://hf-mirror.com/" HF_SV "tokens.txt", "https://huggingface.co/" HF_SV "tokens.txt", NULL }, true },
          { "silero_vad.onnx", 643854, "9e2449e1087496d8d4caba907f23e0bd3f78d91fa552479bb9c23ac09cbb1fd6",
            { "https://github.com/k2-fsa/sherpa-onnx/releases/download/asr-models/silero_vad.onnx",
              "https://hf-mirror.com/csukuangfj/vad/resolve/main/silero_vad.onnx", NULL }, false } }, 3,
        "https://github.com/k2-fsa/sherpa-onnx/releases/download/asr-models/sherpa-onnx-sense-voice-zh-en-ja-ko-yue-int8-2024-07-17.tar.bz2",
        163002883, "7d1efa2138a65b0b488df37f8b89e3d91a60676e416f515b952358d83dfd347e", false },
    [COMP_OCR] = {
        "ocr", "文字识别（PP-OCRv5）",
        "在本机找出画面里的文字和位置，帮助 AI 把小字看清楚（中英文）。",
        "PaddleOCR PP-OCRv5 模型：Apache-2.0", "https://github.com/PaddlePaddle/PaddleOCR/blob/main/LICENSE",
        "ModelScope RapidAI/RapidOCR v3.10.0",
        { { "ch_PP-OCRv5_det_mobile.onnx", 4819576, "4d97c44a20d30a81aad087d6a396b08f786c4635742afc391f6621f5c6ae78ae",
            { MS_OCR "det/ch_PP-OCRv5_det_mobile.onnx", NULL }, false },
          { "ch_PP-OCRv5_rec_mobile.onnx", 16631306, "5825fc7ebf84ae7a412be049820b4d86d77620f204a041697b0494669b1742c5",
            { MS_OCR "rec/ch_PP-OCRv5_rec_mobile.onnx", NULL }, false } }, 2,
        NULL, 0, NULL, false },
    [COMP_MATTING] = {
        "matting", "AI 抠图（U²-Net）",
        "一键去除图片背景：照片、人物、复杂背景也能抠。在本机运行，图片不会离开电脑。随软件打包；缺失时可以在这里下载。",
        "U²-Net (u2netp) 模型：Apache-2.0", "https://github.com/xuebinqin/U-2-Net/blob/master/LICENSE",
        "GitHub danielgatis/rembg（官方发布的 u2netp.onnx）",
        { { "u2netp.onnx", 4574861, "309c8469258dda742793dce0ebea8e6dd393174f89934733ecc8b14c76f4ddd8",
            { "https://github.com/danielgatis/rembg/releases/download/v0.0.0/u2netp.onnx", NULL }, false } }, 1,
        NULL, 0, NULL, true },
};

/* ---- paths ------------------------------------------------------------------------------------------------------ */
char *comp_dir(CompId c) {
    const char *env = getenv("UW_COMPONENTS_DIR");          /* tests: an isolated (empty) component folder */
    char *base = env && *env ? uw_strdup(env) : uw_localappdata_dir();
    char *a = env && *env ? uw_strdup(env) : uw_path_join(base, "components");
    char *d = uw_path_join(a, k_comps[c].id);
    uw_mkdirs(d);
    uw_free(base);
    uw_free(a);
    return d;
}

static bool exists_size(const char *path, i64 size) { return uw_file_size(path) == size; }

/* where = 0 component folder, 1 next to the program */
static char *file_path(CompId c, int where, const char *name) {
    char *dir = where == 0 ? comp_dir(c) : uw_exe_dir();
    char *p = uw_path_join(dir, name);
    uw_free(dir);
    return p;
}

bool comp_file(CompId c, const char *name, char *out, size_t n) {
    i64 size = -1;
    for (int i = 0; i < k_comps[c].nfiles; i++) if (!strcmp(k_comps[c].files[i].name, name)) size = k_comps[c].files[i].size;
    for (int where = 0; where < (k_comps[c].ships_with_app ? 2 : 1); where++) {
        char *p = file_path(c, where, name);
        bool ok = size < 0 ? uw_file_exists(p) : exists_size(p, size);
        if (ok) snprintf(out, n, "%s", p);
        uw_free(p);
        if (ok) return true;
    }
    return false;
}

CompStatus comp_status(CompId c) {
    int have = 0;
    char buf[1024];
    for (int i = 0; i < k_comps[c].nfiles; i++) have += comp_file(c, k_comps[c].files[i].name, buf, sizeof buf);
    return have == k_comps[c].nfiles ? COMP_READY : have ? COMP_PARTIAL : COMP_MISSING;
}
bool comp_ready(CompId c) { return comp_status(c) == COMP_READY; }

/* ---- SHA-256 ---------------------------------------------------------------------------------------------------- */
bool comp_sha256_file(const char *path, char hex[65]) {
    hex[0] = 0;
    wchar_t *w = uw_utf8_to_wide(path);
    FILE *f = _wfopen(w, L"rb");
    uw_free(w);
    if (!f) return false;
    BCRYPT_ALG_HANDLE alg = NULL;
    BCRYPT_HASH_HANDLE h = NULL;
    bool ok = BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0) == 0 && BCryptCreateHash(alg, &h, NULL, 0, NULL, 0, 0) == 0;
    u8 *buf = (u8 *)uw_alloc(1 << 20);
    size_t got;
    while (ok && (got = fread(buf, 1, 1 << 20, f)) > 0) ok = BCryptHashData(h, buf, (ULONG)got, 0) == 0;
    u8 dig[32];
    if (ok) ok = BCryptFinishHash(h, dig, 32, 0) == 0;
    if (ok) for (int i = 0; i < 32; i++) snprintf(hex + i * 2, 3, "%02x", dig[i]);
    if (h) BCryptDestroyHash(h);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    uw_free(buf);
    fclose(f);
    return ok;
}

/* ---- jobs ------------------------------------------------------------------------------------------------------- */
typedef enum { JOB_INSTALL, JOB_IMPORT, JOB_VERIFY } JobType;
typedef struct Job {
    UwThread *th;
    JobType type;
    volatile long cancel;
    HttpCancel hc;
    volatile i64 done_bytes, total_bytes;
    UwMutex lock;
    char message[160];
    char import_path[1024];
    char missing[256];          /* import: files the source did not contain */
    bool verbose;
    volatile i32 running;
    bool ok;
} Job;

static Job g_jobs[COMP_COUNT];
static char g_result[COMP_COUNT][160];
static bool g_result_ok[COMP_COUNT];

static void job_msg(Job *j, const char *fmt, ...) {
    char buf[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    uw_mutex_lock(&j->lock);
    snprintf(j->message, sizeof j->message, "%s", buf);
    uw_mutex_unlock(&j->lock);
    if (j->verbose) { printf("  %s\n", buf); fflush(stdout); }
}

/* ---- download ---------------------------------------------------------------------------------------------------- */
typedef struct DlCtx { FILE *f; Job *j; bool write_error; } DlCtx;
static void dl_data(void *user, const char *data, size_t n) {
    DlCtx *d = (DlCtx *)user;
    if (fwrite(data, 1, n, d->f) != n) d->write_error = true;
    uw_atomic_add64(&d->j->done_bytes, (i64)n);
    if (d->j->cancel) http_cancel(&d->j->hc);
}

static FILE *wopen(const char *path, const wchar_t *mode) {
    wchar_t *w = uw_utf8_to_wide(path);
    FILE *f = _wfopen(w, mode);
    uw_free(w);
    return f;
}

static bool replace_file(const char *from, const char *to) {
    wchar_t *a = uw_utf8_to_wide(from), *b = uw_utf8_to_wide(to);
    bool ok = MoveFileExW(a, b, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
    uw_free(a);
    uw_free(b);
    return ok;
}

static void delete_file(const char *p) { wchar_t *w = uw_utf8_to_wide(p); DeleteFileW(w); uw_free(w); }

/* resumable download of one URL into `part`; true when the file has exactly `size` bytes */
static bool download(Job *j, const char *url, const char *part, i64 size) {
    for (int attempt = 0; attempt < 2; attempt++) {
        i64 have = uw_file_size(part);
        if (have > size || have < 0) { delete_file(part); have = 0; }
        if (have == size) return true;
        FILE *f = wopen(part, have > 0 ? L"ab" : L"wb");
        if (!f) return false;
        char headers[96] = "";
        if (have > 0) snprintf(headers, sizeof headers, "Range: bytes=%lld-\r\n", (long long)have);
        DlCtx d = { f, j, false };
        HttpReq r;
        memset(&r, 0, sizeof r);
        r.url = url;
        r.method = "GET";
        r.headers = headers;
        r.timeout_ms = 60000;
        r.on_data = dl_data;
        r.user = &d;
        r.cancel = &j->hc;
        HttpResult res;
        memset(&res, 0, sizeof res);
        uw_atomic_add64(&j->done_bytes, have);
        http_request(&r, &res);
        fclose(f);
        if (j->cancel) return false;
        i64 now = uw_file_size(part);
        if (now == size) return true;
        if (res.status == 200 && have > 0) { delete_file(part); continue; }   /* the server ignored the range: start over */
        UW_LOGW("components: %s -> HTTP %d, %lld/%lld bytes %s", url, res.status, (long long)now, (long long)size, res.err);
        if (res.status >= 400 || res.status == 0 || d.write_error) return false;
    }
    return false;
}

/* ---- .tar.bz2 extraction (members matched by file name) ------------------------------------------------------- */
typedef struct Tar {
    u8   hdr[512];
    int  hn;
    i64  remain, pad;
    FILE *out;
    int  out_idx;
    char longname[1024];
    bool long_next, reading_long;
    int  ln;
    const char **names;
    char **dests;
    bool done[8];               /* each wanted name once (archives may hold the same file in two folders) */
    int  n, found;
} Tar;

static i64 octal(const u8 *p, int n) {
    i64 v = 0;
    for (int i = 0; i < n && p[i]; i++) if (p[i] >= '0' && p[i] <= '7') v = v * 8 + (p[i] - '0');
    return v;
}

static const char *base_of(const char *p) {
    const char *b = p;
    for (const char *s = p; *s; s++) if (*s == '/' || *s == '\\') b = s + 1;
    return b;
}

static void tar_header(Tar *t) {
    const u8 *h = t->hdr;
    bool empty = true;
    for (int i = 0; i < 512 && empty; i++) empty = h[i] == 0;
    if (empty) return;
    char name[1200];
    if (t->long_next) { snprintf(name, sizeof name, "%s", t->longname); t->long_next = false; }
    else if (!memcmp(h + 257, "ustar", 5) && h[345]) snprintf(name, sizeof name, "%.155s/%.100s", (const char *)h + 345, (const char *)h);
    else snprintf(name, sizeof name, "%.100s", (const char *)h);
    i64 size = octal(h + 124, 12);
    char type = (char)h[156];
    t->remain = size;
    t->pad = (512 - size % 512) % 512;
    t->out = NULL;
    t->reading_long = type == 'L';
    t->ln = 0;
    if (type == 'L') return;
    if (type != '0' && type != 0) return;
    const char *b = base_of(name);
    for (int i = 0; i < t->n; i++)
        if (!strcmp(b, t->names[i]) && t->dests[i] && !t->done[i]) {
            char *part = uw_fmt("%s.part", t->dests[i]);
            t->out = wopen(part, L"wb");
            uw_free(part);
            t->out_idx = i;
        }
}

static void tar_feed(Tar *t, const u8 *p, size_t n) {
    while (n > 0) {
        if (t->remain > 0) {
            size_t k = (size_t)UW_MIN((i64)n, t->remain);
            if (t->reading_long) {
                size_t c = UW_MIN(k, sizeof t->longname - 1 - (size_t)t->ln);
                memcpy(t->longname + t->ln, p, c);
                t->ln += (int)c;
                t->longname[t->ln] = 0;
            } else if (t->out) fwrite(p, 1, k, t->out);
            t->remain -= (i64)k;
            p += k;
            n -= k;
            if (t->remain == 0) {
                if (t->reading_long) { t->long_next = true; t->reading_long = false; }
                if (t->out) {
                    fclose(t->out);
                    t->out = NULL;
                    char *part = uw_fmt("%s.part", t->dests[t->out_idx]);
                    if (replace_file(part, t->dests[t->out_idx]) && !t->done[t->out_idx]) { t->done[t->out_idx] = true; t->found++; }
                    uw_free(part);
                }
            }
        } else if (t->pad > 0) {
            size_t k = (size_t)UW_MIN((i64)n, t->pad);
            t->pad -= (i64)k;
            p += k;
            n -= k;
        } else {
            size_t k = UW_MIN(n, (size_t)(512 - t->hn));
            memcpy(t->hdr + t->hn, p, k);
            t->hn += (int)k;
            p += k;
            n -= k;
            if (t->hn == 512) { t->hn = 0; tar_header(t); }
        }
    }
}

/* extracts the files named in names[i] (by file name) to dests[i]; returns how many were written */
static int extract_tar_bz2(Job *j, const char *archive, const char **names, char **dests, int n) {
    FILE *f = wopen(archive, L"rb");
    if (!f) return 0;
    i64 total = uw_file_size(archive);
    bz_stream bs;
    memset(&bs, 0, sizeof bs);
    if (BZ2_bzDecompressInit(&bs, 0, 0) != BZ_OK) { fclose(f); return 0; }
    Tar t;
    memset(&t, 0, sizeof t);
    t.names = names;
    t.dests = dests;
    t.n = n;
    const size_t IN_SZ = 1 << 18, OUT_SZ = 1 << 20;
    char *in = (char *)uw_alloc(IN_SZ), *out = (char *)uw_alloc(OUT_SZ);
    i64 read_total = 0;
    bool eof = false;
    while (t.found < n && !j->cancel) {
        if (bs.avail_in == 0 && !eof) {
            size_t got = fread(in, 1, IN_SZ, f);
            if (got == 0) eof = true;
            read_total += (i64)got;
            bs.next_in = in;
            bs.avail_in = (unsigned)got;
            if (total > 0) j->done_bytes = j->total_bytes ? (i64)((f64)read_total / total * j->total_bytes) : 0;
        }
        bs.next_out = out;
        bs.avail_out = (unsigned)OUT_SZ;
        int rc = BZ2_bzDecompress(&bs);        /* may still hold output after all input was read: keep calling */
        if (rc != BZ_OK && rc != BZ_STREAM_END) { UW_LOGW("components: bzip2 error %d in %s", rc, archive); break; }
        size_t produced = OUT_SZ - bs.avail_out;
        tar_feed(&t, (const u8 *)out, produced);
        if (rc == BZ_STREAM_END) {
            if (bs.avail_in == 0 && (eof || feof(f))) break;
            /* concatenated streams (parallel compressors): continue with the next one */
            char *rest = bs.next_in;
            unsigned left = bs.avail_in;
            BZ2_bzDecompressEnd(&bs);
            memset(&bs, 0, sizeof bs);
            if (BZ2_bzDecompressInit(&bs, 0, 0) != BZ_OK) break;
            bs.next_in = rest;
            bs.avail_in = left;
        } else if (eof && produced == 0 && bs.avail_in == 0) break;
    }
    if (t.out) fclose(t.out);
    BZ2_bzDecompressEnd(&bs);
    uw_free(in);
    uw_free(out);
    fclose(f);
    return t.found;
}

/* ---- install ------------------------------------------------------------------------------------------------------ */
static bool verify_file(Job *j, const CompFile *cf, const char *path) {
    char hex[65];
    job_msg(j, "校验 %s", cf->name);
    if (!comp_sha256_file(path, hex) || strcmp(hex, cf->sha256)) {
        UW_LOGW("components: %s checksum mismatch (%s)", path, hex);
        return false;
    }
    return true;
}

static bool install(Job *j, CompId c) {
    const CompDef *d = &k_comps[c];
    char *dir = comp_dir(c);
    bool need[4] = { 0 };
    i64 total = 0;
    char buf[1024];
    for (int i = 0; i < d->nfiles; i++) {
        need[i] = !comp_file(c, d->files[i].name, buf, sizeof buf);
        if (need[i]) total += d->files[i].size;
    }
    j->total_bytes = total;
    j->done_bytes = 0;
    bool ok = true;
    bool archive_needed = false;
    for (int i = 0; i < d->nfiles && !j->cancel; i++) {
        if (!need[i]) continue;
        const CompFile *cf = &d->files[i];
        char *dest = uw_path_join(dir, cf->name);
        char *part = uw_fmt("%s.part", dest);
        bool got = false;
        i64 base = j->done_bytes;
        for (int u = 0; u < 3 && cf->urls[u] && !got && !j->cancel; u++) {
            job_msg(j, "下载 %s（%.0f MB）", cf->name, cf->size / 1048576.0);
            j->done_bytes = base;
            if (download(j, cf->urls[u], part, cf->size) && verify_file(j, cf, part)) got = replace_file(part, dest);
            else if (!j->cancel) delete_file(part);
        }
        j->done_bytes = base + cf->size;
        if (!got) { if (cf->in_archive && d->archive_url) archive_needed = true; else ok = false; }
        else need[i] = false;
        uw_free(part);
        uw_free(dest);
    }
    if (archive_needed && !j->cancel) {
        /* the official package: download it, take the files out, check them */
        char *arc = uw_path_join(dir, "package.tar.bz2.part");
        job_msg(j, "下载官方压缩包（%.0f MB）", d->archive_size / 1048576.0);
        j->total_bytes = d->archive_size;
        j->done_bytes = 0;
        char hex[65];
        bool got = download(j, d->archive_url, arc, d->archive_size) && comp_sha256_file(arc, hex) && !strcmp(hex, d->archive_sha256);
        if (got) {
            const char *names[4];
            char *dests[4];
            int n = 0;
            for (int i = 0; i < d->nfiles; i++) if (need[i] && d->files[i].in_archive) { names[n] = d->files[i].name; dests[n] = uw_path_join(dir, d->files[i].name); n++; }
            job_msg(j, "解压");
            extract_tar_bz2(j, arc, names, dests, n);
            for (int k = 0; k < n; k++) uw_free(dests[k]);
            for (int i = 0; i < d->nfiles; i++) {
                if (!need[i] || !d->files[i].in_archive) continue;
                char *dest = uw_path_join(dir, d->files[i].name);
                if (!verify_file(j, &d->files[i], dest)) { delete_file(dest); ok = false; }
                uw_free(dest);
            }
        } else ok = false;
        delete_file(arc);
        uw_free(arc);
    }
    uw_free(dir);
    return ok && !j->cancel && comp_ready(c);
}

/* user-provided folder (searched two levels deep) or .tar.bz2 */
static bool find_in_folder(const char *dir, const char *name, int depth, char *out, size_t n) {
    char *p = uw_path_join(dir, name);
    bool ok = uw_file_exists(p);
    if (ok) snprintf(out, n, "%s", p);
    uw_free(p);
    if (ok || depth <= 0) return ok;
    char *pat = uw_path_join(dir, "*");
    wchar_t *w = uw_utf8_to_wide(pat);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(w, &fd);
    uw_free(w);
    uw_free(pat);
    if (h == INVALID_HANDLE_VALUE) return false;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == L'.') continue;
        char *sub8 = uw_wide_to_utf8(fd.cFileName);
        char *sub = uw_path_join(dir, sub8);
        ok = find_in_folder(sub, name, depth - 1, out, n);
        uw_free(sub);
        uw_free(sub8);
    } while (!ok && FindNextFileW(h, &fd));
    FindClose(h);
    return ok;
}

static bool import_from(Job *j, CompId c) {
    const CompDef *d = &k_comps[c];
    char *dir = comp_dir(c);
    bool ok = true;
    j->total_bytes = 0;
    for (int i = 0; i < d->nfiles; i++) j->total_bytes += d->files[i].size;
    if (uw_str_ends_with_ci(j->import_path, ".tar.bz2") || uw_str_ends_with_ci(j->import_path, ".tbz2")) {
        const char *names[4];
        char *dests[4];
        for (int i = 0; i < d->nfiles; i++) { names[i] = d->files[i].name; dests[i] = uw_path_join(dir, d->files[i].name); }
        job_msg(j, "解压 %s", uw_path_filename(j->import_path));
        extract_tar_bz2(j, j->import_path, names, dests, d->nfiles);
        for (int i = 0; i < d->nfiles; i++) uw_free(dests[i]);
    } else {
        for (int i = 0; i < d->nfiles && !j->cancel; i++) {
            char src[1024];
            if (!find_in_folder(j->import_path, d->files[i].name, 2, src, sizeof src)) continue;
            char *dest = uw_path_join(dir, d->files[i].name);
            job_msg(j, "复制 %s", d->files[i].name);
            wchar_t *a = uw_utf8_to_wide(src), *b = uw_utf8_to_wide(dest);
            CopyFileW(a, b, FALSE);
            uw_free(a);
            uw_free(b);
            uw_free(dest);
            j->done_bytes += d->files[i].size;
        }
    }
    /* every file must now be in the component folder and check out (a bundled copy next to the program does not count) */
    for (int i = 0; i < d->nfiles; i++) {
        char *dest = uw_path_join(dir, d->files[i].name);
        char *part = uw_fmt("%s.part", dest);
        delete_file(part);
        if (!uw_file_exists(dest)) {
            if (j->missing[0]) strncat(j->missing, "、", sizeof j->missing - strlen(j->missing) - 1);
            strncat(j->missing, d->files[i].name, sizeof j->missing - strlen(j->missing) - 1);
        } else if (!verify_file(j, &d->files[i], dest)) { delete_file(dest); ok = false; }
        uw_free(part);
        uw_free(dest);
    }
    uw_free(dir);
    return ok && !j->cancel;
}

static bool verify_all(Job *j, CompId c) {
    const CompDef *d = &k_comps[c];
    bool ok = true;
    for (int i = 0; i < d->nfiles; i++) {
        char path[1024];
        if (!comp_file(c, d->files[i].name, path, sizeof path)) { ok = false; continue; }
        if (!verify_file(j, &d->files[i], path)) ok = false;
    }
    return ok;
}

static int job_main(void *user) {
    Job *j = (Job *)user;
    CompId c = (CompId)(j - g_jobs);
    bool ok = j->type == JOB_INSTALL ? install(j, c) : j->type == JOB_IMPORT ? import_from(j, c) : verify_all(j, c);
    j->ok = ok;
    const char *what = j->type == JOB_VERIFY ? "校验" : j->type == JOB_IMPORT ? "导入" : "安装";
    if (j->type == JOB_IMPORT && ok && j->missing[0])
        snprintf(g_result[c], sizeof g_result[c], "已导入，还缺 %s（可以联网下载，或再导入包含它的文件夹）", j->missing);
    else
        snprintf(g_result[c], sizeof g_result[c], "%s%s", what,
                 j->cancel ? "已取消" : ok ? "完成" : j->type == JOB_VERIFY ? "发现问题：文件缺失或已被改动，可以重新下载"
                 : j->type == JOB_IMPORT ? "失败：没有找到可用的文件，或文件校验不通过" : "失败：请检查网络，或从文件夹 / 压缩包导入");
    g_result_ok[c] = ok;
    UW_LOGI("components: %s %s -> %s", k_comps[c].id, what, g_result[c]);
    uw_atomic_store32(&j->running, 0);
    return 0;
}

static bool start(CompId c, JobType t, const char *path, bool verbose) {
    Job *j = &g_jobs[c];
    if (uw_atomic_load32(&j->running)) return false;
    if (j->th) { uw_thread_join(j->th); j->th = NULL; }
    UwMutex keep = j->lock;
    memset(j, 0, sizeof *j);
    j->lock = keep;
    j->type = t;
    j->verbose = verbose;
    if (path) snprintf(j->import_path, sizeof j->import_path, "%s", path);
    g_result[c][0] = 0;
    uw_atomic_store32(&j->running, 1);
    j->th = uw_thread_start("uw-component", job_main, j);
    return true;
}

bool comp_install_start(CompId c) { return start(c, JOB_INSTALL, NULL, false); }
bool comp_import_start(CompId c, const char *path) { return start(c, JOB_IMPORT, path, false); }
bool comp_verify_start(CompId c) { return start(c, JOB_VERIFY, NULL, false); }
void comp_cancel(CompId c) { g_jobs[c].cancel = 1; http_cancel(&g_jobs[c].hc); }

static bool blocking(CompId c, JobType t, bool verbose, char *err, size_t n) {
    if (!start(c, t, NULL, verbose)) { snprintf(err, n, "正在进行中"); return false; }
    uw_thread_join(g_jobs[c].th);
    g_jobs[c].th = NULL;
    snprintf(err, n, "%s", g_result[c]);
    return g_jobs[c].ok;
}
bool comp_install_blocking(CompId c, bool verbose, char *err, size_t n) { return blocking(c, JOB_INSTALL, verbose, err, n); }
bool comp_verify_blocking(CompId c, char *err, size_t n) { return blocking(c, JOB_VERIFY, false, err, n); }

void comp_shutdown(void) {
    for (int c = 0; c < COMP_COUNT; c++) {
        if (uw_atomic_load32(&g_jobs[c].running)) comp_cancel((CompId)c);
        if (g_jobs[c].th) { uw_thread_join(g_jobs[c].th); g_jobs[c].th = NULL; }
    }
}

bool comp_delete(CompId c, char *err, size_t n) {
    if (uw_atomic_load32(&g_jobs[c].running)) { snprintf(err, n, "正在下载或校验，请稍后"); return false; }
    char *dir = comp_dir(c);
    int removed = 0;
    for (int i = 0; i < k_comps[c].nfiles; i++) {
        char *p = uw_path_join(dir, k_comps[c].files[i].name);
        char *part = uw_fmt("%s.part", p);
        wchar_t *w = uw_utf8_to_wide(p);
        if (DeleteFileW(w)) removed++;
        uw_free(w);
        delete_file(part);
        uw_free(part);
        uw_free(p);
    }
    wchar_t *wd = uw_utf8_to_wide(dir);
    RemoveDirectoryW(wd);
    uw_free(wd);
    uw_free(dir);
    snprintf(g_result[c], sizeof g_result[c], removed ? "已删除" : "没有可删除的文件");
    g_result_ok[c] = true;
    if (k_comps[c].ships_with_app && comp_ready(c)) snprintf(err, n, "随软件打包的文件仍在程序目录中");
    else err[0] = 0;
    return true;
}

void comp_view(CompId c, CompView *v) {
    const CompDef *d = &k_comps[c];
    memset(v, 0, sizeof *v);
    v->id = d->id; v->title = d->title; v->desc = d->desc; v->license = d->license; v->license_url = d->license_url; v->source = d->source;
    char path[1024];
    for (int i = 0; i < d->nfiles; i++) {
        v->total_bytes += d->files[i].size;
        if (comp_file(c, d->files[i].name, path, sizeof path)) {
            v->installed_bytes += d->files[i].size;
            char *pd = file_path(c, 1, d->files[i].name);
            if (!strcmp(pd, path)) v->bundled = true;
            uw_free(pd);
        }
    }
    v->status = v->installed_bytes == v->total_bytes ? COMP_READY : v->installed_bytes ? COMP_PARTIAL : COMP_MISSING;
    Job *j = &g_jobs[c];
    v->busy = uw_atomic_load32(&j->running) != 0;
    if (v->busy) {
        i64 t = j->total_bytes, dn = j->done_bytes;
        v->progress = t > 0 ? (f32)UW_MIN(1.0, (f64)dn / t) : 0;
        uw_mutex_lock(&j->lock);
        snprintf(v->message, sizeof v->message, "%s", j->message);
        uw_mutex_unlock(&j->lock);
    } else {
        snprintf(v->message, sizeof v->message, "%s", g_result[c]);
        v->last_ok = g_result_ok[c];
    }
}

/* ---- loading the runtime ------------------------------------------------------------------------------------------ */
static UwMutex g_load_lock;
static HMODULE g_ort, g_sherpa;
static bool g_load_tried;
static char g_load_err[256];

static HMODULE load_verified(const CompFile *cf, char *err, size_t n) {
    char path[1024], hex[65];
    if (!comp_file(COMP_RUNTIME, cf->name, path, sizeof path)) { snprintf(err, n, "缺少运行环境文件 %s", cf->name); return NULL; }
    if (!comp_sha256_file(path, hex) || strcmp(hex, cf->sha256)) { snprintf(err, n, "运行环境文件 %s 校验失败，请在设置里重新下载", cf->name); return NULL; }
    wchar_t *w = uw_utf8_to_wide(path);
    HMODULE m = LoadLibraryExW(w, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);      /* dependencies from the same folder */
    uw_free(w);
    if (!m) snprintf(err, n, "无法加载 %s（错误 %lu）", cf->name, GetLastError());
    return m;
}

bool comp_load_runtime(void **onnxruntime, void **sherpa, char *err, size_t n) {
    uw_mutex_lock(&g_load_lock);
    if (!g_load_tried) {
        g_load_tried = true;
        const CompDef *d = &k_comps[COMP_RUNTIME];
        /* onnxruntime.dll first (sherpa-onnx-c-api.dll imports it), each checked before it runs */
        g_ort = load_verified(&d->files[0], g_load_err, sizeof g_load_err);
        if (g_ort) {
            HMODULE prov = load_verified(&d->files[1], g_load_err, sizeof g_load_err);
            if (prov) g_sherpa = load_verified(&d->files[2], g_load_err, sizeof g_load_err);
        }
        if (g_ort && g_sherpa) UW_LOGI("components: runtime loaded");
        else UW_LOGW("components: runtime not available: %s", g_load_err);
    }
    if (onnxruntime) *onnxruntime = g_ort;
    if (sherpa) *sherpa = g_sherpa;
    bool ok = g_ort && g_sherpa;
    if (!ok) snprintf(err, n, "%s", g_load_err[0] ? g_load_err : "运行环境不可用");
    uw_mutex_unlock(&g_load_lock);
    return ok;
}
