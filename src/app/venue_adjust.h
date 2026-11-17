/* Venue adjustment mode (场地调整模式): fullscreen page for the canvas resolution, wall / zone boundaries, safe
   margin and the output display, with a floating debug panel. Lives inside the editor window. */
#ifndef UW_VENUE_ADJUST_H
#define UW_VENUE_ADJUST_H

#include "../base/base.h"

void venue_adjust_open(void);
void venue_adjust_open_corners(void);        /* straight to the "corners and correction" tab */
void venue_adjust_cancel(void);              /* leave without applying */
bool venue_adjust_active(void);
bool venue_adjust_build(int w, int h);       /* replaces the editor layout while active; false = just left */
void venue_adjust_prepare(void);             /* before the UI of a frame: off-screen pictures the page needs */

/* Live preview link (live_link.c). The preview end shows this page all the time: as a plain fullscreen picture
   (lines = false) or as the adjustment page (lines = true) when the editing end has it open. */
void venue_adjust_present(bool lines);
bool venue_adjust_pattern(void);             /* true = test picture, false = the project (video scene) */
void venue_adjust_set_pattern(bool pattern);

#endif
