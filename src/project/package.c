#include "package.h"
#include "project_json.h"
#include "../compose/layers.h"
#include "yyjson.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define PK_MAGIC        "UWV1"
#define PK_FOOT_MAGIC   "UWVEND01"
#define PK_HEADER_SIZE  64
#define PK_FOOTER_SIZE  64
#define PK_ALIGN        4096
#define PK_VERSION      1

typedef struct BlobEntry {
    char id[24];
    i64  offset, size;
    u32  crc;
    char name[128];
} BlobEntry;

struct UwPackage {
    char *path;
    HANDLE h;
    i64  file_size;
    BlobEntry *blobs;     /* vec */
    char *manifest;
    size_t manifest_len;
    i64  data_end;        /* end of the last region in use (manifest/toc/footer of the current version) */
};

typedef struct Footer {
    char magic[8];
    i64  manifest_off, manifest_size;
    i64  toc_off, toc_size;
    u32  manifest_crc;
    u32  version;
    u8   pad[16];
} Footer;
_Static_assert(sizeof(Footer) == PK_FOOTER_SIZE, "footer size");

/* ---- file helpers ------------------------------------------------------------------------------- */
static HANDLE open_read(const char *path) {
    wchar_t *w = uw_utf8_to_wide(path);
    HANDLE h = CreateFileW(w, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    uw_free(w);
    return h;
}

static bool read_at(HANDLE h, i64 off, void *buf, i64 n) {
    OVERLAPPED ov;
    memset(&ov, 0, sizeof ov);
    u8 *p = (u8 *)buf;
    while (n > 0) {
        DWORD chunk = (DWORD)UW_MIN(n, (i64)(1 << 30));
        ov.Offset = (DWORD)(off & 0xFFFFFFFF);
        ov.OffsetHigh = (DWORD)(off >> 32);
        DWORD got = 0;
        if (!ReadFile(h, p, chunk, &got, &ov) || got == 0) return false;
        p += got;
        off += got;
        n -= got;
    }
    return true;
}

static bool write_at(HANDLE h, i64 off, const void *buf, i64 n) {
    OVERLAPPED ov;
    memset(&ov, 0, sizeof ov);
    const u8 *p = (const u8 *)buf;
    while (n > 0) {
        DWORD chunk = (DWORD)UW_MIN(n, (i64)(1 << 30));
        ov.Offset = (DWORD)(off & 0xFFFFFFFF);
        ov.OffsetHigh = (DWORD)(off >> 32);
        DWORD put = 0;
        if (!WriteFile(h, p, chunk, &put, &ov) || put == 0) return false;
        p += put;
        off += put;
        n -= put;
    }
    return true;
}

static i64 file_size_h(HANDLE h) {
    LARGE_INTEGER s;
    return GetFileSizeEx(h, &s) ? s.QuadPart : -1;
}

static i64 align_up(i64 v) { return (v + PK_ALIGN - 1) & ~(i64)(PK_ALIGN - 1); }

/* ---- open --------------------------------------------------------------------------------------- */
static bool parse_footer(UwPackage *pk, i64 foot_off, Footer *f) {
    if (!read_at(pk->h, foot_off, f, sizeof *f)) return false;
    if (memcmp(f->magic, PK_FOOT_MAGIC, 8) != 0) return false;
    if (f->manifest_off < PK_HEADER_SIZE || f->manifest_off + f->manifest_size > foot_off) return false;
    if (f->toc_off < PK_HEADER_SIZE || f->toc_off + f->toc_size > foot_off) return false;
    return true;
}

UwPackage *package_open(const char *path, char *err, size_t errn) {
    UwPackage *pk = UW_NEW(UwPackage);
    pk->path = uw_strdup(path);
    pk->h = open_read(path);
    if (pk->h == INVALID_HANDLE_VALUE) {
        snprintf(err, errn, "无法打开文件");
        uw_free(pk->path);
        uw_free(pk);
        return NULL;
    }
    pk->file_size = file_size_h(pk->h);
    char magic[4];
    if (pk->file_size < PK_HEADER_SIZE + PK_FOOTER_SIZE || !read_at(pk->h, 0, magic, 4) || memcmp(magic, PK_MAGIC, 4) != 0) {
        snprintf(err, errn, "不是有效的 .uwv 项目文件");
        package_close(pk);
        return NULL;
    }
    Footer f;
    i64 foot_off = pk->file_size - PK_FOOTER_SIZE;
    bool ok = parse_footer(pk, foot_off, &f);
    if (!ok) {
        /* interrupted save: search backwards for the previous footer */
        UW_LOGW("package: tail footer invalid, scanning for an earlier version");
        const i64 win = 1 << 20;
        u8 *buf = (u8 *)uw_alloc((size_t)win + 8);
        i64 end = pk->file_size;
        i64 limit = UW_MAX(PK_HEADER_SIZE, pk->file_size - (512ll << 20));
        while (!ok && end > limit) {
            i64 start = UW_MAX(limit, end - win);
            if (!read_at(pk->h, start, buf, end - start)) break;
            for (i64 i = end - start - 8; i >= 0 && !ok; i--) {
                if (memcmp(buf + i, PK_FOOT_MAGIC, 8) == 0 && parse_footer(pk, start + i, &f)) { ok = true; foot_off = start + i; }
            }
            end = start + 8;
            if (start == limit) break;
        }
        uw_free(buf);
    }
    if (!ok) {
        snprintf(err, errn, "项目文件已损坏 (找不到有效的目录)");
        package_close(pk);
        return NULL;
    }
    pk->data_end = foot_off + PK_FOOTER_SIZE;
    pk->manifest = (char *)uw_alloc((size_t)f.manifest_size + 1);
    pk->manifest_len = (size_t)f.manifest_size;
    if (!read_at(pk->h, f.manifest_off, pk->manifest, f.manifest_size) || uw_crc32(0, pk->manifest, pk->manifest_len) != f.manifest_crc) {
        snprintf(err, errn, "项目清单校验失败");
        package_close(pk);
        return NULL;
    }
    char *toc = (char *)uw_alloc((size_t)f.toc_size + 1);
    if (read_at(pk->h, f.toc_off, toc, f.toc_size)) {
        yyjson_doc *d = yyjson_read(toc, (size_t)f.toc_size, 0);
        yyjson_val *arr = yyjson_doc_get_root(d);
        size_t i, n;
        yyjson_val *it;
        yyjson_arr_foreach(arr, i, n, it) {
            BlobEntry b;
            memset(&b, 0, sizeof b);
            const char *id = yyjson_get_str(yyjson_obj_get(it, "id"));
            const char *nm = yyjson_get_str(yyjson_obj_get(it, "name"));
            snprintf(b.id, sizeof b.id, "%s", id ? id : "");
            snprintf(b.name, sizeof b.name, "%s", nm ? nm : "");
            b.offset = (i64)yyjson_get_num(yyjson_obj_get(it, "offset"));
            b.size = (i64)yyjson_get_num(yyjson_obj_get(it, "size"));
            b.crc = (u32)yyjson_get_num(yyjson_obj_get(it, "crc"));
            if (b.offset >= PK_HEADER_SIZE && b.offset + b.size <= pk->file_size) uw_vec_push(pk->blobs, b);
        }
        yyjson_doc_free(d);
    }
    uw_free(toc);
    UW_LOGI("package: opened %s (%d blobs, manifest %zu bytes)", uw_path_filename(path), (int)uw_vec_len(pk->blobs), pk->manifest_len);
    return pk;
}

void package_close(UwPackage *pk) {
    if (!pk) return;
    if (g_asset_source.user == pk) memset(&g_asset_source, 0, sizeof g_asset_source);
    if (pk->h && pk->h != INVALID_HANDLE_VALUE) CloseHandle(pk->h);
    uw_vec_free(pk->blobs);
    uw_free(pk->manifest);
    uw_free(pk->path);
    uw_free(pk);
}

const char *package_path(UwPackage *pk) { return pk ? pk->path : ""; }
const char *package_manifest(UwPackage *pk, size_t *len) { if (len) *len = pk->manifest_len; return pk->manifest; }

static BlobEntry *find_blob(UwPackage *pk, const char *id) {
    if (!pk || !id) return NULL;
    for (size_t i = 0; i < uw_vec_len(pk->blobs); i++) if (!strcmp(pk->blobs[i].id, id)) return &pk->blobs[i];
    return NULL;
}

bool package_has_blob(UwPackage *pk, const char *blob) { return find_blob(pk, blob) != NULL; }

bool package_read_blob(UwPackage *pk, const char *blob, void **data, size_t *size) {
    BlobEntry *b = find_blob(pk, blob);
    if (!b || b->size > (1ll << 31)) return false;
    *data = uw_alloc((size_t)b->size + 1);
    *size = (size_t)b->size;
    if (!read_at(pk->h, b->offset, *data, b->size)) { uw_free(*data); *data = NULL; return false; }
    return true;
}

i64 package_garbage_bytes(UwPackage *pk) {
    i64 used = PK_HEADER_SIZE;
    for (size_t i = 0; i < uw_vec_len(pk->blobs); i++) used += pk->blobs[i].size;
    return UW_MAX(0, pk->file_size - used);
}

/* ---- blob IO for FFmpeg ------------------------------------------------------------------------------ */
typedef struct BlobIo { HANDLE h; i64 base, size, pos; } BlobIo;

static int bio_read(void *u, u8 *buf, int n) {
    BlobIo *b = (BlobIo *)u;
    i64 left = b->size - b->pos;
    if (left <= 0) return 0;
    if (n > left) n = (int)left;
    if (!read_at(b->h, b->base + b->pos, buf, n)) return -1;
    b->pos += n;
    return n;
}
static i64 bio_seek(void *u, i64 off, int whence) {
    BlobIo *b = (BlobIo *)u;
    if (whence == 0x10000) return b->size;          /* AVSEEK_SIZE */
    i64 np = whence == SEEK_SET ? off : whence == SEEK_CUR ? b->pos + off : b->size + off;
    if (np < 0 || np > b->size) return -1;
    b->pos = np;
    return np;
}
static void bio_close(void *u) {
    BlobIo *b = (BlobIo *)u;
    CloseHandle(b->h);
    uw_free(b);
}

bool package_blob_io(UwPackage *pk, const char *blob, UwMediaIo *io) {
    BlobEntry *e = find_blob(pk, blob);
    if (!e) return false;
    BlobIo *b = UW_NEW(BlobIo);
    b->h = open_read(pk->path);       /* own handle: decoders run on their own threads */
    if (b->h == INVALID_HANDLE_VALUE) { uw_free(b); return false; }
    b->base = e->offset;
    b->size = e->size;
    io->user = b;
    io->read = bio_read;
    io->seek = bio_seek;
    io->close = bio_close;
    return true;
}

static bool src_read_all(void *user, const UwAsset *a, void **data, size_t *size) {
    return package_read_blob((UwPackage *)user, a->blob, data, size);
}
static bool src_make_io(void *user, const UwAsset *a, UwMediaIo *io) {
    return package_blob_io((UwPackage *)user, a->blob, io);
}

void package_set_asset_source(UwPackage *pk) {
    if (!pk) { memset(&g_asset_source, 0, sizeof g_asset_source); return; }
    g_asset_source.read_all = src_read_all;
    g_asset_source.make_io = src_make_io;
    g_asset_source.user = pk;
}

UwProject *package_load_project(UwPackage *pk, char *err, size_t errn) {
    UwProject *p = project_from_json(pk->manifest, pk->manifest_len, err, errn);
    if (!p) return NULL;
    /* blobs referenced by the manifest must exist; otherwise fall back to the external path */
    for (size_t i = 0; i < uw_vec_len(p->assets); i++) {
        UwAsset *a = &p->assets[i];
        if (a->blob && !find_blob(pk, a->blob)) {
            UW_LOGW("package: asset %s references missing blob %s", a->id, a->blob);
            uw_free(a->blob);
            a->blob = NULL;
        }
    }
    return p;
}

/* ---- save ------------------------------------------------------------------------------------------------ */
typedef struct SaveCtx {
    HANDLE out;
    i64 pos;
    BlobEntry *toc;       /* vec */
    PackageProgress cb;
    void *user;
    i64 total, done;
    char *err;
    size_t errn;
} SaveCtx;

static bool copy_stream(SaveCtx *s, HANDLE in, i64 in_off, i64 size, u32 *crc, const char *what) {
    const i64 chunk = 4 << 20;
    u8 *buf = (u8 *)uw_alloc((size_t)chunk);
    u32 c = 0;
    i64 left = size, ioff = in_off;
    bool ok = true;
    while (left > 0) {
        i64 n = UW_MIN(left, chunk);
        if (!read_at(in, ioff, buf, n)) { snprintf(s->err, s->errn, "读取素材失败: %s", what); ok = false; break; }
        c = uw_crc32(c, buf, (size_t)n);
        if (!write_at(s->out, s->pos, buf, n)) { snprintf(s->err, s->errn, "写入失败 (磁盘空间不足?)"); ok = false; break; }
        s->pos += n;
        ioff += n;
        left -= n;
        s->done += n;
        if (s->cb && s->total > 0) s->cb(s->user, (f64)s->done / (f64)s->total, what);
    }
    uw_free(buf);
    *crc = c;
    return ok;
}

static void make_blob_id(const UwAsset *a, char out[24]) {
    static u32 counter;
    u32 h = uw_hash_str(a->id) ^ (u32)(uw_time_now() * 1000.0) ^ (++counter * 2654435761u);
    snprintf(out, 24, "b%08x", h);
}

static bool write_tail(SaveCtx *s, const UwProject *p) {
    s->pos = align_up(s->pos);
    char *manifest = project_to_json(p, false);
    size_t mlen = strlen(manifest);
    Footer f;
    memset(&f, 0, sizeof f);
    memcpy(f.magic, PK_FOOT_MAGIC, 8);
    f.manifest_off = s->pos;
    f.manifest_size = (i64)mlen;
    f.manifest_crc = uw_crc32(0, manifest, mlen);
    f.version = PK_VERSION;
    bool ok = write_at(s->out, s->pos, manifest, (i64)mlen);
    s->pos += (i64)mlen;
    free(manifest);
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *arr = yyjson_mut_arr(d);
    for (size_t i = 0; i < uw_vec_len(s->toc); i++) {
        BlobEntry *b = &s->toc[i];
        yyjson_mut_val *o = yyjson_mut_obj(d);
        yyjson_mut_obj_add_strcpy(d, o, "id", b->id);
        yyjson_mut_obj_add_strcpy(d, o, "name", b->name);
        yyjson_mut_obj_add_int(d, o, "offset", b->offset);
        yyjson_mut_obj_add_int(d, o, "size", b->size);
        yyjson_mut_obj_add_uint(d, o, "crc", b->crc);
        yyjson_mut_arr_append(arr, o);
    }
    yyjson_mut_doc_set_root(d, arr);
    size_t tlen;
    char *toc = yyjson_mut_write(d, 0, &tlen);
    yyjson_mut_doc_free(d);
    f.toc_off = s->pos;
    f.toc_size = (i64)tlen;
    ok = ok && write_at(s->out, s->pos, toc, (i64)tlen);
    s->pos += (i64)tlen;
    free(toc);
    ok = ok && write_at(s->out, s->pos, &f, sizeof f);
    s->pos += sizeof f;
    if (!ok) snprintf(s->err, s->errn, "写入项目清单失败");
    return ok;
}

static bool write_header(HANDLE h) {
    u8 hdr[PK_HEADER_SIZE];
    memset(hdr, 0, sizeof hdr);
    memcpy(hdr, PK_MAGIC, 4);
    u32 v = PK_VERSION;
    memcpy(hdr + 4, &v, 4);
    const char *tag = "UltraWall Studio package";
    memcpy(hdr + 16, tag, strlen(tag));
    return write_at(h, 0, hdr, sizeof hdr);
}

/* Write one asset's data at s->pos; records the TOC entry and updates the asset. */
static bool emit_asset(SaveCtx *s, UwAsset *a, UwPackage *src, bool reuse_inplace) {
    BlobEntry *old = a->blob ? find_blob(src, a->blob) : NULL;
    if (old && reuse_inplace) {
        uw_vec_push(s->toc, *old);
        return true;
    }
    s->pos = align_up(s->pos);
    BlobEntry b;
    memset(&b, 0, sizeof b);
    snprintf(b.name, sizeof b.name, "%s", a->name ? a->name : "");
    b.offset = s->pos;
    bool ok;
    if (old) {
        snprintf(b.id, sizeof b.id, "%s", old->id);
        b.size = old->size;
        ok = copy_stream(s, src->h, old->offset, old->size, &b.crc, a->name);
    } else {
        if (!a->src_path) { snprintf(s->err, s->errn, "素材 %s 缺少源文件", a->name ? a->name : a->id); return false; }
        HANDLE in = open_read(a->src_path);
        if (in == INVALID_HANDLE_VALUE) { snprintf(s->err, s->errn, "找不到素材文件: %s", a->src_path); return false; }
        b.size = file_size_h(in);
        make_blob_id(a, b.id);
        ok = copy_stream(s, in, 0, b.size, &b.crc, a->name);
        CloseHandle(in);
    }
    if (!ok) return false;
    uw_free(a->blob);
    a->blob = uw_strdup(b.id);
    a->size = b.size;
    a->crc = b.crc;
    uw_vec_push(s->toc, b);
    return true;
}

static i64 asset_bytes(const UwAsset *a, UwPackage *src) {
    BlobEntry *b = a->blob ? find_blob(src, a->blob) : NULL;
    if (b) return b->size;
    return a->src_path ? UW_MAX(uw_file_size(a->src_path), 0) : 0;
}

bool package_save(const char *path, UwProject *proj, UwPackage *src, bool compact, PackageProgress cb, void *user,
                  char *err, size_t errn) {
    err[0] = 0;
    SaveCtx s;
    memset(&s, 0, sizeof s);
    s.cb = cb;
    s.user = user;
    s.err = err;
    s.errn = errn;
    bool same = src && !uw_stricmp(src->path, path);
    /* decide incremental vs full */
    bool incremental = same && !compact;
    if (incremental) {
        i64 live = 0;
        for (size_t i = 0; i < uw_vec_len(proj->assets); i++) {
            BlobEntry *b = proj->assets[i].blob ? find_blob(src, proj->assets[i].blob) : NULL;
            if (b) live += b->size;
        }
        i64 garbage = src->file_size - live;
        if (garbage > (64ll << 20) && garbage * 10 > src->file_size * 3) incremental = false;   /* >30% waste */
    }
    for (size_t i = 0; i < uw_vec_len(proj->assets); i++) {
        UwAsset *a = &proj->assets[i];
        bool inplace = incremental && a->blob && find_blob(src, a->blob);
        if (!inplace) s.total += asset_bytes(a, src);
    }
    if (incremental) {
        wchar_t *w = uw_utf8_to_wide(path);
        s.out = CreateFileW(w, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                            FILE_ATTRIBUTE_NORMAL, NULL);
        uw_free(w);
        if (s.out == INVALID_HANDLE_VALUE) { snprintf(err, errn, "无法写入文件 (是否被占用?)"); return false; }
        s.pos = align_up(file_size_h(s.out));
        bool ok = true;
        for (size_t i = 0; i < uw_vec_len(proj->assets) && ok; i++) ok = emit_asset(&s, &proj->assets[i], src, true);
        ok = ok && write_tail(&s, proj);
        FlushFileBuffers(s.out);
        CloseHandle(s.out);
        uw_vec_free(s.toc);
        if (ok) UW_LOGI("package: incremental save %s (%lld bytes appended)", uw_path_filename(path), (long long)(s.total));
        return ok;
    }
    /* full write to a temp file, then atomically replace */
    char *tmp = uw_fmt("%s.saving", path);
    wchar_t *wt = uw_utf8_to_wide(tmp);
    s.out = CreateFileW(wt, GENERIC_WRITE | GENERIC_READ, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (s.out == INVALID_HANDLE_VALUE) {
        snprintf(err, errn, "无法创建文件 (路径不可写?)");
        uw_free(wt);
        uw_free(tmp);
        return false;
    }
    bool ok = write_header(s.out);
    s.pos = PK_HEADER_SIZE;
    for (size_t i = 0; i < uw_vec_len(proj->assets) && ok; i++) ok = emit_asset(&s, &proj->assets[i], src, false);
    ok = ok && write_tail(&s, proj);
    FlushFileBuffers(s.out);
    CloseHandle(s.out);
    uw_vec_free(s.toc);
    if (ok) {
        wchar_t *wp = uw_utf8_to_wide(path);
        if (!MoveFileExW(wt, wp, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            snprintf(err, errn, "无法替换目标文件 (是否被其他程序占用?)");
            ok = false;
        }
        uw_free(wp);
    }
    if (!ok) DeleteFileW(wt);
    uw_free(wt);
    uw_free(tmp);
    if (ok) UW_LOGI("package: wrote %s (%lld bytes of assets)", uw_path_filename(path), (long long)s.total);
    return ok;
}
