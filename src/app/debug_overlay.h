/*
 * Developer statistics: UI frame rate and phase timings, canvas composition cost (CPU / GPU), every open
 * video (decoder, decode / display frame rates, queues), playback clock, memory. Shown as an overlay
 * (F12) and returned by the get_debug_stats command.
 */
#ifndef UW_DEBUG_OVERLAY_H
#define UW_DEBUG_OVERLAY_H

#include "../base/base.h"
#include "yyjson.h"

void debug_tick(f64 now);                 /* every frame (before_ui): per-second rates */
void debug_overlay_toggle(void);
void debug_overlay_set(bool on);
bool debug_overlay_open(void);
void debug_overlay_build(void);           /* floating panel; call at the end of the editor layout */
void debug_stats_json(yyjson_mut_doc *d, yyjson_mut_val *o);

#endif
