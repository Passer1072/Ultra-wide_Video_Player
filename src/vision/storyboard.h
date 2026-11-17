/* Storyboards for the vision model: numbered, time-coded frame grids (an image grid keeps the order and costs one
   image) plus a few full "hero" frames for detail. Sized so DeepSeek does not shrink them again (~1.3 MP). */
#ifndef UW_STORYBOARD_H
#define UW_STORYBOARD_H

#include "video_scan.h"

#define SB_MAX_PIXELS 1300000

typedef struct SbImage {
    u8  *jpg;
    size_t len;
    int  w, h;
    char name[32];               /* sheet_1.jpg / hero_1.jpg ... */
    char caption[160];           /* what the image shows (for the prompt) */
} SbImage;

/* Grid sheets of the dossier's frames (numbered #1.. in time order) and hero frames. Writes the JPEGs into `dir`
   when given. Returns the number of images (vec in *out, free with sb_free). */
int  sb_build(VsReader *rd, const VsResult *r, const char *dir, SbImage **out, VsProgress cb, void *user, volatile long *cancel);
/* One sheet of arbitrary times (inspect_video). label_from = number of the first tile. */
bool sb_sheet(VsReader *rd, const f64 *times, int n, int label_from, f32 aspect, SbImage *out, volatile long *cancel);
/* A single large frame (reading small text): fits ~1.3 MP. */
bool sb_frame(VsReader *rd, f64 t, f32 aspect, SbImage *out);
void sb_free(SbImage *imgs);         /* vec */
void sb_image_free(SbImage *im);
bool sb_encode_jpg(const u8 *rgba, int w, int h, int quality, SbImage *out);

/* Width of one storyboard tile for this picture aspect (how much a frame is shrunk). */
int  sb_tile_width(f32 aspect);

/* "#1=3.3s  #2=15.2s ..." for the prompt */
char *sb_frame_table(const VsResult *r);

/* small bitmap font for labels: digits, '#', ':', '.', '-', ' ' (scale >= 1) */
void sb_draw_label(u8 *rgba, int w, int h, int x, int y, const char *text, int scale, u32 rgb);

#endif
