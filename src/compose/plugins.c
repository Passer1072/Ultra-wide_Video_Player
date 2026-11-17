#include "plugins.h"
#include "fxcode.h"
#include "../gfx/gfx.h"
#include "../project/refl.h"
#include "fx_source.h"      /* k_fx_common: shaders/common.hlsli */

/* ---- built-in plugins ---------------------------------------------------------------------------------------- */
static const char k_border_blend[] =
    "// 边界融合：让相接的两块画面在分界处柔和过渡（模糊 / 渐变 / 光带 / 阴影 / 点阵）\n"
    "float W = max(width, 1.0) / size.x;                 // 分界线每一侧的融合范围（换算成 uv）\n"
    "// 可以融合的分界：左右墙|两侧区域，两侧区域|模糊扩展，模糊扩展|视频画面，真实转角\n"
    "float seam[8] = { lines.x, lines.w, lines.y, lines.z, picture.x, picture.y, corners.x, corners.y };\n"
    "float use[8]  = { wall_edges, wall_edges, frame_edges, frame_edges, picture_edges, picture_edges, corner_lines, corner_lines };\n"
    "float3 outc = col;\n"
    "[unroll] for (int k = 0; k < 8; k++) {\n"
    "    if (use[k] < 0.5 || seam[k] <= 0.0 || seam[k] >= 1.0) continue;\n"
    "    bool dup = false;                               // 两条分界重合（例如没有两侧区域）时只融合一次\n"
    "    [unroll] for (int j = 0; j < k; j++) if (use[j] > 0.5 && abs(seam[j] - seam[k]) * size.x < 2.0) dup = true;\n"
    "    if (dup) continue;\n"
    "    if (k == 4 || k == 5) { if (uv.y < picture.z || uv.y > picture.w) continue; }   // 视频画面的左右边只在画面高度内\n"
    "    float d = (uv.x - seam[k]) / W;                 // -1 .. 1：在融合带里的位置，0 = 分界线\n"
    "    if (abs(d) >= 1.0) continue;\n"
    "    float w = pow(1.0 - smoothstep(0.0, 1.0, abs(d)), max(curve, 0.05));   // 分界线处 1，向两边减到 0\n"
    "    float a = w * strength;\n"
    "    float3 target;\n"
    "    if (mode < 0.5) {                               // 模糊：分界线附近换成模糊后的画面\n"
    "        target = blurred(uv);\n"
    "    } else if (mode < 1.5) {                        // 渐变：从左侧的颜色平滑过渡到右侧的颜色\n"
    "        float3 l = blurred(float2(seam[k] - W, uv.y));\n"
    "        float3 r = blurred(float2(seam[k] + W, uv.y));\n"
    "        target = lerp(l, r, smoothstep(-1.0, 1.0, d));\n"
    "    } else if (mode < 2.5) {                        // 光带：沿分界线的一道柔光\n"
    "        target = outc + color1 * pow(w, 4.0) * 0.9;\n"
    "    } else if (mode < 3.5) {                        // 阴影：分界两侧压暗成阴影，接缝藏进暗部\n"
    "        target = lerp(outc, color2, 0.7 * w);\n"
    "    } else {                                        // 点阵：一侧的画面化成由小到大的圆点，逐渐过渡到另一侧\n"
    "        float cs = max(width / 6.0, 6.0);           // 点阵格子大小（像素）\n"
    "        float2 cell = (floor(px / cs) + 0.5) * cs;\n"
    "        float tc = smoothstep(-1.0, 1.0, (cell.x / size.x - seam[k]) / W);   // 格子中心处右侧画面占的比例\n"
    "        float rr = cs * 0.7072 * sqrt(tc);\n"
    "        float inside = 1.0 - smoothstep(rr - 1.0, rr + 1.0, length(px - cell));\n"
    "        float3 other = canvas(float2(2.0 * seam[k] - uv.x, uv.y));   // 分界另一侧的画面（镜像位置）\n"
    "        float3 lc = d < 0.0 ? outc : other;\n"
    "        float3 rc = d < 0.0 ? other : outc;\n"
    "        target = lerp(lc, rc, inside);\n"
    "        a = strength;\n"
    "    }\n"
    "    outc = lerp(outc, target, a);\n"
    "}\n"
    "col = outc;\n";

static const char k_color_grade[] =
    "// 统一调色：整个画面（或只调左右墙 / 中墙）的亮度、对比度、饱和度、冷暖和色调\n"
    "float m = 1.0;\n"
    "if (target > 0.5 && target < 1.5) m = (uv.x < lines.x || uv.x > lines.w) ? 1.0 : 0.0;   // 只调左右墙\n"
    "else if (target > 1.5) m = (uv.x >= lines.x && uv.x <= lines.w) ? 1.0 : 0.0;            // 只调中墙（含两侧区域）\n"
    "float3 c = col * brightness;\n"
    "c = (c - 0.5) * contrast + 0.5;\n"
    "float l = luma709(c);\n"
    "c = lerp(l.xxx, c, saturation);\n"
    "c *= float3(1.0 + warmth * 0.12, 1.0 + warmth * 0.02, 1.0 - warmth * 0.12);\n"
    "c = lerp(c, l * color1 * 1.4, tint * 0.6);                // 叠加色调：按亮度染成颜色 1\n"
    "col = lerp(col, max(c, 0.0), m);\n";

typedef struct BuiltinDef {
    const char *kind, *name, *desc, *code, *params, *colors;
} BuiltinDef;

/* params: name:label:type:min:max:default[:options] separated by ';' ; colors: label:#RRGGBB separated by ';' */
static const BuiltinDef k_builtins[] = {
    { "border_blend", "边界融合",
      "让任意两块相接的画面在分界处柔和过渡：左右墙与两侧区域之间、两侧区域与模糊扩展之间、模糊扩展与视频画面之间、真实转角处。"
      "方式可选模糊、渐变（从一侧的颜色过渡到另一侧）、光带、阴影（接缝藏进暗部）或点阵（一侧化成由小到大的圆点过渡到另一侧）。",
      k_border_blend,
      "wall_edges:左右墙 ↔ 两侧区域:toggle:0:1:1;frame_edges:两侧区域 ↔ 模糊扩展:toggle:0:1:1;picture_edges:模糊扩展 ↔ 视频画面:toggle:0:1:0;"
      "corner_lines:真实转角处:toggle:0:1:0;"
      "width:融合宽度:slider:8:800:180;strength:强度:slider:0:1:1;mode:方式:choice:0:4:1:模糊|渐变|光带|阴影|点阵;curve:过渡曲线:slider:0.3:3:1",
      "光带颜色:#FFF4DC;阴影颜色:#000000" },
    { "color_grade", "统一调色",
      "给整个画面（或只给左右墙 / 中墙）统一调整亮度、对比度、饱和度、冷暖和色调，让视频和墙面的颜色更协调。",
      k_color_grade,
      "target:作用范围:choice:0:2:0:整个画面|只调左右墙|只调中墙;brightness:亮度:slider:0:2:1;contrast:对比度:slider:0:2:1;saturation:饱和度:slider:0:2:1;"
      "warmth:冷暖:slider:-1:1:0;tint:色调叠加:slider:0:1:0",
      "色调颜色:#FFB46B" },
};

int plugins_builtin_count(void) { return (int)UW_ARRAY_COUNT(k_builtins); }

static void parse_def(const BuiltinDef *d, UwPlugin *pl) {
    memset(pl, 0, sizeof *pl);
    snprintf(pl->kind, sizeof pl->kind, "%s", d->kind);
    pl->name = refl_intern(d->name);
    pl->desc = refl_intern(d->desc);
    pl->enabled = true;
    char buf[1024];
    snprintf(buf, sizeof buf, "%s", d->params);
    char *save = NULL;
    for (char *tok = strtok_s(buf, ";", &save); tok && pl->nparams < UW_PLUGIN_PARAMS; tok = strtok_s(NULL, ";", &save)) {
        char *f[7] = { 0 };
        int nf = 0;
        char *s2 = NULL;
        for (char *x = strtok_s(tok, ":", &s2); x && nf < 7; x = strtok_s(NULL, ":", &s2)) f[nf++] = x;
        if (nf < 6) continue;
        UwPluginParam *pp = &pl->params[pl->nparams];
        snprintf(pp->name, sizeof pp->name, "%s", f[0]);
        snprintf(pp->label, sizeof pp->label, "%s", f[1]);
        pp->type = !strcmp(f[2], "toggle") ? UW_PP_TOGGLE : !strcmp(f[2], "choice") ? UW_PP_CHOICE : UW_PP_SLIDER;
        pp->min = (f32)atof(f[3]);
        pp->max = (f32)atof(f[4]);
        pp->def = (f32)atof(f[5]);
        if (nf > 6) snprintf(pp->options, sizeof pp->options, "%s", f[6]);
        pl->values[pl->nparams++] = pp->def;
    }
    snprintf(buf, sizeof buf, "%s", d->colors ? d->colors : "");
    for (char *tok = strtok_s(buf, ";", &save); tok && pl->ncolors < 2; tok = strtok_s(NULL, ";", &save)) {
        char *hash = strchr(tok, '#');
        if (!hash || hash == tok) continue;
        hash[-1] = 0;
        snprintf(pl->color_labels[pl->ncolors], sizeof pl->color_labels[0], "%s", tok);
        UwColor c = uw_hex(0xFFFFFF, 1);
        refl_color_from_hex(hash, &c);
        pl->colors[pl->ncolors++] = c;
    }
}

bool plugins_builtin(int i, UwPlugin *out) {
    if (i < 0 || i >= plugins_builtin_count()) return false;
    parse_def(&k_builtins[i], out);
    return true;
}

bool plugins_builtin_find(const char *kind, UwPlugin *out) {
    for (int i = 0; kind && i < plugins_builtin_count(); i++) if (!strcmp(k_builtins[i].kind, kind)) return plugins_builtin(i, out);
    return false;
}

const char *plugins_builtin_code(const char *kind) {
    for (int i = 0; kind && i < plugins_builtin_count(); i++) if (!strcmp(k_builtins[i].kind, kind)) return k_builtins[i].code;
    return NULL;
}

/* a built-in plugin saved by an older version: its parameter list follows the current built-in code, values by name */
void plugins_upgrade(UwPlugin *pl) {
    UwPlugin f;
    if (pl->code || !plugins_builtin_find(pl->kind, &f)) return;
    for (int i = 0; i < f.nparams; i++) {
        int j = plugins_param_index(pl, f.params[i].name);
        if (j >= 0) f.values[i] = UW_CLAMP(pl->values[j], f.params[i].min, f.params[i].max);
    }
    for (int i = 0; i < f.ncolors && i < pl->ncolors; i++) f.colors[i] = pl->colors[i];
    snprintf(f.id, UW_ID_LEN, "%s", pl->id);
    if (pl->name) f.name = pl->name;
    f.enabled = pl->enabled;
    *pl = f;
}

const char *plugins_code(const UwPlugin *pl) {
    if (pl->code && pl->code[0]) return pl->code;
    return plugins_builtin_code(pl->kind);
}

int plugins_param_index(const UwPlugin *pl, const char *name) {
    for (int i = 0; name && i < pl->nparams; i++) if (!strcmp(pl->params[i].name, name)) return i;
    return -1;
}

/* ---- shader ---------------------------------------------------------------------------------------------------- */
static const char k_head[] =
    "// UltraWall Studio 插件 - 完整源码（可以单独编译：fxc /T ps_5_0 /E main）\n"
    "// 插件在整张画布画好之后运行（所有墙面、视频、图层都已经画上），对每个像素执行一次 main()。\n"
    "// t0 = 画好的画布，t1 = 它的模糊版本（约 1/4 分辨率，模糊半径约 30 像素）。常量缓冲 Params：\n"
    "//   g_p0, g_p1 = 插件参数 1~8（按 params 的顺序）    g_color.rgb / g_color2.rgb = 颜色 1 / 2\n"
    "//   g_p2 = 四条竖线在 uv.x 上的位置：(左墙 | 左侧区域, 左侧区域 | 视频画面框, 画面框 | 右侧区域, 右侧区域 | 右墙)\n"
    "//   g_p3 = (左真实转角 u, 右真实转角 u, 时间 秒, 0)    g_texel = (1/宽, 1/高, 宽, 高) 画布像素\n"
    "//   g_yuv_r = 主视频画面 (左 u, 右 u, 上 v, 下 v)，没有视频时全是 -1\n";

static const char k_helpers[] =
    "Texture2D tCanvas : register(t0);\n"
    "Texture2D tBlur : register(t1);\n"
    "float3 canvas(float2 uv) { return tCanvas.SampleLevel(s0, uv, 0).rgb; }    // 画好的画面（uv 超出 0~1 时取边缘）\n"
    "float3 blurred(float2 uv) { return tBlur.SampleLevel(s0, uv, 0).rgb; }    // 模糊后的画面\n"
    "float hash21(float2 p) { p = frac(p * float2(123.34, 456.21)); p += dot(p, p + 45.32); return frac(p.x * p.y); }\n"
    "float noise(float2 p) {\n"
    "    float2 i = floor(p), f = frac(p);\n"
    "    float2 u = f * f * (3 - 2 * f);\n"
    "    return lerp(lerp(hash21(i), hash21(i + float2(1, 0)), u.x), lerp(hash21(i + float2(0, 1)), hash21(i + float2(1, 1)), u.x), u.y);\n"
    "}\n"
    "float ease(float x) { x = saturate(x); return x * x * (3 - 2 * x); }\n";

static const char k_main_head[] =
    "float4 main(VSOut i) : SV_Target {\n"
    "    float2 uv = i.uv;                       // 画布上的位置：左上 (0,0)，右下 (1,1)\n"
    "    float2 size = g_texel.zw;               // 画布尺寸（像素）\n"
    "    float2 px = uv * size;                  // 像素位置\n"
    "    float aspect = size.x / max(size.y, 1.0);\n"
    "    float2 q = float2(uv.x * aspect, uv.y); // 等比坐标：竖直 0~1\n"
    "    float4 lines = g_p2;                    // 左墙|左侧区域, 左侧区域|画面框, 画面框|右侧区域, 右侧区域|右墙（uv.x）\n"
    "    float2 corners = g_p3.xy;               // 真实转角（uv.x）\n"
    "    float4 picture = g_yuv_r;               // 主视频清晰画面：左 u, 右 u, 上 v, 下 v（没有视频时 -1）\n"
    "    float time = g_p3.z;                    // 秒\n"
    "    float3 color1 = g_color.rgb, color2 = g_color2.rgb;\n"
    "    float param[8] = { g_p0.x, g_p0.y, g_p0.z, g_p0.w, g_p1.x, g_p1.y, g_p1.z, g_p1.w };\n";

static void app(char **v, const char *s) { size_t n = strlen(s); for (size_t i = 0; i < n; i++) uw_vec_push(*v, s[i]); }

static char *assemble(const UwPlugin *pl, const char *code, bool with_head) {
    if (!code) return NULL;
    if (fxcode_is_full(code)) return uw_strdup(code);
    char *out = NULL;
    if (with_head) app(&out, k_head);
    app(&out, (const char *)k_fx_common);
    app(&out, "\n");
    app(&out, k_helpers);
    const char *split = strstr(code, "//@main");
    const char *body = code;
    int body_line = 1;
    if (split) {
        app(&out, "#line 1 \"plugin\"\n");
        char *fns = uw_strndup(code, (size_t)(split - code));
        app(&out, fns);
        uw_free(fns);
        app(&out, "\n");
        body = strchr(split, '\n');
        body = body ? body + 1 : split + 7;
        for (const char *p = code; p < body; p++) if (*p == '\n') body_line++;
    }
    app(&out, k_main_head);
    for (int i = 0; i < pl->nparams; i++) {
        char ln[96];
        snprintf(ln, sizeof ln, "    float %s = param[%d];   // %s\n", pl->params[i].name, i, pl->params[i].label);
        app(&out, ln);
    }
    app(&out, "    float3 col = canvas(uv);                // 输出颜色，初始 = 画面本来的颜色\n    {\n");
    char ln[48];
    snprintf(ln, sizeof ln, "#line %d \"plugin\"\n", body_line);
    app(&out, ln);
    app(&out, body);
    app(&out, "\n#line 1 \"builtin\"\n    }\n    return float4(max(col, 0), 1);\n}\n");
    uw_vec_push(out, 0);
    char *r = uw_strdup(out);
    uw_vec_free(out);
    return r;
}

char *plugins_full_source(const UwPlugin *pl, const char *code) { return assemble(pl, code ? code : plugins_code(pl), true); }

bool plugins_check(const UwPlugin *pl, const char *code, char *err, size_t errn) {
    if (!code || !code[0]) { snprintf(err, errn, "代码是空的"); return false; }
    if (strlen(code) > FXCODE_MAX) { snprintf(err, errn, "代码太长（最多 %d 字节）", FXCODE_MAX); return false; }
    if (strstr(code, "#include")) { snprintf(err, errn, "不支持 #include（完整源码里已经包含了需要的一切）"); return false; }
    char *full = assemble(pl, code, false);
    bool ok = fxcode_check_full(full, err, errn);
    uw_free(full);
    return ok;
}

typedef struct PlEntry { const char *code; u32 sig; ID3D11PixelShader *ps; char err[600]; } PlEntry;
static PlEntry *g_pl;   /* vec */

static u32 sig_of(const UwPlugin *pl) {
    u32 h = 2166136261u;
    for (int i = 0; i < pl->nparams; i++) h = uw_hash_bytes(pl->params[i].name, strlen(pl->params[i].name), h + (u32)i);
    return h;
}

static PlEntry *entry_for(const UwPlugin *pl) {
    const char *code = plugins_code(pl);
    if (!code) return NULL;
    u32 sig = sig_of(pl);
    for (size_t i = 0; i < uw_vec_len(g_pl); i++) if (g_pl[i].code == code && g_pl[i].sig == sig) return &g_pl[i];
    PlEntry e;
    memset(&e, 0, sizeof e);
    e.code = code;
    e.sig = sig;
    char *full = assemble(pl, code, false);
    e.ps = fxcode_create_ps(full, e.err, sizeof e.err);
    uw_free(full);
    if (!e.ps) UW_LOGW("plugin %s does not compile: %s", pl->name ? pl->name : pl->kind, e.err);
    uw_vec_push(g_pl, e);
    return &g_pl[uw_vec_len(g_pl) - 1];
}

ID3D11PixelShader *plugins_shader(const UwPlugin *pl) {
    PlEntry *e = entry_for(pl);
    return e ? e->ps : NULL;
}

const char *plugins_error(const UwPlugin *pl) {
    const char *code = plugins_code(pl);
    u32 sig = sig_of(pl);
    for (size_t i = 0; i < uw_vec_len(g_pl); i++) if (g_pl[i].code == code && g_pl[i].sig == sig) return g_pl[i].err;
    return "";
}

void plugins_shutdown(void) {
    for (size_t i = 0; i < uw_vec_len(g_pl); i++) if (g_pl[i].ps) ID3D11PixelShader_Release(g_pl[i].ps);
    uw_vec_free(g_pl);
    g_pl = NULL;
}

const char *plugins_guide(void) {
    return
        "插件是一段 HLSL（Direct3D 11 像素着色器，ps_5_0）代码，在整张画布全部画好之后（所有墙面、视频、图层都已画上）对每个像素执行一次，"
        "修改这个像素的颜色 col。适合做跨区域的整体效果：边界融合、统一调色、暗角、扫光、颗粒、转角柔化等。代码就是函数体里的语句，不要写 main 函数。可以直接使用：\n"
        "  float2 uv       像素在整张画布上的位置，左上 (0,0)，右下 (1,1)；float2 px = 像素坐标；float2 size = 画布宽高（像素）\n"
        "  float2 q        等比坐标（竖直 0~1，水平 0~aspect），画圆、画方格时用它才不变形\n"
        "  float4 lines    四条竖线在 uv.x 上的位置：lines.x 左墙|左侧区域，lines.y 左侧区域|视频画面框，lines.z 画面框|右侧区域，lines.w 右侧区域|右墙"
        "（没有两侧区域时 x = y、z = w）\n"
        "  float2 corners  真实转角在 uv.x 上的位置；float time 时间（秒）\n"
        "  float4 picture  主视频清晰画面的范围：picture.x 左边、picture.y 右边（uv.x），picture.z 上边、picture.w 下边（uv.y）；画面两边到两侧区域之间是模糊扩展。没有视频时全是 -1\n"
        "  float3 canvas(float2 uv)   取画好的画面在 uv 处的颜色（可以偏移、镜像）；float3 blurred(float2 uv) 取模糊后的画面（半径约 30 像素）\n"
        "  参数：插件的每个参数在代码里就是同名的 float 变量（开关 0 / 1，选项 0、1、2…），用户在面板上调节；也可以用 param[0..7]\n"
        "  float3 color1, color2   插件的两个颜色\n"
        "  float3 col      输出颜色，初始值 = canvas(uv)，不改就是原样\n"
        "可以调用：hash21(float2) 随机数；noise(float2) 平滑噪声 0~1；ease(x)；luma709(float3) 亮度；以及 sin / cos / smoothstep / lerp / saturate / frac / length / pow 等。"
        "需要自己的函数时，把函数写在最前面，然后单独一行写 //@main，后面才是函数体语句。也可以直接提交完整的着色器（带 main，get_plugin_source 的 full_source 就是这种形式）。\n"
        "规则：画面 7680×1080 甚至更大，每个像素都会执行，循环次数必须是固定的小常数，采样次数尽量少（一个像素 20 次以内）；结果只由时间决定（拖动时间轴和导出一致）；"
        "不能 #include；效果要克制，不要把整个画面盖住。参数（params）在 create_plugin / set_plugin_code 里定义："
        "[{name 英文标识, label 中文名, type slider|toggle|choice, min, max, default, options \"甲|乙|丙\"}]，最多 8 个；颜色最多 2 个 [{label, value \"#RRGGBB\"}]。\n"
        "示例（四面墙统一的缓慢扫光）：\n"
        "float band = exp(-pow((uv.x - frac(time * speed * 0.05)) * 12.0, 2.0));\n"
        "col += color1 * band * strength * 0.25;\n";
}
