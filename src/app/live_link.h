/* Live preview link (局域网联调预览): a second UltraWall on the display machine - the preview end - shows what the
 * editing end is doing, in real time, at full quality.
 *
 * The preview end renders the project itself (no video stream): on connect the editing end sends the project as one
 * package with its media, afterwards only what changes - the project description after an edit, the play state and
 * time, whether the venue adjustment page is open, its scene and the geometry being tried. Geometry edited on the
 * preview end's adjustment page travels back the same way. One TCP connection, started with a pairing code. */
#ifndef UW_LIVE_LINK_H
#define UW_LIVE_LINK_H

#include "../base/base.h"

#define LIVE_LINK_PORT 47800

void live_link_request_host(void);            /* command line --live-preview: become the preview end once the editor is up */
bool live_link_host_requested(void);
bool live_link_host_start(void);              /* preview end: listen and show the waiting page */
bool live_link_is_host(void);
bool live_link_connected(void);
bool live_link_connect(const char *ip, const char *code);   /* editing end */
void live_link_disconnect(void);
void live_link_shutdown(void);

void live_link_update(f64 now);               /* main thread, every frame */
bool live_link_wants_frame(void);

void live_link_open_dialog(void);             /* editing end: "联调预览" */
void live_link_dialog(void);
void live_link_host_overlay(int w, int h);    /* preview end: waiting card / status, inside the venue adjust root */

#endif
