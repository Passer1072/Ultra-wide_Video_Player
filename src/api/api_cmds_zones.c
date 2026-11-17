/* Display regions: side walls and the centre side areas can show the video blur extension or custom content. */
#include "api.h"
#include "../app/editor.h"
#include "../project/project_json.h"
#include "../project/refl.h"

static yyjson_mut_val *rect_obj(yyjson_mut_doc *d, UwRect r) {
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_obj_add_int(d, o, "x", (i64)lroundf(r.x));
    yyjson_mut_obj_add_int(d, o, "y", (i64)lroundf(r.y));
    yyjson_mut_obj_add_int(d, o, "w", (i64)lroundf(r.w));
    yyjson_mut_obj_add_int(d, o, "h", (i64)lroundf(r.h));
    return o;
}

/* template mode of a region: follow / custom / locked, the template it follows, the user's kept content */
static void region_template_json(yyjson_mut_doc *d, yyjson_mut_val *o, UwWallId w) {
    const UwWall *wl = &E->proj->walls[w];
    yyjson_mut_obj_add_str(d, o, "template_mode", ENUM_REGION_MODE[UW_CLAMP((int)wl->mode, 0, 2)]);
    if (wl->tpl_name[0]) yyjson_mut_obj_add_strcpy(d, o, "template", wl->tpl_name);
    if (uw_vec_len(wl->content)) {
        yyjson_mut_val *ca = yyjson_mut_obj(d);
        for (size_t i = 0; i < uw_vec_len(wl->content); i++)
            yyjson_mut_obj_add_strcpy(d, ca, wl->content[i].role, wl->content[i].text ? wl->content[i].text : wl->content[i].asset);
        yyjson_mut_obj_add_val(d, o, "kept_user_content", ca);
    }
}

static bool cmd_set_region_mode(ApiCall *c) {
    int w = wall_from_name(api_str(c, "region"));
    if (w < 0) return api_fail(c, "region 需要 left / right / center / bar_left / bar_right");
    int m = api_str(c, "mode") ? refl_enum_parse(ENUM_REGION_MODE, UW_REGION_MODE_COUNT, api_str(c, "mode")) : -1;
    if (m < 0) return api_fail(c, "mode 需要 follow (跟随模板) / custom (自定义) / locked (锁定)");
    E->proj->walls[w].mode = (UwRegionMode)m;
    if (api_bool(c, "forget_user_content", false)) {
        UwWall *wl = &E->proj->walls[w];
        for (size_t i = 0; i < uw_vec_len(wl->content); i++) uw_free(wl->content[i].text);
        uw_vec_clear(wl->content);
        for (size_t i = 0; i < uw_vec_len(wl->layers); i++) wl->layers[i].tpl_sig = project_layer_content_sig(&wl->layers[i]);
    }
    editor_changed(false);
    region_template_json(c->doc, c->out, (UwWallId)w);
    return true;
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
        yyjson_mut_obj_add_str(d, o, "display", uw_region_is_bar(w) && project_region_joined(p, w) ? "join" : project_region_custom(p, w) ? "custom" : "video_blur");
        if (!uw_region_is_bar(w) && project_region_joined(p, w)) yyjson_mut_obj_add_bool(d, o, "joined_with_side_area", true);
        const UwWallBg *bg = &p->walls[w].bg;
        yyjson_mut_obj_add_str(d, o, "background", ENUM_BG[bg->type]);
        yyjson_mut_obj_add_int(d, o, "layer_count", (i64)uw_vec_len(p->walls[w].layers));
        if (project_region_source(p, w) != w) yyjson_mut_obj_add_str(d, o, "follows", ENUM_WALL[project_region_source(p, w)]);
        region_template_json(d, o, w);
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
    {
        yyjson_mut_val *tc = yyjson_mut_arr(c->doc);
        yyjson_mut_arr_add_int(c->doc, tc, project_corner_x(p, 0));
        yyjson_mut_arr_add_int(c->doc, tc, project_corner_x(p, 1));
        yyjson_mut_obj_add_val(c->doc, c->out, "true_corners", tc);
        yyjson_mut_obj_add_bool(c->doc, c->out, "corner_correction", p->warp.on);
    }
    yyjson_mut_obj_add_val(c->doc, c->out, "video_window", rect_obj(c->doc, project_video_window(p)));
    yyjson_mut_obj_add_str(c->doc, c->out, "note",
                           "从左到右：左墙 | 中墙左侧区域 | 视频 | 中墙右侧区域 | 右墙。video_blur = 视频模糊延伸 (左右墙显示主视频模糊画面，中墙两侧区域显示中墙模糊填充)；"
                           "custom = 显示该区域自己的背景 (set_wall_background) 和图层 (add_*_layer 的 wall 参数用 bar_left / bar_right)；"
                           "join = 中墙侧区域与相邻的左 / 右墙联动，共用那面墙的背景并连成一整块画面 (背景在 left / right 上设置)。"
                           "任一中墙侧区域为 custom 时，视频会缩放到两侧区域之间的 video_window 内。"
                           "true_corners 是墙面真正拐弯的画布 x 位置（不一定等于分界线）：重要的文字和 Logo 要离开它们，横线、照片不要横跨它们。");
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
    if (mode && !strcmp(mode, "join")) {
        if (!uw_region_is_bar(w)) return api_fail(c, "只有中墙两侧区域 (bar_left / bar_right) 可以设为 join（与相邻的左 / 右墙联动）");
        UwWallId nb = project_join_wall((UwWallId)w);
        if (p->walls[project_region_source(p, nb)].bg.type == UW_BG_VIDEO_BLUR)
            return api_fail(c, "%s现在是视频模糊延伸，无法联动；请先 set_zone {zone:%s, mode:custom} 并设置它的背景", project_wall_name(nb), ENUM_WALL[nb]);
        p->walls[w].join = true;
        media = true;
    } else if (mode) {
        p->walls[w].join = false;
        if (!strcmp(mode, "video_blur")) {
            if (bg->type != UW_BG_VIDEO_BLUR) { bg->custom_type = bg->type; bg->type = UW_BG_VIDEO_BLUR; media = true; }
        } else if (!strcmp(mode, "custom")) {
            if (bg->type == UW_BG_VIDEO_BLUR) {
                UwBgType t = bg->custom_type;
                if (t == UW_BG_VIDEO_BLUR || (int)t < 0 || t >= UW_BG_COUNT) t = UW_BG_GRADIENT;
                bg->type = t;
                media = true;
            }
        } else return api_fail(c, "mode 需要 video_blur / custom / join");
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
    { "set_zone", "画布与墙面", 0, "设置显示区域：zone = left / right / bar_left (中墙左侧区域) / bar_right (中墙右侧区域)；mode = video_blur 显示视频模糊延伸，custom 显示自定义背景与图层，join（只用于 bar_left / bar_right）与相邻的左 / 右墙联动："
      "两块区域合成一整块画面，相邻墙的背景（动效、渐变、图片）连续地画过交界线，墙上的图层也可以伸进来，这是让墙角看不出来的最好办法；blur_mirror 模糊延伸时是否镜像衔接；bar_width 中墙两侧区域宽度 (像素，0 = 自动，即 16:9 视频两侧的空白)。", S("{\"type\":\"object\",\"properties\":{\"zone\":{\"type\":\"string\",\"enum\":[\"left\",\"right\",\"bar_left\",\"bar_right\"]},\"mode\":{\"type\":\"string\",\"enum\":[\"video_blur\",\"custom\",\"join\"]},\"blur_mirror\":{\"type\":\"boolean\"},\"bar_width\":{\"type\":\"integer\"}},\"required\":[\"zone\"]}"), cmd_set_zone },
    { "set_region_mode", "墙面", 0,
      "设置区域对模板的跟随方式：follow 跟随模板 (换模板时换外观，用户改过的文字/图片按角色保留，用户自己加的图层保留) / custom 自定义 (以当前外观为准，换模板不改动它) / "
      "locked 锁定 (换模板和编辑都不改变它)。forget_user_content=true 清除为该区域保留的用户内容。",
      "{\"type\":\"object\",\"properties\":{\"region\":{\"type\":\"string\",\"enum\":[\"left\",\"right\",\"center\",\"bar_left\",\"bar_right\"]},\"mode\":{\"type\":\"string\",\"enum\":[\"follow\",\"custom\",\"locked\"]},\"forget_user_content\":{\"type\":\"boolean\"}},\"required\":[\"region\",\"mode\"]}", cmd_set_region_mode },
};

void api_register_zones(void) { api_register(k_zone_cmds, (int)UW_ARRAY_COUNT(k_zone_cmds)); }
