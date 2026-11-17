/*
 * Command API: every operation the editor exposes to the AI agent, the LAN remote and scripts.
 * A command = { name, group, flags, Chinese description, JSON-Schema of its arguments, handler }.
 * Mutating commands run as one undo step (or inside an AI transaction).
 */
#ifndef UW_API_H
#define UW_API_H

#include "../base/base.h"
#include "yyjson.h"

enum {
    API_READ    = 1,      /* does not modify anything                      */
    API_DANGER  = 2,      /* AI must ask the user before running it         */
    API_MEDIA   = 4,      /* changes media / playlist (playback rebuild)    */
    API_UI      = 8,      /* opens dialogs or needs the editor window       */
    API_REMOTE  = 16,     /* allowed from the LAN remote                    */
};

typedef struct ApiCall {
    yyjson_val     *args;      /* object (may be NULL)                 */
    yyjson_mut_doc *doc;       /* result document                      */
    yyjson_mut_val *out;       /* result object (add fields to it)     */
    char            err[512];
} ApiCall;

typedef bool (*ApiFn)(ApiCall *c);

/* Long-running commands (video analysis, asking the vision model): they run a little every frame so the editor
   stays responsive. The work itself goes to a worker thread; step() may also do short GPU work on the main thread. */
typedef struct ApiAsync {
    void *(*start)(ApiCall *c);                              /* main thread: check args, snapshot inputs (NULL + api_fail) */
    bool  (*step)(void *job, char *progress, size_t n);      /* main thread, every frame: true when finished */
    bool  (*finish)(void *job, ApiCall *c);                  /* main thread: write the outputs (or api_fail); frees the job */
    void  (*cancel)(void *job);                              /* any time: stop soon (step then finishes) */
} ApiAsync;

typedef struct ApiCmd {
    const char *name;
    const char *group;
    int         flags;
    const char *desc;
    const char *schema;        /* JSON-Schema of parameters ("{...}") or NULL for none */
    ApiFn       fn;            /* NULL for async commands */
    const ApiAsync *async;     /* optional: long-running command (must be API_READ) */
} ApiCmd;

/* Running a command step by step (the AI agent). Synchronous commands finish inside api_job_start. */
typedef struct ApiJob ApiJob;
ApiJob *api_job_start(const char *name, const char *args_json);
bool    api_job_step(ApiJob *j, char *progress, size_t n);     /* true when finished */
char   *api_job_result(ApiJob *j);                             /* malloc'ed JSON (as api_exec_json); frees the job */
void    api_job_cancel(ApiJob *j);

void          api_init(void);
int           api_count(void);
const ApiCmd *api_get(int i);
const ApiCmd *api_find(const char *name);

/* Execute; returns a malloc'ed JSON string {"ok":true,...} or {"ok":false,"error":"..."}. */
char *api_exec_json(const char *name, const char *args_json);
bool  api_exec(const char *name, yyjson_val *args, yyjson_mut_doc *doc, yyjson_mut_val **result, char *err, size_t errn);

/* OpenAI-compatible "tools" array (malloc'ed JSON). flags_exclude filters commands out. */
char *api_tools_json(int flags_exclude);
/* Markdown reference of all commands (docs). */
char *api_reference_markdown(void);

/* Run a script: JSON array of {"cmd": name, "args": {...}}; prints results. Returns failures. */
int   api_run_script(const char *path);

/* helpers for command implementations */
const char *api_str(ApiCall *c, const char *key);
f64   api_num(ApiCall *c, const char *key, f64 def);
bool  api_has(ApiCall *c, const char *key);
bool  api_bool(ApiCall *c, const char *key, bool def);
yyjson_val *api_val(ApiCall *c, const char *key);
bool  api_fail(ApiCall *c, const char *fmt, ...);

/* registration (api_cmds.c) */
void  api_register_all(void);
void  api_register(const ApiCmd *cmds, int n);

#endif
