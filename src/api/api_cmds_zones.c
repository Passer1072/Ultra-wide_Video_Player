/* Display regions: side walls and the centre side areas can show the video blur extension or custom content. */
#include "api.h"
#include "../app/editor.h"
#include "../project/project_json.h"

static yyjson_mut_val *rect_obj(yyjson_mut_doc *d, UwRect r) {
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_obj_add_int(d, o, "x", (i64)lroundf(r.x));
    yyjson_mut_obj_add_int(d, o, "y", (i64)lroundf(r.y));
    yyjson_mut_obj_add_int(d, o, "w", (i64)lroundf(r.w));
    yyjson_mut_obj_add_int(d, o, "h", (i64)lroundf(r.h));
    return o;
}

static const UwWallId k_zones[] = { UW_WALL_LEFT, UW_ZONE_BAR_LEFT, UW_ZONE_BAR_RIGHT, UW_WALL_RIGHT };

static yyjson_mut_val *zones_json(yyjson_mut_doc *d) {
    UwProject *p = E->proj;
    yyjson_mut_val *arr = yyjson_mut_arr(d);
    for (int i = 0; i < 4; i++) {
        UwWallId w = k_zones[i];
        yyjson_mut_val *o = yyjson_mut_obj(d);
        yyjson_mut_obj_add_str(d, o, "zone", ENUM_WALL[w]);
        yyjson_mut_obj_add_str(d, o, "name", project_wall_name(w));
        yyjson_mut_obj_add_val(d, o, "rect", rect_obj(d, project_wall_rect(p, w)));
        yyjson_mut_obj_add_str(d, o, "display", project_region_custom(p, w) ? "custom" : "video_blur");
        const UwWallBg *bg = &p->walls[w].bg;
        yyjson_mut_obj_add_str(d, o, "background", ENUM_BG[bg->type]);
        yyjson_mut_obj_add_int(d, o, "layer_count", (i64)uw_vec_len(p->walls[w].layers));
        if (project_region_source(p, w) != w) yyjson_mut_obj_add_str(d, o, "follows", ENUM_WALL[project_region_source(p, w)]);
        yyjson_mut_arr_append(arr, o);
    }
    return arr;
}

static bool cmd_get_zones(ApiCall *c) {
    UwProject *p = E->proj;
    yyjson_mut_val *zs = zones_json(c->doc);
    yyjson_mut_obj_add_val(c->doc, c->out, "zones", zs);
    yyjson_mut_obj_add_int(c->doc, c->out, "bar_width", (i64)lroundf(project_bar_width(p)));
    yyjson_mut_obj_add_bool(c->doc, c->out, "bar_width_auto", p->bar_width <= 0);
    yyjson_mut_obj_add_val(c->doc, c->out, "video_window", rect_obj(c->doc, project_video_window(p)));
    yyjson_mut_obj_add_str(c->doc, c->out, "note",
                           "从左到右：左墙 | 中墙左侧区域 | 视频 | 中墙右侧区域 | 右墙。video_blur = 视频模糊延伸 (左右墙显示主视频模糊画面，中墙两侧区域显示中墙模糊填充)；"
                           "custom = 显示该区域自己的背景 (set_wall_background) 和图层 (add_*_layer 的 wall 参数用 bar_left / bar_right)。"
                           "任一中墙侧区域为 custom 时，视频会缩放到两侧区域之间的 video_window 内。");
    return true;
}

static bool cmd_set_zone(ApiCall *c) {
    UwProject *p = E->proj;
    int w = wall_from_name(api_str(c, "zone"));
    if (w < 0 || w == UW_WALL_CENTER) return api_fail(c, "zone 需要 left / right / bar_left / bar_right");
    if (project_region_source(p, (UwWallId)w) != (UwWallId)w)
        return api_fail(c, "%s 当前跟随左侧 (wall_link=%s)，请修改左侧区域，或先用 set_project_settings 把 wall_link 设为 none", project_wall_name((UwWallId)w), ENUM_LINK[p->wall_link]);
    UwWallBg *bg = &p->walls[w].bg;
    bool media = false;
    const char *mode = api_str(c, "mode");
    if (mode) {
        if (!strcmp(mode, "video_blur")) {
            if (bg->type != UW_BG_VIDEO_BLUR) { bg->custom_type = bg->type; bg->type = UW_BG_VIDEO_BLUR; media = true; }
        } else if (!strcmp(mode, "custom")) {
            if (bg->type == UW_BG_VIDEO_BLUR) {
                UwBgType t = bg->custom_type;
                if (t == UW_BG_VIDEO_BLUR || (int)t < 0 || t >= UW_BG_COUNT) t = UW_BG_GRADIENT;
                bg->type = t;
                media = true;
            }
        } else return api_fail(c, "mode 需要 video_blur / custom");
    }
    if (api_has(c, "blur_mirror")) bg->blur_mirror = api_bool(c, "blur_mirror", true);
    if (api_has(c, "bar_width")) {
        int bw = (int)api_num(c, "bar_width", 0);
        UwRect C = project_wall_rect(p, UW_WALL_CENTER);
        if (bw < 0 || bw > (int)(C.w * 0.5f) - 16) return api_fail(c, "bar_width 需要 0 (自动) 到 %d 像素", (int)(C.w * 0.5f) - 16);
        p->bar_width = bw;
    }
    editor_changed(media);
    yyjson_mut_obj_add_val(c->doc, c->out, "zones", zones_json(c->doc));
    yyjson_mut_obj_add_int(c->doc, c->out, "bar_width", (i64)lroundf(project_bar_width(p)));
    yyjson_mut_obj_add_val(c->doc, c->out, "video_window", rect_obj(c->doc, project_video_window(p)));
    if (mode && !strcmp(mode, "custom")) yyjson_mut_obj_add_str(c->doc, c->out, "next", "可用 set_wall_background 设置该区域背景，用 add_text_layer / add_image_layer 等 (wall 填该区域) 添加内容。");
    return true;
}

#define S(x) x
static const ApiCmd k_zone_cmds[] = {
    { "get_zones", "画布与墙面", API_READ, "查看四个可自定义显示区域 (左墙、中墙左侧区域、中墙右侧区域、右墙) 的位置、显示方式 (video_blur 视频模糊延伸 / custom 自定义内容)、背景与图层数量，以及视频窗口位置。", NULL, cmd_get_zones },
    { "set_zone", "画布与墙面", 0, "设置显示区域：zone = left / right / bar_left (中墙左侧区域) / bar_right (中墙右侧区域)；mode = video_blur 显示视频模糊延伸，或 custom 显示自定义背景与图层；blur_mirror 模糊延伸时是否镜像衔接；bar_width 中墙两侧区域宽度 (像素，0 = 自动，即 16:9 视频两侧的空白)。", S("{\"type\":\"object\",\"properties\":{\"zone\":{\"type\":\"string\",\"enum\":[\"left\",\"right\",\"bar_left\",\"bar_right\"]},\"mode\":{\"type\":\"string\",\"enum\":[\"video_blur\",\"custom\"]},\"blur_mirror\":{\"type\":\"boolean\"},\"bar_width\":{\"type\":\"integer\"}},\"required\":[\"zone\"]}"), cmd_set_zone },
};

void api_register_zones(void) { api_register(k_zone_cmds, (int)UW_ARRAY_COUNT(k_zone_cmds)); }
