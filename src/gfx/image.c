#define STB_IMAGE_IMPLEMENTATION
#define STBI_WINDOWS_UTF8
#define STBI_NO_PSD
#define STBI_NO_PIC
#define STBI_NO_PNM
#include "stb_image.h"
#include "image.h"

bool image_load_rgba(const char *path, int *w, int *h, u8 **rgba) {
    *rgba = NULL;
    int n;
    unsigned char *px = stbi_load(path, w, h, &n, 4);
    if (!px) return false;
    size_t sz = (size_t)*w * (size_t)*h * 4;
    *rgba = (u8 *)uw_alloc(sz);
    memcpy(*rgba, px, sz);
    stbi_image_free(px);
    return true;
}

bool image_load_rgba_mem(const void *data, size_t size, int *w, int *h, u8 **rgba) {
    *rgba = NULL;
    int n;
    unsigned char *px = stbi_load_from_memory((const stbi_uc *)data, (int)size, w, h, &n, 4);
    if (!px) return false;
    size_t sz = (size_t)*w * (size_t)*h * 4;
    *rgba = (u8 *)uw_alloc(sz);
    memcpy(*rgba, px, sz);
    stbi_image_free(px);
    return true;
}

void image_premultiply(u8 *rgba, int w, int h) {
    size_t n = (size_t)w * (size_t)h;
    for (size_t i = 0; i < n; i++) {
        u8 *p = rgba + i * 4;
        u32 a = p[3];
        p[0] = (u8)((p[0] * a + 127) / 255);
        p[1] = (u8)((p[1] * a + 127) / 255);
        p[2] = (u8)((p[2] * a + 127) / 255);
    }
}

bool gfx_texture_load(GfxTexture *t, const char *path) {
    int w, h;
    u8 *px;
    if (!image_load_rgba(path, &w, &h, &px)) return false;
    image_premultiply(px, w, h);
    bool ok = gfx_texture_create_rgba8(t, w, h, px, w * 4, false);
    uw_free(px);
    return ok;
}
