/* Asking a picture-capable model about images (video understanding). DeepSeek: images go in the user message as
   data: URLs; deepseek-flash reads them (each costs at most ~1024 tokens). Blocking: call on a worker thread. */
#ifndef UW_VISION_H
#define UW_VISION_H

#include "../base/base.h"
#include "http.h"
#include "yyjson.h"

typedef struct VisionTarget {
    char url[512];
    char headers[640];          /* contains the API key: memory only */
    char model[96];
    char proxy[256];
} VisionTarget;

typedef struct VisionImg { const u8 *jpg; size_t len; } VisionImg;

typedef struct VisionReply {
    char *text;
    int   prompt_tokens, completion_tokens;
    f64   seconds;
    bool  mocked;
} VisionReply;

/* Main thread: the active provider + the vision model (settings). */
bool vision_target_get(VisionTarget *t, char *why, size_t wn);

/* `kind` names the canned answer when UW_VISION_MOCK=<file.json> is set ({"overview": {...}, "inspect": "...", ...}). */
bool vision_ask(const VisionTarget *t, const char *kind, const char *system, const char *user_text, const VisionImg *imgs, int n,
                bool json, int max_tokens, HttpCancel *cancel, VisionReply *out, char *err, size_t errn);
void vision_reply_free(VisionReply *r);

char        *vision_base64(const u8 *p, size_t n);          /* uw_alloc'ed */
size_t       vision_utf8_prefix(const char *s, size_t max_bytes);   /* longest prefix <= max_bytes on a character boundary */
char        *vision_utf8_clean(const char *s);              /* invalid UTF-8 bytes -> '?' (uw_alloc'ed) */
yyjson_doc  *vision_parse_json(const char *text);           /* first JSON object in a reply (``` fences tolerated) */
/* The request body (exposed for tests). */
char        *vision_request_body(const char *model, const char *system, const char *user_text, const VisionImg *imgs, int n,
                                 bool json, int max_tokens);

#endif
