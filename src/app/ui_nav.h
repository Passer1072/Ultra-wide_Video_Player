/*
 * What the user is looking at, and how to get there.
 *
 *  - ui_nav_open("uw://...")      jump to a page / dialog / selection (AI reply buttons, ui_navigate)
 *  - ui_nav_highlight(name)       pulse an outline around a control to point the user at it
 *  - ui_nav_state_json()          full description of the current screen (get_ui_state)
 *  - ui_nav_context_line()        one paragraph appended to every AI request
 *
 * Everything here goes through editor functions - no mouse / keyboard simulation.
 */
#ifndef UW_UI_NAV_H
#define UW_UI_NAV_H

#include "../base/base.h"
#include "yyjson.h"

bool  ui_nav_open(const char *url, char *err, size_t errn);
/* Human label for a uw:// target ("打开设置 › 场地配置"), used when a reply link has no text. */
const char *ui_nav_describe(const char *url);
bool  ui_nav_highlight(const char *name, f64 seconds, char *err, size_t errn);
void  ui_nav_state_json(yyjson_mut_doc *d, yyjson_mut_val *o);
char *ui_nav_context_line(void);          /* uw_alloc'ed */

/* Reference text for the AI system prompt / tool descriptions. */
extern const char *const UI_NAV_TARGETS_HELP;
extern const char *const UI_NAV_HIGHLIGHT_HELP;

#endif
