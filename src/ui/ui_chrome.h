/* Window chrome: custom title bar with app identity, toolbar slot and caption buttons. */
#ifndef UW_UI_CHROME_H
#define UW_UI_CHROME_H

#include "ui.h"

#define UI_TITLEBAR_H 42.0f

bool ui_chrome_init(const char *assets_dir);
void ui_chrome_shutdown(void);
ID3D11ShaderResourceView *ui_app_icon(void);

/* Draws the title bar. `toolbar` declares the middle content (may be NULL). */
void ui_titlebar(UwWindow *win, const char *subtitle, bool dirty, void (*toolbar)(void *), void *user);

#endif
