/* Layer animation evaluation: pure function of timeline time. */
#ifndef UW_ANIM_H
#define UW_ANIM_H

#include "../project/project.h"

typedef struct LayerEval {
    bool visible;
    f32  x, y, scale, rotation, opacity;
    f32  reveal;          /* typewriter progress 0..1 (1 = all), -1 = no typewriter */
    f32  shine;           /* shine band position 0..1 across the layer, <0 = off */
    f32  marquee;         /* marquee scroll offset in px */
    f32  blur;            /* 0..1 blur-in amount (rendered as softness) */
    f64  local_t;         /* seconds since the layer started */
} LayerEval;

/* iteration: playlist loop index (entrance animations of whole-timeline layers play only on iteration 0). */
void anim_eval(const UwProject *p, const UwLayer *l, f64 t, i64 iteration, LayerEval *out);
/* Clock for loop animations and procedural effects (< 0: use the timeline time). The compositor sets it to
   a time that keeps running through playlist loops, so side-wall motion never jumps when the video restarts. */
void anim_set_free_time(f64 t);
f64  anim_free_time(f64 timeline_t);
f32  anim_ease(UwEase e, f32 t);
f32  anim_key_value(const UwKey *keys, f64 t, f32 fallback);

#endif
