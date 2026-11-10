/*
 * AI agent: OpenAI-compatible chat completions with tool calling. Tools = the Command API.
 * Network runs on a worker thread; tools execute on the main thread (ai_update each frame).
 */
#ifndef UW_AGENT_H
#define UW_AGENT_H

#include "../base/base.h"
#include "../app/settings.h"

typedef enum AiCallState { CALL_PENDING, CALL_OK, CALL_ERROR, CALL_CONFIRM, CALL_DENIED, CALL_SKIPPED } AiCallState;

typedef struct AiCall {
    char id[96];
    char name[64];
    char *args;
    char *result;
    AiCallState state;
    bool expanded;
} AiCall;

typedef enum AiRole { AI_USER, AI_ASSISTANT, AI_NOTICE } AiRole;

typedef struct AiMsg {
    AiRole role;
    char  *content;          /* shown text (user / assistant / notice)        */
    char  *api_content;      /* user: text + editor context sent to the model  */
    char  *reasoning;        /* assistant reasoning_content (must be resent)   */
    AiCall *calls;           /* vec                                           */
    int    turn;
    bool   error;
    bool   show_reasoning;
} AiMsg;

typedef enum AiState { AI_IDLE, AI_REQUESTING, AI_TOOLS, AI_CONFIRM } AiState;

typedef struct AiStreamView {          /* snapshot of the in-flight response for the UI */
    char *content;
    char *reasoning;
    int   ncalls;
    char  call_names[16][64];
} AiStreamView;

void  ai_init(const char *assets_dir);
void  ai_shutdown(void);
void  ai_update(void);                         /* main thread, every frame */
bool  ai_send(const char *text);
void  ai_stop(void);
void  ai_new_chat(void);                       /* clear the conversation (sessions: ai_sessions_new) */
/* Conversation persistence (ai_sessions.c). */
char *ai_conversation_json(void);              /* uw_alloc'ed */
bool  ai_conversation_load(const char *json, size_t n);
u32   ai_conversation_sig(void);               /* changes whenever the conversation does */
void  ai_retry(void);
void  ai_confirm(int msg_index, int call_index, bool allow);
void  ai_approve_all(void);                    /* allow the pending call and every later one this turn */
int   ai_pending_confirms(void);               /* calls of the latest step still waiting / queued */
bool  ai_busy(void);
AiState ai_state(void);
AiMsg *ai_messages(int *count);
void  ai_stream_view(AiStreamView *v);        /* caller frees content/reasoning */
void  ai_free_stream_view(AiStreamView *v);
const AiProvider *ai_provider(void);
bool  ai_ready(char *why, size_t n);           /* provider + key configured */
bool  ai_can_undo_turn(int turn);
void  ai_undo_turn(int turn);
void  ai_usage(i64 *prompt, i64 *completion, i64 *cache_hit);
const char *ai_friendly_name(const char *cmd);  /* Chinese label of a tool */

/* Provider test / model list (async). */
void  ai_test_start(const AiProvider *p, bool list_models);
bool  ai_test_poll(bool *ok, char *msg, size_t n, char models[16][96], int *nmodels);

/* Headless run for tests: sends `prompt`, runs until idle, prints the transcript. */
int   ai_run_headless(const char *prompt, int auto_confirm);

void ai_debug_push(bool user, const char *text);   /* screenshots / UI tests */
void ai_panel_show_sessions(bool on);               /* ai_panel.c: conversation list instead of messages */

#endif
