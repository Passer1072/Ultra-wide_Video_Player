#include "package.h"
#include "project_json.h"
#include "../compose/layers.h"
#include "yyjson.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <restartmanager.h>
#pragma comment(lib, "rstrtmgr.lib")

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
    BlobEntry *hist;      /* vec: blobs of earlier saves still in the file (append-only), newest first; built on first miss */
    bool hist_built;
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
static void parse_toc(UwPackage *pk, i64 off, i64 size, BlobEntry **out);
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
    parse_toc(pk, f.toc_off, f.toc_size, &pk->blobs);
    UW_LOGI("package: opened %s (%d blobs, manifest %zu bytes)", uw_path_filename(path), (int)uw_vec_len(pk->blobs), pk->manifest_len);
    return pk;
}

void package_close(UwPackage *pk) {
    if (!pk) return;
    if (g_asset_source.user == pk) memset(&g_asset_source, 0, sizeof g_asset_source);
    if (pk->h && pk->h != INVALID_HANDLE_VALUE) CloseHandle(pk->h);
    uw_vec_free(pk->blobs);
    uw_vec_free(pk->hist);
    uw_free(pk->manifest);
    uw_free(pk->path);
    uw_free(pk);
}

const char *package_path(UwPackage *pk) { return pk ? pk->path : ""; }
const char *package_manifest(UwPackage *pk, size_t *len) { if (len) *len = pk->manifest_len; return pk->manifest; }

/* parse one TOC (JSON array) into `out` */
static void parse_toc(UwPackage *pk, i64 off, i64 size, BlobEntry **out) {
    if (size <= 0 || size > (64ll << 20)) return;
    char *toc = (char *)uw_alloc((size_t)size + 1);
    if (read_at(pk->h, off, toc, size)) {
        yyjson_doc *d = yyjson_read(toc, (size_t)size, 0);
        size_t i, n;
        yyjson_val *it;
        yyjson_arr_foreach(yyjson_doc_get_root(d), i, n, it) {
            BlobEntry b;
            memset(&b, 0, sizeof b);
            const char *id = yyjson_get_str(yyjson_obj_get(it, "id"));
            const char *nm = yyjson_get_str(yyjson_obj_get(it, "name"));
            snprintf(b.id, sizeof b.id, "%s", id ? id : "");
            snprintf(b.name, sizeof b.name, "%s", nm ? nm : "");
            b.offset = (i64)yyjson_get_num(yyjson_obj_get(it, "offset"));
            b.size = (i64)yyjson_get_num(yyjson_obj_get(it, "size"));
            b.crc = (u32)yyjson_get_num(yyjson_obj_get(it, "crc"));
            if (b.id[0] && b.offset >= PK_HEADER_SIZE && b.offset + b.size <= pk->file_size) uw_vec_push(*out, b);
        }
        yyjson_doc_free(d);
    }
    uw_free(toc);
}

/* Every save appends; a blob dropped from the newest TOC (asset deleted, then the deletion undone; an autosave
   recovery; an older manifest) still sits in the file under an earlier footer. Collect those TOCs once. */
static void build_history(UwPackage *pk) {
    pk->hist_built = true;
    const i64 win = 4 << 20;
    u8 *buf = (u8 *)uw_alloc((size_t)win + 8);
    i64 end = pk->data_end - PK_FOOTER_SIZE;          /* the current footer is already known */
    int found = 0;
    while (end > PK_HEADER_SIZE && found < 4096) {
        i64 start = UW_MAX((i64)PK_HEADER_SIZE, end - win);
        if (!read_at(pk->h, start, buf, end - start)) break;
        for (i64 i = end - start - 8; i >= 0; i--) {
            if (buf[i] != 'U' || memcmp(buf + i, PK_FOOT_MAGIC, 8) != 0) continue;
            Footer f;
            if (parse_footer(pk, start + i, &f)) { parse_toc(pk, f.toc_off, f.toc_size, &pk->hist); found++; }
        }
        if (start == PK_HEADER_SIZE) break;
        end = start + 8;
    }
    uw_free(buf);
    if (found) UW_LOGI("package: %d earlier versions in %s (%d blob entries)", found, uw_path_filename(pk->path), (int)uw_vec_len(pk->hist));
}

static BlobEntry *find_blob(UwPackage *pk, const char *id) {
    if (!pk || !id || !id[0]) return NULL;
    for (size_t i = 0; i < uw_vec_len(pk->blobs); i++) if (!strcmp(pk->blobs[i].id, id)) return &pk->blobs[i];
    if (!pk->hist_built) build_history(pk);
    for (size_t i = 0; i < uw_vec_len(pk->hist); i++)
        if (!strcmp(pk->hist[i].id, id)) {
            UW_LOGI("package: blob %s recovered from an earlier save", id);
            uw_vec_push(pk->blobs, pk->hist[i]);       /* from now on it is a normal blob of this package */
            return &pk->blobs[uw_vec_len(pk->blobs) - 1];
        }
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
typedef struct AssetUndo { UwAsset *a; char *blob; i64 size; u32 crc; } AssetUndo;

typedef struct SaveCtx {
    HANDLE out;
    i64 pos;
    BlobEntry *toc;       /* vec */
    AssetUndo *undo;      /* vec: asset fields before this save changed them (restored when the save fails) */
    UwStr missing;        /* names of assets whose data is nowhere (saved without data, reported as a warning) */
    int nmissing;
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
    if (a->type == UW_ASSET_SCRIPT) return true;      /* the code travels in the manifest */
    BlobEntry *old = a->blob ? find_blob(src, a->blob) : NULL;
    if (old && reuse_inplace) {
        for (size_t i = 0; i < uw_vec_len(s->toc); i++) if (!strcmp(s->toc[i].id, old->id)) return true;   /* shared blob */
        uw_vec_push(s->toc, *old);
        return true;
    }
    if (!old) {
        /* the data is nowhere (source file moved or deleted, blob gone): keep the asset in the project without data
           instead of failing the whole save - the user can re-link or delete it */
        HANDLE probe = a->src_path ? open_read(a->src_path) : INVALID_HANDLE_VALUE;
        if (probe == INVALID_HANDLE_VALUE) {
            UW_LOGW("package: asset %s (%s) has no data (blob %s, source %s) - saved without it", a->id, a->name ? a->name : "",
                    a->blob ? a->blob : "-", a->src_path ? a->src_path : "-");
            if (s->nmissing < 6) uw_str_appendf(&s->missing, "%s「%s」", s->nmissing ? "、" : "", a->name ? a->name : a->id);
            s->nmissing++;
            return true;
        }
        CloseHandle(probe);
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
    AssetUndo u = { a, a->blob, a->size, a->crc };
    uw_vec_push(s->undo, u);                          /* the old blob id is restored if the save fails */
    a->blob = uw_strdup(b.id);
    a->size = b.size;
    a->crc = b.crc;
    uw_vec_push(s->toc, b);
    return true;
}

static void save_finish(SaveCtx *s, bool ok) {
    for (size_t i = 0; i < uw_vec_len(s->undo); i++) {
        AssetUndo *u = &s->undo[i];
        if (ok) uw_free(u->blob);
        else { uw_free(u->a->blob); u->a->blob = u->blob; u->a->size = u->size; u->a->crc = u->crc; }
    }
    uw_vec_free(s->undo);
    s->undo = NULL;
}

static char g_save_warning[512];
const char *package_save_warning(void) { return g_save_warning; }

/* which other programs hold `path` open (Restart Manager); "" when none / unknown */
static void who_holds(const wchar_t *path, char *out, size_t n) {
    out[0] = 0;
    DWORD sess;
    WCHAR key[CCH_RM_SESSION_KEY + 1] = { 0 };
    if (RmStartSession(&sess, 0, key) != ERROR_SUCCESS) return;
    LPCWSTR files[1] = { path };
    if (RmRegisterResources(sess, 1, files, 0, NULL, 0, NULL) == ERROR_SUCCESS) {
        RM_PROCESS_INFO info[8];
        UINT need = 0, cnt = 8;
        DWORD reason = 0;
        if (RmGetList(sess, &need, &cnt, info, &reason) == ERROR_SUCCESS) {
            size_t o = 0;
            for (UINT i = 0; i < cnt && o + 8 < n; i++) {
                if (info[i].Process.dwProcessId == GetCurrentProcessId()) continue;
                char *nm = uw_wide_to_utf8(info[i].strAppName);
                o += (size_t)snprintf(out + o, n - o, "%s%s", o ? "、" : "", nm && nm[0] ? nm : "另一个程序");
                uw_free(nm);
            }
        }
    }
    RmEndSession(sess);
}

/* Replace `dst` by `tmp`. POSIX semantics replace a file that is still open (with FILE_SHARE_DELETE) - this program's own
   decoders keep the open project file; plain MoveFileEx fails on that. */
typedef struct UwRenameInfo { DWORD Flags; HANDLE RootDirectory; DWORD FileNameLength; WCHAR FileName[1]; } UwRenameInfo;
static bool replace_file(const wchar_t *tmp, const wchar_t *dst, DWORD *err) {
    HANDLE h = CreateFileW(tmp, DELETE | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        size_t n = wcslen(dst);
        size_t sz = sizeof(UwRenameInfo) + n * sizeof(WCHAR);
        UwRenameInfo *ri = (UwRenameInfo *)uw_alloc(sz);
        memset(ri, 0, sz);
        ri->Flags = 0x1 | 0x2;            /* FILE_RENAME_FLAG_REPLACE_IF_EXISTS | FILE_RENAME_FLAG_POSIX_SEMANTICS */
        ri->FileNameLength = (DWORD)(n * sizeof(WCHAR));
        memcpy(ri->FileName, dst, n * sizeof(WCHAR));
        BOOL ok = SetFileInformationByHandle(h, (FILE_INFO_BY_HANDLE_CLASS)22 /* FileRenameInfoEx */, ri, (DWORD)sz);
        DWORD e = GetLastError();
        uw_free(ri);
        CloseHandle(h);
        if (ok) return true;
        UW_LOGW("package: POSIX replace failed (%lu), trying MoveFileEx", (unsigned long)e);
    }
    for (int k = 0; k < 5; k++) {
        if (MoveFileExW(tmp, dst, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
        *err = GetLastError();
        Sleep(150);
    }
    return false;
}

static i64 asset_bytes(const UwAsset *a, UwPackage *src) {
    if (a->type == UW_ASSET_SCRIPT) return 0;
    BlobEntry *b = a->blob ? find_blob(src, a->blob) : NULL;
    if (b) return b->size;
    return a->src_path ? UW_MAX(uw_file_size(a->src_path), 0) : 0;
}

static bool save_incremental(SaveCtx *s, const char *path, UwProject *proj, UwPackage *src) {
    wchar_t *w = uw_utf8_to_wide(path);
    DWORD e = 0;
    for (int k = 0; k < 6; k++) {             /* antivirus / indexer / sync tools hold a just-written file for a moment */
        s->out = CreateFileW(w, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                             FILE_ATTRIBUTE_NORMAL, NULL);
        if (s->out != INVALID_HANDLE_VALUE) break;
        e = GetLastError();
        Sleep(200);
    }
    if (s->out == INVALID_HANDLE_VALUE) {
        char who[200];
        who_holds(w, who, sizeof who);
        uw_free(w);
        UW_LOGE("package: cannot open %s for writing (%lu)%s%s", path, (unsigned long)e, who[0] ? ", held by " : "", who);
        if (who[0]) snprintf(s->err, s->errn, "文件正被 %s 使用。关闭它后重试，或另存为其他文件名", who);
        else if (e == ERROR_ACCESS_DENIED) snprintf(s->err, s->errn, "没有写入这个文件的权限（文件只读，或所在文件夹受保护）。可以另存为其他位置");
        else snprintf(s->err, s->errn, "无法写入文件（错误 %lu）。可以另存为其他文件名", (unsigned long)e);
        return false;
    }
    uw_free(w);
    s->pos = align_up(file_size_h(s->out));
    bool ok = true;
    for (size_t i = 0; i < uw_vec_len(proj->assets) && ok; i++) ok = emit_asset(s, &proj->assets[i], src, true);
    ok = ok && write_tail(s, proj);
    FlushFileBuffers(s->out);
    CloseHandle(s->out);
    if (ok) UW_LOGI("package: incremental save %s (%lld bytes appended)", uw_path_filename(path), (long long)(s->total));
    return ok;
}

bool package_save(const char *path, UwProject *proj, UwPackage *src, bool compact, PackageProgress cb, void *user,
                  char *err, size_t errn) {
    err[0] = 0;
    g_save_warning[0] = 0;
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
    bool ok;
    if (incremental) {
        ok = save_incremental(&s, path, proj, src);
        goto done;
    }
    /* full write to a temp file, then atomically replace */
    char *tmp = uw_fmt("%s.saving", path);
    wchar_t *wt = uw_utf8_to_wide(tmp);
    s.out = CreateFileW(wt, GENERIC_WRITE | GENERIC_READ, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (s.out == INVALID_HANDLE_VALUE) {
        UW_LOGE("package: cannot create %s (%lu)", tmp, (unsigned long)GetLastError());
        snprintf(err, errn, "无法创建文件 (路径不可写?)");
        uw_free(wt);
        uw_free(tmp);
        return false;
    }
    ok = write_header(s.out);
    s.pos = PK_HEADER_SIZE;
    for (size_t i = 0; i < uw_vec_len(proj->assets) && ok; i++) ok = emit_asset(&s, &proj->assets[i], src, false);
    ok = ok && write_tail(&s, proj);
    FlushFileBuffers(s.out);
    CloseHandle(s.out);
    uw_vec_free(s.toc);
    s.toc = NULL;
    if (ok) {
        wchar_t *wp = uw_utf8_to_wide(path);
        DWORD e = 0;
        if (!replace_file(wt, wp, &e)) {
            char who[200];
            who_holds(wp, who, sizeof who);
            UW_LOGE("package: cannot replace %s (%lu)%s%s", path, (unsigned long)e, who[0] ? ", held by " : "", who);
            ok = false;
            if (same && !compact) {
                /* the whole-file rewrite was only to drop old garbage: append instead, the file stays valid */
                DeleteFileW(wt);
                save_finish(&s, false);
                uw_str_free(&s.missing);
                memset(&s, 0, sizeof s);
                s.cb = cb; s.user = user; s.err = err; s.errn = errn;
                UW_LOGW("package: falling back to an incremental save");
                ok = save_incremental(&s, path, proj, src);
            } else if (who[0]) snprintf(err, errn, "文件正被 %s 使用。关闭它后重试，或另存为其他文件名", who);
            else snprintf(err, errn, "无法替换目标文件（错误 %lu）。可以另存为其他文件名", (unsigned long)e);
        }
        uw_free(wp);
    }
    DeleteFileW(wt);                      /* gone after a successful replace; a leftover after a failure */
    uw_free(wt);
    uw_free(tmp);
    if (ok) UW_LOGI("package: wrote %s (%lld bytes of assets)", uw_path_filename(path), (long long)s.total);
done:
    save_finish(&s, ok);
    if (ok && s.nmissing)
        snprintf(g_save_warning, sizeof g_save_warning, "%d 个素材的文件找不到，已保存但不含它们的数据：%s%s。可在素材列表右键「替换文件…」重新链接，或删除",
                 s.nmissing, s.missing.ptr ? s.missing.ptr : "", s.nmissing > 6 ? " 等" : "");
    if (!ok && !err[0]) snprintf(err, errn, "保存失败");
    if (!ok) UW_LOGE("package: save %s failed: %s", path, err);
    uw_str_free(&s.missing);
    uw_vec_free(s.toc);
    return ok;
}
