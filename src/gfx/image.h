#ifndef UW_IMAGE_H
#define UW_IMAGE_H
#include "gfx.h"
bool image_load_rgba(const char *path, int *w, int *h, u8 **rgba);            /* straight alpha */
bool image_load_rgba_mem(const void *data, size_t size, int *w, int *h, u8 **rgba);
void image_premultiply(u8 *rgba, int w, int h);
bool gfx_texture_load(GfxTexture *t, const char *path);                        /* premultiplied */
#endif
