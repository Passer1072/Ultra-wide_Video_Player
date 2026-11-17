#include "storyboard.h"
#include "stb_image_write.h"
#include <math.h>

/* ---- label font (5 x 7) ---------------------------------------------------------------------------------------- */
static const struct { char c; u8 rows[7]; } k_glyphs[] = {
    { '0', { 0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E } }, { '1', { 0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E } },
    { '2', { 0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F } }, { '3', { 0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E } },
    { '4', { 0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02 } }, { '5', { 0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E } },
    { '6', { 0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E } }, { '7', { 0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08 } },
    { '8', { 0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E } }, { '9', { 0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C } },
    { '#', { 0x0A, 0x0A, 0x1F, 0x0A, 0x1F, 0x0A, 0x0A } }, { ':', { 0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00 } },
    { '.', { 0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C } }, { '-', { 0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00 } },
    { 's', { 0x00, 0x00, 0x0E, 0x10, 0x0E, 0x01, 0x1E } }, { ' ', { 0 } },
};

void sb_draw_label(u8 *rgba, int w, int h, int x, int y, const char *text, int scale, u32 rgb) {
    u8 cr = (u8)(rgb >> 16), cg = (u8)(rgb >> 8), cb = (u8)rgb;
    for (const char *p = text; *p; p++) {
        const u8 *rows = NULL;
        for (size_t g = 0; g < UW_ARRAY_COUNT(k_glyphs); g++) if (k_glyphs[g].c == *p) rows = k_glyphs[g].rows;
        if (rows)
            for (int ry = 0; ry < 7; ry++)
                for (int rx = 0; rx < 5; rx++) {
                    if (!(rows[ry] & (0x10 >> rx))) continue;
                    for (int sy = 0; sy < scale; sy++)
                        for (int sx = 0; sx < scale; sx++) {
                            int px = x + rx * scale + sx, py = y + ry * scale + sy;
                            if (px < 0 || py < 0 || px >= w || py >= h) continue;
                            u8 *d = rgba + ((size_t)py * w + px) * 4;
                            d[0] = cr; d[1] = cg; d[2] = cb; d[3] = 255;
                        }
                }
        x += 6 * scale;
    }
}

/* ---- jpeg ------------------------------------------------------------------------------------------------------ */
typedef struct JpgBuf { u8 *p; size_t n, cap; } JpgBuf;
static void jpg_write(void *ctx, void *data, int size) {
    JpgBuf *b = (JpgBuf *)ctx;
    if (b->n + (size_t)size > b->cap) {
        b->cap = UW_MAX(b->cap * 2, b->n + (size_t)size + 65536);
        b->p = (u8 *)uw_realloc(b->p, b->cap);
    }
    memcpy(b->p + b->n, data, (size_t)size);
    b->n += (size_t)size;
}

bool sb_encode_jpg(const u8 *rgba, int w, int h, int quality, SbImage *out) {
    JpgBuf b = { 0 };
    if (!stbi_write_jpg_to_func(jpg_write, &b, w, h, 4, rgba, quality)) { uw_free(b.p); return false; }
    out->jpg = b.p;
    out->len = b.n;
    out->w = w;
    out->h = h;
    return true;
}

void sb_image_free(SbImage *im) { if (im) { uw_free(im->jpg); im->jpg = NULL; im->len = 0; } }
void sb_free(SbImage *imgs) {
    for (size_t i = 0; i < uw_vec_len(imgs); i++) sb_image_free(&imgs[i]);
    uw_vec_free(imgs);
}

/* ---- layout ---------------------------------------------------------------------------------------------------- */
#define SB_LABEL_H 28

typedef struct Grid { int cols, rows, tw, th; } Grid;

static int per_sheet_for(f32 aspect) { return aspect <= 2.0f ? 9 : aspect <= 3.0f ? 8 : 6; }

/* biggest tiles for `count` frames within SB_MAX_PIXELS and 2048 px per side */
static Grid grid_for(int count, f32 aspect) {
    Grid best = { 1, count, 64, 36 };
    int bw = 0;
    for (int cols = 1; cols <= count; cols++) {
        int rows = (count + cols - 1) / cols;
        f64 a = (f64)cols * rows / aspect, b = (f64)cols * rows * SB_LABEL_H, c = -(f64)SB_MAX_PIXELS;
        int tw = (int)((-b + sqrt(b * b - 4 * a * c)) / (2 * a));
        tw = UW_MIN(tw, 2048 / cols);
        int th = (int)(tw / aspect);
        while (rows * (th + SB_LABEL_H) > 2048 && tw > 32) { tw -= 8; th = (int)(tw / aspect); }
        if (tw > bw) { bw = tw; best.cols = cols; best.rows = rows; best.tw = tw & ~1; best.th = th & ~1; }
    }
    return best;
}

int sb_tile_width(f32 aspect) {
    aspect = UW_MAX(aspect, 0.2f);
    return grid_for(per_sheet_for(aspect), aspect).tw;
}

static void timecode(f64 t, char *out, size_t n) {
    int m = (int)(t / 60);
    snprintf(out, n, "%02d:%04.1f", m, t - m * 60);
}

static void paste_fit(u8 *dst, int dw, int dh, int x, int y, int bw, int bh, const u8 *src, int sw, int sh) {
    f64 sc = UW_MIN((f64)bw / sw, (f64)bh / sh);
    int w = UW_MAX(1, (int)(sw * sc)), h = UW_MAX(1, (int)(sh * sc));
    u8 *tmp = (u8 *)uw_alloc((size_t)w * h * 4);
    vs_resize_rgba(src, sw, sh, sw * 4, tmp, w, h);
    int ox = x + (bw - w) / 2, oy = y + (bh - h) / 2;
    for (int yy = 0; yy < h; yy++) {
        if (oy + yy < 0 || oy + yy >= dh) continue;
        int x0 = UW_MAX(0, ox), x1 = UW_MIN(dw, ox + w);
        if (x1 > x0) memcpy(dst + ((size_t)(oy + yy) * dw + x0) * 4, tmp + ((size_t)yy * w + (x0 - ox)) * 4, (size_t)(x1 - x0) * 4);
    }
    uw_free(tmp);
}

static void fill_black(u8 *px, size_t n) { for (size_t i = 0; i < n; i++) { px[i * 4] = px[i * 4 + 1] = px[i * 4 + 2] = 0; px[i * 4 + 3] = 255; } }

bool sb_sheet(VsReader *rd, const f64 *times, int n, int label_from, f32 aspect, SbImage *out, volatile long *cancel) {
    memset(out, 0, sizeof *out);
    if (n <= 0) return false;
    Grid g = grid_for(n, UW_MAX(aspect, 0.2f));
    int rows = (n + g.cols - 1) / g.cols;
    int W = g.cols * g.tw, H = rows * (g.th + SB_LABEL_H);
    u8 *px = (u8 *)uw_alloc((size_t)W * H * 4);
    fill_black(px, (size_t)W * H);
    for (int i = 0; i < n; i++) {
        if (cancel && *cancel) { uw_free(px); return false; }
        int x = (i % g.cols) * g.tw, y = (i / g.cols) * (g.th + SB_LABEL_H);
        u8 *fr = NULL;
        int fw, fh;
        if (vs_reader_grab(rd, times[i], g.tw, g.th, &fr, &fw, &fh)) {
            paste_fit(px, W, H, x, y, g.tw, g.th, fr, fw, fh);
            uw_free(fr);
        }
        char tc[24], lab[48];
        timecode(times[i], tc, sizeof tc);
        snprintf(lab, sizeof lab, "#%02d %s", label_from + i, tc);
        sb_draw_label(px, W, H, x + 6, y + g.th + 4, lab, 3, 0xFFFFFF);
    }
    bool ok = sb_encode_jpg(px, W, H, 85, out);
    uw_free(px);
    return ok;
}

bool sb_frame(VsReader *rd, f64 t, f32 aspect, SbImage *out) {
    memset(out, 0, sizeof *out);
    aspect = UW_MAX(aspect, 0.2f);
    int w = (int)sqrt(SB_MAX_PIXELS * aspect), h = (int)(w / aspect);
    if (w > 4096) { w = 4096; h = (int)(w / aspect); }
    if (h > 4096) { h = 4096; w = (int)(h * aspect); }
    u8 *fr = NULL;
    int fw, fh;
    if (!vs_reader_grab(rd, t, w, h, &fr, &fw, &fh)) return false;
    bool ok = sb_encode_jpg(fr, fw, fh, 88, out);
    uw_free(fr);
    return ok;
}

static void save(const char *dir, SbImage *im) {
    if (!dir) return;
    char *p = uw_path_join(dir, im->name);
    uw_write_file(p, im->jpg, im->len);
    uw_free(p);
}

int sb_build(VsReader *rd, const VsResult *r, const char *dir, SbImage **out, VsProgress cb, void *user, volatile long *cancel) {
    *out = NULL;
    int np = (int)uw_vec_len(r->picks);
    if (np == 0) return 0;
    f32 aspect = r->height > 0 ? (f32)r->width / (f32)r->height : 16.0f / 9.0f;
    int per = per_sheet_for(aspect);
    if (dir) uw_mkdirs(dir);
    int sheets = (np + per - 1) / per;
    int total_steps = sheets + 3, step = 0;
    for (int s = 0; s < sheets; s++) {
        if (cancel && *cancel) break;
        int a = s * per, n = UW_MIN(per, np - a);
        f64 *ts = (f64 *)uw_alloc(sizeof(f64) * (size_t)n);
        for (int i = 0; i < n; i++) ts[i] = r->picks[a + i].t;
        SbImage im;
        if (sb_sheet(rd, ts, n, a + 1, aspect, &im, cancel)) {
            snprintf(im.name, sizeof im.name, "sheet_%d.jpg", s + 1);
            snprintf(im.caption, sizeof im.caption, "故事板 %d：画面 #%d–#%d", s + 1, a + 1, a + n);
            save(dir, &im);
            uw_vec_push(*out, im);
        }
        uw_free(ts);
        if (cb) cb(user, (f32)++step / total_steps, "制作故事板");
    }
    int h = 0;
    for (int i = 0; i < np && !(cancel && *cancel); i++) {
        if (!r->picks[i].hero) continue;
        SbImage im;
        if (sb_frame(rd, r->picks[i].t, aspect, &im)) {
            h++;
            snprintf(im.name, sizeof im.name, "hero_%d.jpg", h);
            char tc[24];
            timecode(r->picks[i].t, tc, sizeof tc);
            snprintf(im.caption, sizeof im.caption, "高清单帧：画面 #%d（%s）", i + 1, tc);
            save(dir, &im);
            uw_vec_push(*out, im);
        }
        if (cb) cb(user, (f32)++step / total_steps, "制作故事板");
    }
    return (int)uw_vec_len(*out);
}

char *sb_frame_table(const VsResult *r) {
    UwStr s = { 0 };
    for (size_t i = 0; i < uw_vec_len(r->picks); i++) uw_str_appendf(&s, "%s#%d=%.1fs", i ? "  " : "", (int)i + 1, r->picks[i].t);
    return s.ptr ? s.ptr : uw_strdup("");
}
