/* Custom effects: the HLSL source of a wall effect, editable by the user and the assistant.
 *
 * A background or an effect layer may carry `fx_code` (an interned string). It replaces the built-in effect: the
 * code is the body of the effect - statements that set `col` (and optionally `alpha`) from the same inputs the
 * built-in effects use - wrapped into the pixel shader of shaders/fx_ps.hlsl and compiled at run time. The source
 * of every built-in effect is available in the same form, as a starting point. */
#pragma once
#include "../base/base.h"

struct ID3D11PixelShader;

#define FXCODE_MAX 32000   /* bytes of source */

/* What a piece of code is for. An effect draws a region's background / an effect layer; a transition mixes the whole
   canvas of the outgoing clip (A) into the whole canvas of the incoming one (B). The functions without _kind are
   for effects. */
typedef enum FxKind { FXK_EFFECT, FXK_TRANSITION } FxKind;
bool        fxcode_check_kind(FxKind k, const char *code, char *err, size_t errn);
struct ID3D11PixelShader *fxcode_shader_kind(FxKind k, const char *code);
char       *fxcode_builtin_source_kind(FxKind k, int mode);
const char *fxcode_guide_kind(FxKind k);
/* built-in transitions */
int         fxcode_transition_count(void);
const char *fxcode_transition_name(int i);          /* "dissolve", "wipe_right", ... */
const char *fxcode_transition_title(int i);         /* "整体淡化", ... */
int         fxcode_transition_find(const char *name);   /* -1 */

/* Compiles only (no GPU needed). err gets "行 12: ..." messages relative to the user's code. */
bool        fxcode_check(const char *code, char *err, size_t errn);
/* The shader for an interned code pointer (compiled once, cached); NULL when it does not compile. */
struct ID3D11PixelShader *fxcode_shader(const char *code);
const char *fxcode_error(const char *code);         /* "" when fine / not compiled yet */
/* A built-in effect as editable code (uw_free); NULL when it has none (ambient). */
char       *fxcode_builtin_source(int effect);
const char *fxcode_guide(void);                     /* how to write one: inputs, helpers, rules */
void        fxcode_shutdown(void);

/* complete shaders (src/compose/fxcode.c): full sources handed out to the assistant and taken back as they are */
bool  fxcode_is_full(const char *code);
char *fxcode_full_source_kind(FxKind kind, const char *code, int effect);   /* uw_alloc'ed; code NULL = built-in `effect` */
struct ID3D11PixelShader *fxcode_create_ps(const char *full, char *err, size_t errn);   /* not cached */
bool  fxcode_check_full(const char *full, char *err, size_t errn);
