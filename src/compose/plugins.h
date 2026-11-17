/* Plugins ("自定义功能"): HLSL run over the finished canvas. See UwPlugin in project.h.
 *
 * The code of a plugin is the body of a pixel shader: statements that change `col` (the canvas colour at `uv`). The
 * shader around it (plugins_full_source) gives it the finished canvas (canvas(uv)), a blurred copy (blurred(uv)), the
 * geometry of the walls (lines, corners), time, the plugin's parameters by name and its colours. A complete shader
 * (with its own main) is accepted as well. Built-in plugins: border_blend (边界融合), color_grade (统一调色). */
#pragma once
#include "../project/project.h"

struct ID3D11PixelShader;

int         plugins_builtin_count(void);
bool        plugins_builtin(int i, UwPlugin *out);             /* a new instance with its defaults (no id) */
bool        plugins_builtin_find(const char *kind, UwPlugin *out);
const char *plugins_builtin_code(const char *kind);             /* NULL: not a built-in */
const char *plugins_code(const UwPlugin *pl);                   /* its code, or the built-in one */
char       *plugins_full_source(const UwPlugin *pl, const char *code);   /* uw_alloc'ed complete shader; code NULL = the plugin's */
bool        plugins_check(const UwPlugin *pl, const char *code, char *err, size_t errn);   /* compiles `code` with pl's parameters */
struct ID3D11PixelShader *plugins_shader(const UwPlugin *pl);   /* cached; NULL when it does not compile */
const char *plugins_error(const UwPlugin *pl);                  /* last compile error of its current code, "" */
const char *plugins_guide(void);
void        plugins_shutdown(void);
int         plugins_param_index(const UwPlugin *pl, const char *name);   /* -1 */
void        plugins_upgrade(UwPlugin *pl);                      /* built-in without own code: current parameter list, values kept by name */
