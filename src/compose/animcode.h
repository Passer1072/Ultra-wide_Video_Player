/* Custom layer animation: a few lines of Lua that run for a layer on every frame, after its built-in animation
 * (keyframes, entrance, loop). The code reads and changes x, y, scale, rotation, opacity from the time - anything
 * the built-in animations cannot do (orbits, bounces, shakes, staggered pulses, motion driven by a formula).
 * It is a pure function of time: scrubbing, looping and exporting give the same picture. Runs in its own small
 * sandbox (math / string / table only, an instruction limit per call). Main thread only. */
#pragma once
#include "anim.h"

#define ANIMCODE_MAX 8000

bool        animcode_check(const char *code, char *err, size_t errn);    /* compiles and runs it at a few times */
/* code: interned (UwLayer.anim_code). A failing code is skipped until it changes. */
void        animcode_apply(const char *code, const UwLayer *l, f64 timeline_t, f64 free_t, i64 iteration, LayerEval *o);
const char *animcode_error(const char *code);
const char *animcode_guide(void);
bool  animcode_is_full(const char *code);        /* a complete chunk ("return function(...) ... end") */
char *animcode_full_source(const char *code);    /* uw_alloc'ed: the prelude, the wrapper and the code, runnable as it is */
