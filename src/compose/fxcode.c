#include "fxcode.h"
#include "../gfx/gfx.h"
#include "../project/refl.h"
#include <d3dcompiler.h>
#include "fx_source.h"      /* generated: k_fx_source (shaders/fx_ps.hlsl), k_fx_common (shaders/common.hlsli) */

#define MAIN_MARK "float4 main(VSOut i)"
#define CHAIN_MARK "if (mode == 0) {"
#define SPLIT_MARK "//@main"

typedef struct FxEntry {
    const char *code;                 /* interned */
    int   kind;
    ID3D11PixelShader *ps;
    bool  tried;
    char  err[600];
} FxEntry;

static FxEntry *g_fx;                 /* vec */

static void vapp(char **v, const char *p, size_t n) { for (size_t i = 0; i < n; i++) uw_vec_push(*v, p[i]); }

static int g_kind;                    /* what the calls below are compiling (set by the public functions) */
static const char *src(void) { return g_kind == FXK_TRANSITION ? (const char *)k_xfade_source : (const char *)k_fx_source; }

/* Translates "effect(12,5-9): error X3000: ..." lines into Chinese-labelled lines. */
static void tidy_errors(const char *msg, char *err, size_t errn) {
    size_t len = 0;
    err[0] = 0;
    int shown = 0;
    while (msg && *msg && shown < 6) {
        const char *e = strchr(msg, '\n');
        size_t n = e ? (size_t)(e - msg) : strlen(msg);
        if (n > 0 && (strstr(msg, "error") && strstr(msg, "error") < msg + n)) {
            int line = 0;
            const char *p = memchr(msg, '(', n);
            if (p) line = atoi(p + 1);
            const char *txt = strstr(msg, "error");
            const char *colon = memchr(txt, ':', (size_t)(msg + n - txt));
            if (colon) txt = colon + 1;
            while (*txt == ' ') txt++;
            int tn = (int)(msg + n - txt);
            if (tn > 0 && txt[tn - 1] == '\r') tn--;
            if (len < errn) len += (size_t)snprintf(err + len, errn - len, "%s行 %d: %.*s", shown ? "\n" : "", line, tn, txt);
            shown++;
        }
        if (!e) break;
        msg = e + 1;
    }
    if (!shown && msg && len < errn) snprintf(err, errn, "%.400s", msg);
}

static char *assemble(const char *code) {
    const char *s = src();
    const char *mainp = strstr(s, MAIN_MARK), *chain = mainp ? strstr(mainp, CHAIN_MARK) : NULL;
    if (!mainp || !chain) return NULL;
    const char *inc = strstr(s, "#include \"common.hlsli\"");
    const char *helpers = inc ? inc + strlen("#include \"common.hlsli\"") : s;
    /* user code: optional functions, then the body after a "//@main" line */
    const char *split = strstr(code, SPLIT_MARK);
    int body_line = 1;
    const char *body = code;
    size_t fn_len = 0;
    if (split) {
        fn_len = (size_t)(split - code);
        body = strchr(split, '\n');
        body = body ? body + 1 : split + strlen(SPLIT_MARK);
        for (const char *p = code; p < body; p++) if (*p == '\n') body_line++;
    }
    char *out = NULL;
    vapp(&out, (const char *)k_fx_common, strlen((const char *)k_fx_common));
    vapp(&out, "\n", 1);
    vapp(&out, helpers, (size_t)(mainp - helpers));
    if (fn_len) {
        static const char l1[] = "\n#line 1 \"effect\"\n";
        vapp(&out, l1, sizeof l1 - 1);
        vapp(&out, code, fn_len);
    }
    static const char l0[] = "\n#line 1 \"builtin\"\n";
    vapp(&out, l0, sizeof l0 - 1);
    vapp(&out, mainp, (size_t)(chain - mainp));
    char ln[64];
    int k = snprintf(ln, sizeof ln, "\n{\n#line %d \"effect\"\n", body_line);
    vapp(&out, ln, (size_t)k);
    vapp(&out, body, strlen(body));
    static const char tail_fx[] = "\n}\n#line 1 \"builtin\"\n    float op = g_yuv_r.x;\n    return float4(max(col, 0) * alpha * op, alpha * op);\n}\n";
    static const char tail_tr[] = "\n}\n#line 1 \"builtin\"\n    return float4(max(col, 0), 1);\n}\n";
    if (g_kind == FXK_TRANSITION) vapp(&out, tail_tr, sizeof tail_tr);   /* with the terminating 0 */
    else vapp(&out, tail_fx, sizeof tail_fx);
    return out;
}

/* a complete shader (it has its own main) is compiled as it is - the "full_source" form handed out by get_*_source */
bool fxcode_is_full(const char *code) { return code && strstr(code, "float4 main(") != NULL; }

static ID3DBlob *compile_text(const char *full, size_t len, char *err, size_t errn) {
    ID3DBlob *blob = NULL, *msgs = NULL;
    HRESULT hr = D3DCompile(full, len, "effect", NULL, NULL, "main", "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL1, 0, &blob, &msgs);
    if (FAILED(hr) || !blob) {
        if (err) tidy_errors(msgs ? (const char *)ID3D10Blob_GetBufferPointer(msgs) : "编译失败", err, errn);
        if (msgs) ID3D10Blob_Release(msgs);
        if (blob) ID3D10Blob_Release(blob);
        return NULL;
    }
    if (msgs) ID3D10Blob_Release(msgs);
    return blob;
}

ID3D11PixelShader *fxcode_create_ps(const char *full, char *err, size_t errn) {
    if (err && errn) err[0] = 0;
    if (!full || !g_gfx || !g_gfx->dev) { if (err) snprintf(err, errn, "没有可用的显卡设备"); return NULL; }
    ID3DBlob *b = compile_text(full, strlen(full), err, errn);
    if (!b) return NULL;
    ID3D11PixelShader *ps = NULL;
    HRESULT hr = ID3D11Device_CreatePixelShader(g_gfx->dev, ID3D10Blob_GetBufferPointer(b), ID3D10Blob_GetBufferSize(b), NULL, &ps);
    ID3D10Blob_Release(b);
    if (FAILED(hr)) { if (err) snprintf(err, errn, "显卡无法创建这个着色器 (0x%08X)", (unsigned)hr); return NULL; }
    return ps;
}

bool fxcode_check_full(const char *full, char *err, size_t errn) {
    if (err && errn) err[0] = 0;
    ID3DBlob *b = compile_text(full, strlen(full), err, errn);
    if (!b) return false;
    ID3D10Blob_Release(b);
    return true;
}

static ID3DBlob *compile(const char *code, char *err, size_t errn) {
    if (err && errn) err[0] = 0;
    if (!code || !code[0]) { if (err) snprintf(err, errn, "代码是空的"); return NULL; }
    if (strlen(code) > FXCODE_MAX) { if (err) snprintf(err, errn, "代码太长（最多 %d 字节）", FXCODE_MAX); return NULL; }
    if (strstr(code, "#include")) { if (err) snprintf(err, errn, "不支持 #include（完整源码里已经包含了需要的一切）"); return NULL; }
    if (fxcode_is_full(code)) return compile_text(code, strlen(code), err, errn);
    char *full = assemble(code);
    if (!full) { if (err) snprintf(err, errn, "内部错误：找不到动效模板"); return NULL; }
    ID3DBlob *blob = NULL, *msgs = NULL;
    HRESULT hr = D3DCompile(full, strlen(full), "effect", NULL, NULL, "main", "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL1, 0, &blob, &msgs);
    uw_vec_free(full);
    if (FAILED(hr) || !blob) {
        if (err) tidy_errors(msgs ? (const char *)ID3D10Blob_GetBufferPointer(msgs) : "编译失败", err, errn);
        if (msgs) ID3D10Blob_Release(msgs);
        if (blob) ID3D10Blob_Release(blob);
        return NULL;
    }
    if (msgs) ID3D10Blob_Release(msgs);
    return blob;
}

bool fxcode_check(const char *code, char *err, size_t errn) { return fxcode_check_kind(FXK_EFFECT, code, err, errn); }
struct ID3D11PixelShader *fxcode_shader(const char *code) { return fxcode_shader_kind(FXK_EFFECT, code); }
char *fxcode_builtin_source(int effect) { return fxcode_builtin_source_kind(FXK_EFFECT, effect); }
const char *fxcode_guide(void) { return fxcode_guide_kind(FXK_EFFECT); }

static const struct { const char *name, *title; } k_trans[] = {
    { "dissolve", "整体淡化" }, { "wipe_right", "向右擦除" }, { "wipe_left", "向左擦除" }, { "push_left", "向左推移" }, { "push_right", "向右推移" },
    { "zoom", "缩放淡化" }, { "dip_white", "闪白" }, { "dip_black", "黑场" }, { "blinds", "百叶窗" }, { "ripple", "水波扩散" },
    { "pixelate", "像素化" }, { "light_sweep", "光带扫过" }, { "wall_by_wall", "三面墙依次翻页" }, { "noise", "噪点溶解" },
};
int fxcode_transition_count(void) { return (int)UW_ARRAY_COUNT(k_trans); }
const char *fxcode_transition_name(int i) { return i >= 0 && i < fxcode_transition_count() ? k_trans[i].name : ""; }
const char *fxcode_transition_title(int i) { return i >= 0 && i < fxcode_transition_count() ? k_trans[i].title : ""; }
int fxcode_transition_find(const char *name) {
    for (int i = 0; name && i < fxcode_transition_count(); i++) if (!strcmp(k_trans[i].name, name)) return i;
    return -1;
}

bool fxcode_check_kind(FxKind kind, const char *code, char *err, size_t errn) {
    g_kind = kind;
    ID3DBlob *b = compile(code, err, errn);
    if (!b) return false;
    ID3D10Blob_Release(b);
    return true;
}

static FxEntry *entry(const char *code) {
    for (size_t i = 0; i < uw_vec_len(g_fx); i++) if (g_fx[i].code == code && g_fx[i].kind == g_kind) return &g_fx[i];
    FxEntry e = { 0 };
    e.code = code;
    e.kind = g_kind;
    uw_vec_push(g_fx, e);
    return &g_fx[uw_vec_len(g_fx) - 1];
}

ID3D11PixelShader *fxcode_shader_kind(FxKind kind, const char *code) {
    if (!code || !code[0] || !g_gfx || !g_gfx->dev) return NULL;
    g_kind = kind;
    FxEntry *e = entry(code);
    if (e->tried) return e->ps;
    e->tried = true;
    ID3DBlob *b = compile(code, e->err, sizeof e->err);
    if (!b) { UW_LOGW("custom effect does not compile: %s", e->err); return NULL; }
    HRESULT hr = ID3D11Device_CreatePixelShader(g_gfx->dev, ID3D10Blob_GetBufferPointer(b), ID3D10Blob_GetBufferSize(b), NULL, &e->ps);
    ID3D10Blob_Release(b);
    if (FAILED(hr)) { e->ps = NULL; snprintf(e->err, sizeof e->err, "显卡无法创建这个动效 (0x%08X)", (unsigned)hr); }
    return e->ps;
}

const char *fxcode_error(const char *code) {
    for (size_t i = 0; i < uw_vec_len(g_fx); i++) if (g_fx[i].code == code) return g_fx[i].err;
    return "";
}

void fxcode_shutdown(void) {
    for (size_t i = 0; i < uw_vec_len(g_fx); i++) if (g_fx[i].ps) ID3D11PixelShader_Release(g_fx[i].ps);
    uw_vec_free(g_fx);
    g_fx = NULL;
}

char *fxcode_builtin_source_kind(FxKind kind, int effect) {
    g_kind = kind;
    char mark[40];
    snprintf(mark, sizeof mark, "if (mode == %d) {", effect);
    const char *p = strstr(src(), mark);
    if (!p) return NULL;
    const char *b = p + strlen(mark);
    /* the comment after the brace is the effect's description */
    const char *eol = strchr(b, '\n');
    if (!eol) return NULL;
    int depth = 1;
    const char *q = eol + 1, *end = NULL;
    for (; *q; q++) {
        if (*q == '{') depth++;
        else if (*q == '}' && --depth == 0) { end = q; break; }
    }
    if (!end) return NULL;
    char *out = NULL;
    const char *c = b;
    while (c < eol && (*c == ' ' || *c == '\t')) c++;
    if (c < eol) { vapp(&out, c, (size_t)(eol - c)); vapp(&out, "\n", 1); }
    for (const char *l = eol + 1; l < end;) {            /* dedent by 8 */
        const char *e = memchr(l, '\n', (size_t)(end - l));
        size_t n = e ? (size_t)(e - l) + 1 : (size_t)(end - l);
        size_t skip = 0;
        while (skip < 8 && skip < n && l[skip] == ' ') skip++;
        vapp(&out, l + skip, n - skip);
        l += n;
    }
    while (uw_vec_len(out) && (out[uw_vec_len(out) - 1] == ' ' || out[uw_vec_len(out) - 1] == '\n' || out[uw_vec_len(out) - 1] == '\r')) uw_vec_hdr(out)->len--;
    vapp(&out, "\n", 2);
    char *r = uw_strdup(out);
    uw_vec_free(out);
    return r;
}

/* The complete, stand-alone shader for a body (or the built-in effect / transition `effect` when code is NULL): the
   shared declarations, every helper function, the variables the body uses (base, inten, palette() ...) and main().
   It compiles as it is (fxc /T ps_5_0 /E main) and can be handed back to set_*_code unchanged or edited anywhere. */
char *fxcode_full_source_kind(FxKind kind, const char *code, int effect) {
    g_kind = kind;
    char *body = NULL;
    if (code && fxcode_is_full(code)) return uw_strdup(code);
    if (!code || !code[0]) { body = fxcode_builtin_source_kind(kind, effect); code = body; }
    if (!code) return NULL;
    g_kind = kind;
    char *full = assemble(code);
    uw_free(body);
    if (!full) return NULL;
    static const char head_fx[] =
        "// UltraWall Studio 动效着色器 - 完整源码（可以单独编译：fxc /T ps_5_0 /E main）\n"
        "// 常量缓冲 Params 的数据来源（程序每帧填入）：\n"
        "//   g_dst / g_src   画到哪里（NDC 矩形）、贴图坐标        g_texel  1/宽, 1/高, 宽, 高（目标，像素）\n"
        "//   g_color.rgb / g_color2.rgb / g_p2.rgb = 配色 1 / 2 / 3（fx_colors[0..2]），g_p3.rgb = 配色 4 = 底色 base\n"
        "//   g_p0 = (动效编号 mode, 时间, 速度, 密度)   g_p1 = (大小, 强度, 区域宽 px, 区域高 px)   time = 时间 × 速度\n"
        "//   g_yuv_r.x = 不透明度；g_yuv_g = (x 偏移, y 偏移, 绘制宽, 绘制高)，只在联动区域（一张画面跨两块区域）时非零\n"
        "// 下面 main() 里 \"#line N \"effect\"\" 之后的语句就是可编辑的部分（get_effect_source 的 code）。\n";
    static const char head_tr[] =
        "// UltraWall Studio 全屏切屏过渡 - 完整源码（可以单独编译：fxc /T ps_5_0 /E main）\n"
        "// t0 = 上一段的完整画布 A，t1 = 下一段的完整画布 B；g_p0 = (内置过渡编号, 进度 p, 画布宽高比, 0)，g_p1.xy = 两个转角在 uv.x 上的位置。\n";
    const char *head = kind == FXK_TRANSITION ? head_tr : head_fx;
    char *out = uw_fmt("%s%s", head, full);
    uw_vec_free(full);
    return out;
}

const char *fxcode_guide_kind(FxKind kind) {
    if (kind == FXK_TRANSITION) return
        "全屏切屏过渡是一段 HLSL（Direct3D 11 像素着色器，ps_5_0）代码，对整张画布的每个像素执行一次：把上一段的完整画面 A（视频 + 它的墙面设计）"
        "变成下一段的完整画面 B，结果写进 col。代码就是函数体里的语句，不要写 main 函数。可以直接使用：\n"
        "  float  p       进度 0~1（随时间匀速）；float e 是缓入缓出后的进度，一般用 e\n"
        "  float2 uv      像素在整张画布上的位置，左上角 (0,0)，右下角 (1,1)\n"
        "  float2 q       同一位置的等比坐标：竖直 0~1，水平 0~aspect（aspect = 画布宽 ÷ 高，约 7），画圆、画方格时用它才不变形\n"
        "  float2 walls   两个墙角在 uv.x 上的位置（左墙 | 中墙、中墙 | 右墙），可以让三面墙分别动作\n"
        "  float3 A(float2 uv)、float3 B(float2 uv)   取上一段 / 下一段画面在 uv 处的颜色，uv 可以偏移、缩放、镜像（超出 0~1 会取到边缘的颜色）\n"
        "  float3 col     输出颜色，初始值 = lerp(A(uv), B(uv), e)\n"
        "可以调用：ease(x) 缓入缓出；hash21(float2) 随机数；noise(float2) 平滑噪声 0~1；以及 sin / cos / smoothstep / lerp / saturate / frac / length / pow / exp 等。\n"
        "需要自己的函数时，把函数写在最前面，然后单独一行写 //@main，后面才是函数体语句。\n"
        "规则：p = 0 时结果必须等于 A(uv)，p = 1 时必须等于 B(uv)，否则切换的头尾会跳一下；循环次数是固定的小常数；不能 #include。"
        "过渡横跨三面墙，墙角处会折弯：大面积的横向直线、沿水平方向的整体平移在转角处最显眼，竖向动作、从中心扩散、溶解类更稳妥。\n"
        "示例（从中间向两边拉开的幕布）：\n"
        "float half = abs(uv.x - 0.5) * 2.0;\n"
        "col = lerp(A(uv), B(uv), smoothstep(0.03, -0.03, half - e * 1.05));\n";
    return
        "自定义动效是一段 HLSL（Direct3D 11 像素着色器，ps_5_0）代码，对区域里的每个像素执行一次：根据像素位置和时间算出颜色，写进 col。\n"
        "代码就是函数体里的语句，不要写 main 函数。可以直接使用的变量：\n"
        "  float2 q      像素位置 ÷ 1080（左上角为 0,0；竖直方向 0~1，水平方向 0~宽高比），画图案时用它，图案不会被拉伸\n"
        "  float2 px     像素位置（像素）；float2 i.local 是 0~1 的归一化位置；g_p1.zw 是区域的宽、高（像素）\n"
        "  float  time   时间（秒）× 速度参数；动画必须只由 time 决定（不能有状态），这样拖动时间轴和导出才一致\n"
        "  float  density, size, inten   属性面板的 密度 / 大小 / 强度 三个滑块（0~2，默认 0.5~1），用它们让用户能调节\n"
        "  float3 base   底色（配色 4）；float3 g_color.rgb / g_color2.rgb / g_p2.rgb 是配色 1 / 2 / 3\n"
        "  float3 col    输出颜色，初始值 = base；float alpha 输出不透明度，初始值 1（做图层时可以让空白处透明）\n"
        "可以调用的函数：hash21(float2)->float 随机数；hash22(float2)->float2；noise(float2) 平滑噪声 0~1；fbm(float2) 分形噪声（云雾、流体）；"
        "palette(float t)->float3 在配色 1→2→3 之间循环取色；seg_dist(p,a,b) 点到线段的距离；rot2(p,角度)；fmod2(a,b)；hexd(p) 六边形距离；"
        "luma709(float3) 亮度；ign(float2) 抖动噪声；以及 HLSL 自带的 sin / cos / smoothstep / lerp / saturate / frac / length / pow 等。\n"
        "需要自己的函数时，把函数写在最前面，然后单独一行写 //@main，后面才是函数体语句。\n"
        "规则：循环次数必须是固定的小常数（for (int k = 0; k < 8; k++)，总迭代不超过约 200 次，否则大屏会掉帧）；不能采样贴图，不能 #include；"
        "亮度克制（墙面背景整体偏暗，高光只占小面积）；颜色尽量来自 palette()/base，这样换配色和 apply_palette 仍然有效；"
        "用于中墙两侧区域时遵守【墙角融合】（不要横向直线）。\n"
        "示例（缓慢流动的斜向光带）：\n"
        "float2 p = rot2(q, 0.5);\n"
        "float band = sin(p.x * (6.0 + density * 8.0) + time * 0.6 + fbm(q * 2.0 + time * 0.05) * 3.0);\n"
        "float glow = pow(saturate(band * 0.5 + 0.5), 6.0 / (0.3 + size));\n"
        "col = base + palette(p.y * 0.3 + time * 0.02) * glow * inten * 0.6;\n";
}
