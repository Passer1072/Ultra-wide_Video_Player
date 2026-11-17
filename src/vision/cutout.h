/* Background removal for pictures (一键去除背景), on this computer.
 *
 *  - colour: for a picture on a plain background (logos, product shots). The background colour is read from the
 *    border, removed by a flood fill from the border, and the edge is softened and cleaned of the old colour.
 *  - ai: a small salient-object model (U²-Net "u2netp", Apache-2.0, 4.7 MB, shipped with the program) for photos,
 *    people and busy backgrounds. Runs on the ONNX Runtime the other local components use.
 *  - auto: colour when the border is one colour, the model otherwise. */
#ifndef UW_CUTOUT_H
#define UW_CUTOUT_H

#include "../base/base.h"

typedef enum CutoutMethod { CUTOUT_AUTO, CUTOUT_COLOR, CUTOUT_AI } CutoutMethod;

typedef struct CutoutInfo {
    CutoutMethod used;
    f32  removed;          /* fraction of the picture that became transparent */
    f32  border_uniform;   /* how much of the border has the background colour (0..1) */
    u8   bg[3];            /* the background colour found (colour method) */
} CutoutInfo;

bool cutout_ai_available(char *why, size_t n);
/* rgba: straight alpha, changed in place. tolerance 0..1 (colour method; 0 = default 0.12). */
bool cutout_run(u8 *rgba, int w, int h, CutoutMethod method, f32 tolerance, CutoutInfo *info, char *err, size_t errn);

#endif
