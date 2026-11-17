/*
 * The three faces of the application: the start page, the play mode and the editor. One runs at a time in its own
 * window; a running mode asks for another one with app_switch() and closes its window, main() then starts it.
 */
#ifndef UW_APP_MODE_H
#define UW_APP_MODE_H

#include "../base/base.h"

typedef enum AppMode { APP_QUIT, APP_HOME, APP_PLAYER, APP_EDITOR } AppMode;

void    app_switch(AppMode next, const char *path);     /* path: file to open there (NULL = none) */
AppMode app_take_switch(char *path, size_t n);           /* APP_QUIT when nothing was requested */

/* Start page: "播放模式 / 编辑模式", recent files. */
int home_run(const char *file);     /* file: a project opened directly - the page asks 编辑 / 播放 for it */
int home_shot(int w, int h, f32 scale, bool dark, const char *out);

/* Play mode: playlist + transport + fullscreen. files are added to the playlist and the first one is played.
   auto_fullscreen: go fullscreen right away when an exhibition (ultra-wide) display is attached. */
int player_ui_run(char **files, int nfiles, bool auto_fullscreen);
int player_ui_autoplay(void);       /* --autoplay: 开机自动播放 (settings autoplay_*) */
int player_ui_shot(char **files, int nfiles, int w, int h, f32 scale, bool dark, const char *out);

#endif
