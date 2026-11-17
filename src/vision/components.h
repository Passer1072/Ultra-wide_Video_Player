/*
 * Local AI components (speech recognition, text recognition and the ONNX runtime they need): a pinned list of files,
 * each with mirrors and a SHA-256. Installed into %LOCALAPPDATA%\UltraWall\components\<id>\ (the runtime also ships
 * next to the program). Downloads resume, fall back to the next mirror or the official .tar.bz2 package, and are
 * verified before use; DLLs are verified again right before they are loaded. Nothing relies on system-provided OCR / ASR.
 */
#ifndef UW_COMPONENTS_H
#define UW_COMPONENTS_H

#include "../base/base.h"

typedef enum CompId { COMP_RUNTIME, COMP_ASR, COMP_OCR, COMP_MATTING, COMP_COUNT } CompId;
typedef enum CompStatus { COMP_MISSING, COMP_PARTIAL, COMP_READY } CompStatus;

typedef struct CompView {             /* for the settings page */
    const char *id, *title, *desc, *license, *license_url, *source;
    i64  total_bytes, installed_bytes;
    CompStatus status;
    bool bundled;                     /* found next to the program (shipped in the package) */
    bool busy;                        /* installing / verifying */
    f32  progress;                    /* 0..1 while busy */
    char message[160];                /* progress text or the last result */
    bool last_ok;
} CompView;

void        comp_view(CompId c, CompView *v);
CompStatus  comp_status(CompId c);
bool        comp_ready(CompId c);
/* Installed file of a component (component folder first, then next to the program). */
bool        comp_file(CompId c, const char *name, char *out, size_t n);
char       *comp_dir(CompId c);                     /* uw_alloc'ed, created */

/* Background work (one at a time per component); progress through comp_view. */
bool        comp_install_start(CompId c);           /* download the missing files */
bool        comp_import_start(CompId c, const char *path);   /* a folder or a .tar.bz2 the user downloaded */
bool        comp_verify_start(CompId c);            /* full SHA-256 check */
void        comp_cancel(CompId c);
bool        comp_delete(CompId c, char *err, size_t n);
void        comp_shutdown(void);                    /* waits for / cancels background work */

/* Blocking variants (command line, tests). */
bool        comp_install_blocking(CompId c, bool verbose, char *err, size_t n);
bool        comp_verify_blocking(CompId c, char *err, size_t n);

/* The runtime DLLs, SHA-256 checked, loaded once (any thread). Returns HMODULEs as void*. */
bool        comp_load_runtime(void **onnxruntime, void **sherpa, char *err, size_t n);

bool        comp_sha256_file(const char *path, char hex[65]);

#endif
