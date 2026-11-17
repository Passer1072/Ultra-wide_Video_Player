/* Image layer editing for the assistant and scripts: background removal, recolouring, cropping, resetting.
   Everything else (flip, brightness, contrast, saturation, hue, rounded corners) is the layer's `adjust` object,
   set with update_layer. */
#include "api.h"
#include "../app/editor.h"
#include "../project/project_json.h"
#include "../project/refl.h"
#include "../vision/cutout.h"

#define OUT_VAL(k, v) yyjson_mut_obj_add_val(c->doc, c->out, k, v)
#define OUT_STR(k, v) yyjson_mut_obj_add_strcpy(c->doc, c->out, k, v)

static UwLayer *image_layer(ApiCall *c) {
    const char *id = api_str(c, "id");
    if (!id) id = api_str(c, "layer");
    if (!id) { api_fail(c, "缺少 id（图片图层的 ID，list_layers 查看）"); return NULL; }
    UwLayer *l = project_find_layer(E->proj, id, NULL, NULL);
    if (!l) { api_fail(c, "找不到图层 %s（list_layers 查看）", id); return NULL; }
    if (l->type != UW_LAYER_IMAGE) { api_fail(c, "图层 %s 不是图片图层", id); return NULL; }
    return l;
}

static void out_adjust(ApiCall *c, const UwLayer *l) { OUT_VAL("adjust", refl_to_json(c->doc, &REFL_ADJUST, &l->adjust)); }

static bool cmd_remove_background(ApiCall *c) {
    UwLayer *l = image_layer(c);
    if (!l) return false;
    const char *m = api_str(c, "method");
    int method = !m || !strcmp(m, "auto") ? 0 : !strcmp(m, "color") ? 1 : !strcmp(m, "ai") ? 2 : -1;
    if (method < 0) return api_fail(c, "method 需要 auto / color / ai");
    UwId id;
    snprintf(id, UW_ID_LEN, "%s", l->id);
    char err[300] = "", sum[200] = "";
    if (!editor_layer_cutout(id, method, (f32)api_num(c, "tolerance", 0), sum, sizeof sum, err, sizeof err)) return api_fail(c, "%s", err);
    l = project_find_layer(E->proj, id, NULL, NULL);
    OUT_STR("result", sum);
    if (l) OUT_STR("asset", l->asset);
    OUT_STR("note", "图层现在使用一张带透明背景的新图片，原图仍在素材里。用 look_at {layer} 看一眼边缘是否干净；不满意可以换 method 或调 tolerance 重做（先撤销或把图层的 asset 改回原图）。");
    return true;
}

static bool cmd_recolor(ApiCall *c) {
    UwLayer *l = image_layer(c);
    if (!l) return false;
    UwColor col;
    const char *hex = api_str(c, "color");
    if (!hex || !refl_color_from_hex(hex, &col)) return api_fail(c, "color 需要 #RRGGBB");
    const char *m = api_str(c, "mode");
    int mode = !m || !strcmp(m, "auto") ? -1 : !strcmp(m, "solid") ? 0 : !strcmp(m, "colorize") ? 1 : -2;
    if (mode == -2) return api_fail(c, "mode 需要 auto / solid / colorize");
    if (!editor_layer_recolor(l->id, col, (f32)api_num(c, "amount", 1.0), mode)) return api_fail(c, "换色失败");
    out_adjust(c, l);
    OUT_STR("note", "solid = 整体换成这个颜色并保留透明度（Logo、图标）；colorize = 着色并保留明暗（照片）。amount 调到 0 恢复原色。");
    return true;
}

static bool cmd_crop(ApiCall *c) {
    UwLayer *l = image_layer(c);
    if (!l) return false;
    UwImgAdj *a = &l->adjust;
    const UwAsset *as = project_find_asset(E->proj, l->asset);
    f32 iw = as && as->img_w > 0 ? (f32)as->img_w : 1, ih = as && as->img_h > 0 ? (f32)as->img_h : 1;
    const char *asp = api_str(c, "aspect");
    if (asp) {                   /* centred crop to a ratio, measured on the uncropped picture */
        int rw = 0, rh = 0;
        if (sscanf(asp, "%d:%d", &rw, &rh) != 2 || rw <= 0 || rh <= 0) return api_fail(c, "aspect 需要 宽:高，例如 16:9、1:1、3:4");
        f32 want = (f32)rw / (f32)rh, have = iw / ih;
        a->crop_l = a->crop_r = a->crop_t = a->crop_b = 0;
        if (have > want) a->crop_l = a->crop_r = (1.0f - want / have) * 0.5f;
        else a->crop_t = a->crop_b = (1.0f - have / want) * 0.5f;
    }
    static const char *keys[] = { "left", "top", "right", "bottom" };
    f32 *dst[] = { &a->crop_l, &a->crop_t, &a->crop_r, &a->crop_b };
    for (int i = 0; i < 4; i++)
        if (api_has(c, keys[i])) {
            f64 v = api_num(c, keys[i], 0);
            if (v < 0 || v > 0.9) return api_fail(c, "%s 需要 0~0.9（裁掉的比例）", keys[i]);
            *dst[i] = (f32)v;
        }
    if (a->crop_l + a->crop_r > 0.95f || a->crop_t + a->crop_b > 0.95f) { a->crop_l = a->crop_r = a->crop_t = a->crop_b = 0; return api_fail(c, "裁得太多：左右之和、上下之和都不能超过 0.95"); }
    if (api_bool(c, "fit_box", true)) {     /* the layer's box takes the shape of what is left, keeping its width */
        f32 nw = iw * (1 - a->crop_l - a->crop_r), nh = ih * (1 - a->crop_t - a->crop_b);
        if (nw > 0 && nh > 0 && l->w > 0) l->h = l->w * nh / nw;
    }
    editor_changed(false);
    out_adjust(c, l);
    yyjson_mut_obj_add_real(c->doc, c->out, "width", l->w);
    yyjson_mut_obj_add_real(c->doc, c->out, "height", l->h);
    return true;
}

static bool cmd_reset_image(ApiCall *c) {
    UwLayer *l = image_layer(c);
    if (!l) return false;
    memset(&l->adjust, 0, sizeof l->adjust);
    editor_changed(false);
    return true;
}

static const ApiCmd k_cmds[] = {
    { "remove_background", "图片编辑", API_MEDIA,
      "一键去除图片图层的背景（抠图），在本机完成。method = auto（默认：四周是单一颜色时按颜色去除，否则用 AI 抠图模型）/ color（纯色背景：Logo、产品图，边缘最干净；"
      "tolerance 0.02~0.45 控制和背景色相差多少以内算背景，默认 0.12）/ ai（照片、人物、复杂背景）。结果是一张带透明背景的新图片素材，图层改用它，原图保留。可撤销。",
      "{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\",\"description\":\"图片图层 ID\"},\"method\":{\"type\":\"string\",\"enum\":[\"auto\",\"color\",\"ai\"]},"
      "\"tolerance\":{\"type\":\"number\"}},\"required\":[\"id\"]}",
      cmd_remove_background, NULL },
    { "recolor_layer", "图片编辑", 0,
      "一键换色：把图片图层换成指定颜色。mode = auto（默认：带透明背景的图片整体换色，照片着色）/ solid（整体换成这个颜色，保留透明度；白色 Logo 换成品牌色、深色图标换成白色）/ "
      "colorize（着色，保留明暗）。amount 0~1 是强度，0 = 恢复原色。不改动素材。",
      "{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"color\":{\"type\":\"string\",\"description\":\"#RRGGBB\"},\"amount\":{\"type\":\"number\"},"
      "\"mode\":{\"type\":\"string\",\"enum\":[\"auto\",\"solid\",\"colorize\"]}},\"required\":[\"id\",\"color\"]}",
      cmd_recolor, NULL },
    { "crop_layer", "图片编辑", 0,
      "裁切图片图层：left / top / right / bottom 是四边各裁掉的比例 (0~0.9)；或 aspect 给出比例（如 1:1、16:9、3:4）做居中裁切，两者可以一起用（先按比例、再单独改某一边）。"
      "fit_box（默认 true）让图层的框变成裁切后的形状（宽度不变）。不改动素材，全部填 0 即恢复。",
      "{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"left\":{\"type\":\"number\"},\"top\":{\"type\":\"number\"},\"right\":{\"type\":\"number\"},\"bottom\":{\"type\":\"number\"},"
      "\"aspect\":{\"type\":\"string\"},\"fit_box\":{\"type\":\"boolean\"}},\"required\":[\"id\"]}",
      cmd_crop, NULL },
    { "reset_image_edits", "图片编辑", 0,
      "清除图片图层的全部编辑（裁切、翻转、调色、换色、圆角），恢复素材原样。其余编辑项用 update_layer 的 patch 设置："
      "{\"adjust\":{\"flip_h\":true,\"brightness\":0.1,\"contrast\":0.2,\"saturation\":-1,\"hue\":30,\"invert\":false,\"radius\":0.1}}（字段见 get_property_schema kind=layer 的 adjust）。",
      "{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"}},\"required\":[\"id\"]}",
      cmd_reset_image, NULL },
};

void api_register_image(void) { api_register(k_cmds, (int)UW_ARRAY_COUNT(k_cmds)); }
