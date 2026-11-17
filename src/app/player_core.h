/*
 * Player core: everything a player needs that has nothing to do with its window - the loaded project, the playback
 * engine, the compositor and (later) the interactive runtime. Shared by the bare output window (exhibition mode,
 * --play, the editor's F5 preview) and the play-mode application.
 */
#ifndef UW_PLAYER_CORE_H
#define UW_PLAYER_CORE_H

#include "player_app.h"
#include "../gfx/gfx.h"
#include "../compose/compose.h"
#include "../engine/playback.h"
#include "../platform/window.h"

typedef struct PlayerCore {
    UwProject *proj;
    bool  owns_project;          /* freed when replaced / on shutdown */
    void *package;               /* UwPackage the project's blobs come from (may be NULL) */
    bool  owns_package;
    char  path[260];
    Playback *pb;
    Composer *comp;
    GfxTarget canvas;
    bool  audio;
    char  audio_device[256];
    bool  standby, test_pattern;
    f32   standby_fade;
    UwRect dst;                  /* where the canvas was presented last (target px) */
    UwRect src;                  /* canvas region that was shown there (canvas px) */
    struct Interact *ix;         /* interactive scripts of the project (NULL when it has none) */
} PlayerCore;

void player_core_init(PlayerCore *c, bool audio, const char *audio_device);
void player_core_shutdown(PlayerCore *c);

/* Replace what is playing. owns = the core frees project / package later. Starts playback. */
void player_core_set_project(PlayerCore *c, UwProject *p, const char *path, void *pkg, bool owns);
/* Load a .uwv / .json / media file and play it. */
bool player_core_load(PlayerCore *c, const char *path, char *err, size_t errn);
void player_core_unload(PlayerCore *c);
bool player_core_loaded(const PlayerCore *c);

/* Advance playback and compose the current frame into c->canvas. mips: the canvas will be shown scaled down. */
void player_core_compose(PlayerCore *c, bool mips);
/* Draw the canvas letterboxed into `area` of an 8-bit target (plus the standby fade). view = canvas region to show
   (NULL: all of it). Records dst / src for pointer mapping. */
void player_core_present(PlayerCore *c, ID3D11RenderTargetView *rtv, int rt_w, int rt_h, UwRect area, const UwRect *view);
/* Target px -> canvas px through the last presentation. false when outside the picture. */
bool player_core_to_canvas(const PlayerCore *c, f32 x, f32 y, f32 *cx, f32 *cy);

/* Transport: play / pause / seek / volume / standby / test pattern / load. PCMD_QUIT is the shell's business. */
void player_core_command(PlayerCore *c, PlayerCmd cmd, f64 value, const char *str);
/* Transport keys (space, arrows, PgUp/PgDn, Home, M, B, T). true when the key was used. */
bool player_core_key(PlayerCore *c, const UwEvent *e);
/* Touch / mouse on the presented picture (target px). phase 0 down 1 move 2 up 3 cancel; id 0 = mouse.
   Returns true when an interactive component took it. */
bool player_core_pointer(PlayerCore *c, int id, int phase, f32 x, f32 y);
bool player_core_interactive(const PlayerCore *c);

#endif
