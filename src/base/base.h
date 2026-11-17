/*
 * UltraWall Studio - base utilities shared by every module.
 * Pure C17. Windows (Win10 1809+) x64.
 */
#ifndef UW_BASE_H
#define UW_BASE_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <stdarg.h>
#include <math.h>

typedef int8_t   i8;
typedef int16_t  i16;
typedef int32_t  i32;
typedef int64_t  i64;
typedef uint8_t  u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef float    f32;
typedef double   f64;

#define UW_APP_NAME      "UltraWall Studio"
#define UW_APP_NAME_ZH   "超宽幕编播器"
#define UW_APP_VERSION   "0.4.3"
#define UW_FILE_EXT      "uwv"

#define UW_ARRAY_COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define UW_MIN(a, b) ((a) < (b) ? (a) : (b))
#define UW_MAX(a, b) ((a) > (b) ? (a) : (b))
#define UW_CLAMP(x, lo, hi) ((x) < (lo) ? (lo) : ((x) > (hi) ? (hi) : (x)))
#define UW_UNUSED(x) ((void)(x))
#define UW_PI 3.14159265358979323846f

/* ---- memory ----------------------------------------------------------- */
void *uw_alloc(size_t size);              /* zeroed, aborts on OOM */
void *uw_realloc(void *p, size_t size);   /* aborts on OOM */
void  uw_free(void *p);
char *uw_strdup(const char *s);
char *uw_strndup(const char *s, size_t n);

#define UW_NEW(T) ((T *)uw_alloc(sizeof(T)))
#define UW_NEW_ARRAY(T, n) ((T *)uw_alloc(sizeof(T) * (size_t)(n)))

/* ---- growable array (stretchy buffer style, typed via macros) ---------- */
typedef struct UwVecHdr { size_t len, cap; } UwVecHdr;
#define uw_vec_hdr(v)   ((UwVecHdr *)((char *)(v) - sizeof(UwVecHdr)))
#define uw_vec_len(v)   ((v) ? uw_vec_hdr(v)->len : 0)
#define uw_vec_cap(v)   ((v) ? uw_vec_hdr(v)->cap : 0)
#define uw_vec_push(v, x) (uw__vec_grow((void **)&(v), 1, sizeof(*(v))), (v)[uw_vec_hdr(v)->len++] = (x))
#define uw_vec_pop(v)   ((v)[--uw_vec_hdr(v)->len])
#define uw_vec_clear(v) ((v) ? (uw_vec_hdr(v)->len = 0) : 0)
#define uw_vec_free(v)  ((v) ? (uw_free(uw_vec_hdr(v)), (v) = NULL) : 0)
#define uw_vec_reserve(v, n) uw__vec_reserve((void **)&(v), (n), sizeof(*(v)))
#define uw_vec_remove(v, i) uw__vec_remove((void *)(v), (i), sizeof(*(v)))
#define uw_vec_insert(v, i, x) (uw__vec_grow((void **)&(v), 1, sizeof(*(v))), \
    memmove(&(v)[(i) + 1], &(v)[(i)], (uw_vec_hdr(v)->len - (i)) * sizeof(*(v))), \
    uw_vec_hdr(v)->len++, (v)[(i)] = (x))
void uw__vec_grow(void **v, size_t add, size_t elem);
void uw__vec_reserve(void **v, size_t n, size_t elem);
void uw__vec_remove(void *v, size_t i, size_t elem);

/* ---- strings ---------------------------------------------------------- */
typedef struct UwStr { char *ptr; size_t len, cap; } UwStr; /* growable UTF-8 builder */
void  uw_str_append(UwStr *s, const char *text);
void  uw_str_appendn(UwStr *s, const char *text, size_t n);
void  uw_str_appendf(UwStr *s, const char *fmt, ...);
void  uw_str_free(UwStr *s);
char *uw_fmt(const char *fmt, ...);                    /* heap allocated */
bool  uw_str_ends_with_ci(const char *s, const char *suffix);
int   uw_stricmp(const char *a, const char *b);

/* UTF-8 <-> UTF-16 (Windows wide). Returned buffers are heap allocated. */
wchar_t *uw_utf8_to_wide(const char *s);
char    *uw_wide_to_utf8(const wchar_t *w);
/* Decode one UTF-8 code point, returns bytes consumed (>=1). */
int uw_utf8_decode(const char *s, u32 *cp);
int uw_utf8_encode(u32 cp, char out[4]);
/* drop an incomplete multi-byte character at the end (after a fixed-size copy cut a string short) */
void uw_utf8_cut(char *s);

/* ---- files ------------------------------------------------------------ */
bool  uw_file_exists(const char *path_utf8);
bool  uw_dir_exists(const char *path_utf8);
bool  uw_read_file(const char *path_utf8, void **data, size_t *size);
bool  uw_write_file(const char *path_utf8, const void *data, size_t size);
i64   uw_file_size(const char *path_utf8);
char *uw_path_join(const char *a, const char *b);
const char *uw_path_filename(const char *path);
char *uw_path_dirname(const char *path);
char *uw_exe_dir(void);             /* directory of the running exe (UTF-8) */
char *uw_appdata_dir(void);         /* %APPDATA%\UltraWall (created) */
char *uw_localappdata_dir(void);    /* %LOCALAPPDATA%\UltraWall (created) */
bool  uw_mkdirs(const char *path_utf8);
/* ShellExecute "open" (URLs, folders, programs); does nothing in offscreen screenshot / test runs (UW_SHOT_MODE) */
bool  uw_shell_open(const wchar_t *file, const wchar_t *params);

/* ---- time ------------------------------------------------------------- */
f64  uw_time_now(void);             /* seconds, monotonic (QPC) */
void uw_sleep_ms(u32 ms);

/* ---- logging ---------------------------------------------------------- */
typedef enum { UW_LOG_DEBUG, UW_LOG_INFO, UW_LOG_WARN, UW_LOG_ERROR } UwLogLevel;
void uw_log_init(const char *log_dir_utf8);
void uw_log_shutdown(void);
void uw_log(UwLogLevel lvl, const char *file, int line, const char *fmt, ...);
#define UW_LOGD(...) uw_log(UW_LOG_DEBUG, __FILE__, __LINE__, __VA_ARGS__)
#define UW_LOGI(...) uw_log(UW_LOG_INFO,  __FILE__, __LINE__, __VA_ARGS__)
#define UW_LOGW(...) uw_log(UW_LOG_WARN,  __FILE__, __LINE__, __VA_ARGS__)
#define UW_LOGE(...) uw_log(UW_LOG_ERROR, __FILE__, __LINE__, __VA_ARGS__)

/* ---- math ------------------------------------------------------------- */
typedef struct { f32 x, y; } UwVec2;
typedef struct { f32 x, y, w, h; } UwRect;
typedef struct { f32 r, g, b, a; } UwColor;     /* straight alpha, 0..1, sRGB-encoded */

static inline f32 uw_lerpf(f32 a, f32 b, f32 t) { return a + (b - a) * t; }
static inline f32 uw_saturate(f32 x) { return x < 0 ? 0 : (x > 1 ? 1 : x); }
static inline UwColor uw_rgba(f32 r, f32 g, f32 b, f32 a) { UwColor c = { r, g, b, a }; return c; }
static inline UwColor uw_hex(u32 rgb, f32 a) {
    UwColor c = { ((rgb >> 16) & 255) / 255.0f, ((rgb >> 8) & 255) / 255.0f, (rgb & 255) / 255.0f, a };
    return c;
}
static inline bool uw_rect_contains(UwRect r, f32 x, f32 y) {
    return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}
u32  uw_hash_str(const char *s);
u32  uw_hash_bytes(const void *p, size_t n, u32 seed);
u32  uw_crc32(u32 crc, const void *data, size_t n);

#endif /* UW_BASE_H */
