/*
 * AI conversations ("会话"): several conversations kept side by side, persisted in
 * <settings>\ai_sessions\ (index.json = order + titles, <id>.json = messages).
 * Deep link of a conversation: uw://ai/session/<id> - clicking it opens the conversation; citing it in a
 * message gives the assistant that conversation as context.
 */
#ifndef UW_AI_SESSIONS_H
#define UW_AI_SESSIONS_H

#include "../base/base.h"

typedef struct AiSessionInfo {
    char id[24];
    char title[64];
    i64  created, updated;     /* unix seconds */
    int  messages;
    bool manual_title;         /* renamed by the user: no automatic title */
    char *mem;                 /* in-memory storage (persist = false) */
} AiSessionInfo;

void ai_sessions_init(bool persist);            /* after ai_init; persist=false: memory only (screenshots) */
void ai_sessions_shutdown(void);                /* saves the current conversation */
void ai_sessions_tick(void);                    /* every frame: saves when the conversation changed and the AI is idle */

int         ai_sessions_list(const AiSessionInfo **out);
const char *ai_sessions_current(void);
const AiSessionInfo *ai_sessions_find(const char *id);
const char *ai_sessions_new(void);              /* saves the current one, opens an empty one at the top */
bool        ai_sessions_open(const char *id);
bool        ai_sessions_delete(const char *id);
bool        ai_sessions_rename(const char *id, const char *title);
const char *ai_sessions_duplicate(const char *id);   /* copy below the original */
bool        ai_sessions_move(const char *id, int new_index);
char       *ai_sessions_link(const char *id);        /* "uw://ai/session/<id>" (uw_alloc'ed) */
char       *ai_sessions_transcript(const char *id, int max_chars);   /* plain text for citing (uw_alloc'ed) */
/* Appends the transcripts of conversations cited in `text` (uw://ai/session/<id>); NULL if none. */
char       *ai_sessions_citations(const char *text);
void        ai_sessions_register_api(void);

#endif
