#include "project_json.h"

const char *const ENUM_FIT[] = { "contain", "cover", "stretch", "custom", "original" };
const char *const ENUM_TRACK_KIND[] = { "video", "audio" };
const char *const ENUM_FILL[] = { "blur", "mirror", "edge", "color", "gradient", "none" };
const char *const ENUM_TRANSITION[] = { "cut", "crossfade", "fade_black" };
const char *const ENUM_LAYER_TYPE[] = { "image", "text", "video", "effect", "shape" };
const char *const ENUM_BLEND[] = { "normal", "add", "screen", "multiply" };
const char *const ENUM_ANIM_IN[] = { "none", "fade", "slide_up", "slide_down", "slide_left", "slide_right", "zoom", "typewriter", "blur" };
const char *const ENUM_ANIM_LOOP[] = { "none", "float", "breathe", "pulse", "sway", "rotate", "marquee", "shine" };
const char *const ENUM_EFFECT[] = { "flow_gradient", "particles", "light_sweep", "aurora", "dot_grid", "ambient", "starfield", "plexus",
                                    "waves", "smoke", "rays", "grid", "ripple", "hexgrid", "confetti", "datastream" };
const char *const ENUM_BG[] = { "color", "gradient", "image", "video", "effect", "video_blur" };
const char *const ENUM_LINK[] = { "none", "copy", "mirror" };
const char *const ENUM_ASSET[] = { "video", "image", "audio", "font" };
const char *const ENUM_EASE[] = { "linear", "ease_in", "ease_out", "ease_in_out", "hold" };
const char *const ENUM_WALL[] = { "left", "center", "right", "bar_left", "bar_right" };
const char *const ENUM_REGION_MODE[] = { "follow", "custom", "locked" };
const char *const ENUM_PROP[] = { "x", "y", "scale", "rotation", "opacity" };

#define ENUMF(st, fld, arr, n, doc) { #fld, RF_ENUM, offsetof(st, fld), arr, n, 0, 0, NULL, doc }

static const ReflField FILL_FIELDS[] = {
    ENUMF(UwFill, mode, ENUM_FILL, UW_FILL_COUNT, "黑边填充方式: blur 模糊延伸 / mirror 镜像 / edge 边缘拉伸 / color 纯色 / gradient 渐变 / none 黑色"),
    RF(UwFill, blur, RF_F32, 0, 1, "模糊强度 0~1"),
    RF(UwFill, brightness, RF_F32, 0, 2, "背景亮度, 1 为原始"),
    RF(UwFill, saturation, RF_F32, 0, 2, "背景饱和度, 1 为原始"),
    RF(UwFill, zoom, RF_F32, 1, 3, "背景额外放大倍数"),
    RF(UwFill, vignette, RF_F32, 0, 1, "暗角强度"),
    RF(UwFill, feather, RF_F32, 0, 0.2, "清晰视频边缘羽化宽度(占视频宽度比例)"),
    RF(UwFill, shadow, RF_F32, 0, 1, "清晰视频投影强度"),
    RF(UwFill, smooth, RF_F32, 0, 0.95, "背景时间平滑(防闪烁)"),
    RF(UwFill, tint, RF_COLOR, 0, 0, "叠加色调, alpha 为强度"),
    RF(UwFill, color1, RF_COLOR, 0, 0, "纯色/渐变 颜色1"),
    RF(UwFill, color2, RF_COLOR, 0, 0, "渐变 颜色2"),
    RF(UwFill, angle, RF_F32, -360, 360, "渐变角度(度), 0 从左到右, 90 从上到下"),
};
const ReflStruct REFL_FILL = { "Fill", FILL_FIELDS, (int)UW_ARRAY_COUNT(FILL_FIELDS) };

static const ReflField CLIP_FIELDS[] = {
    RF(UwClip, id, RF_ID, 0, 0, "片段 ID (只读)"),
    RF(UwClip, asset, RF_ID, 0, 0, "引用的视频素材 ID"),
    RF(UwClip, in, RF_F64, 0, 1e7, "入点(秒)"),
    RF(UwClip, out, RF_F64, 0, 1e7, "出点(秒), 0 表示到素材结尾"),
    ENUMF(UwClip, fit, ENUM_FIT, UW_FIT_COUNT, "在视频画面框里的适配: contain 完整显示 / cover 铺满裁切 / stretch 拉伸填满 / original 原始像素 / custom 自定义缩放与偏移"),
    RF(UwClip, scale, RF_F32, 0.1, 10, "custom 适配时相对完整显示的缩放倍数"),
    RF(UwClip, offset_x, RF_F32, -2, 2, "custom 适配时水平偏移(占中墙宽度比例)"),
    RF(UwClip, offset_y, RF_F32, -2, 2, "custom 适配时垂直偏移(占中墙高度比例)"),
    RF(UwClip, fill_override, RF_BOOL, 0, 0, "是否使用片段自己的填充参数(否则使用项目默认)"),
    RFS(UwClip, fill, &REFL_FILL, "片段自己的填充参数"),
    RF(UwClip, volume, RF_F32, 0, 2, "音量 0~2"),
    RF(UwClip, muted, RF_BOOL, 0, 0, "静音"),
    ENUMF(UwClip, transition, ENUM_TRANSITION, UW_TR_COUNT, "切换到下一片段的转场: cut 硬切 / crossfade 交叉淡化 / fade_black 黑场过渡"),
    RF(UwClip, transition_dur, RF_F64, 0, 10, "转场时长(秒)"),
    RF(UwClip, own_frame, RF_BOOL, 0, 0, "使用自己的位置与大小 (frame)，而不是项目的视频画面框"),
    RFA(UwClip, frame, RF_F32ARR, 4, "own_frame 时的位置与大小 [x, y, w, h]，占中墙宽高的比例"),
};

static const ReflField TRACK_FIELDS[] = {
    RF(UwTrack, id, RF_ID, 0, 0, "轨道 ID (只读)"),
    ENUMF(UwTrack, kind, ENUM_TRACK_KIND, UW_TRACK_KIND_COUNT, "video 视频轨 / audio 音轨 (创建后不可改)"),
    RF(UwTrack, name, RF_ID, 0, 0, "轨道名称 (空 = V2 / A2 ...)"),
    RF(UwTrack, hidden, RF_BOOL, 0, 0, "隐藏 (视频轨)"),
    RF(UwTrack, muted, RF_BOOL, 0, 0, "静音"),
    RF(UwTrack, locked, RF_BOOL, 0, 0, "锁定 (时间轴上不能拖动)"),
    RF(UwTrack, volume, RF_F32, 0, 2, "轨道音量 0~2"),
};
const ReflStruct REFL_TRACK = { "Track", TRACK_FIELDS, (int)UW_ARRAY_COUNT(TRACK_FIELDS) };

static const ReflField TCLIP_FIELDS[] = {
    RF(UwTrackClip, id, RF_ID, 0, 0, "片段 ID (只读)"),
    RF(UwTrackClip, track, RF_ID, 0, 0, "所在轨道 ID"),
    RF(UwTrackClip, asset, RF_ID, 0, 0, "素材 ID (视频 / 图片 / 音频)"),
    RF(UwTrackClip, start, RF_F64, 0, 1e7, "在时间轴上的开始时间 (秒)"),
    RF(UwTrackClip, in, RF_F64, 0, 1e7, "素材入点 (秒)"),
    RF(UwTrackClip, out, RF_F64, 0, 1e7, "素材出点 (秒)，0 = 到素材结尾"),
    RFA(UwTrackClip, frame, RF_F32ARR, 4, "画面位置与大小 [x, y, w, h]，占中墙宽高的比例；w=0 表示使用视频画面框"),
    ENUMF(UwTrackClip, fit, ENUM_FIT, UW_FIT_COUNT, "画面在位置框里的适配"),
    RF(UwTrackClip, opacity, RF_F32, 0, 1, "不透明度"),
    ENUMF(UwTrackClip, blend, ENUM_BLEND, UW_BLEND_COUNT, "混合模式"),
    RF(UwTrackClip, volume, RF_F32, 0, 2, "音量 0~2"),
    RF(UwTrackClip, muted, RF_BOOL, 0, 0, "静音"),
    RF(UwTrackClip, fade_in, RF_F32, 0, 30, "淡入 (秒)"),
    RF(UwTrackClip, fade_out, RF_F32, 0, 30, "淡出 (秒)"),
};
const ReflStruct REFL_TCLIP = { "TrackClip", TCLIP_FIELDS, (int)UW_ARRAY_COUNT(TCLIP_FIELDS) };
const ReflStruct REFL_CLIP = { "Clip", CLIP_FIELDS, (int)UW_ARRAY_COUNT(CLIP_FIELDS) };

static const ReflField TEXT_FIELDS[] = {
    RF(UwText, text, RF_STR, 0, 0, "文字内容, 支持 \\n 换行"),
    RF(UwText, font, RF_STR, 0, 0, "字体: 内置 'Noto Sans SC' / 'Inter', 或系统字体文件路径"),
    RF(UwText, font_asset, RF_ID, 0, 0, "已嵌入的字体素材 ID(可选)"),
    RF(UwText, size, RF_F32, 8, 1000, "字号(画布像素), 墙高 1080"),
    RF(UwText, weight, RF_INT, 100, 900, "字重 300 细 / 400 常规 / 500 中 / 700 粗 / 900 黑"),
    RF(UwText, color, RF_COLOR, 0, 0, "文字颜色"),
    RF(UwText, gradient, RF_BOOL, 0, 0, "是否使用上下渐变色"),
    RF(UwText, color2, RF_COLOR, 0, 0, "渐变第二色(底部)"),
    RF(UwText, letter_spacing, RF_F32, -50, 400, "字间距(像素)"),
    RF(UwText, line_height, RF_F32, 0.6, 4, "行高倍数"),
    RF(UwText, align, RF_INT, 0, 3, "水平对齐 0 左 / 1 居中 / 2 右 / 3 两端对齐"),
    RF(UwText, box_mode, RF_INT, 0, 2, "文本框: 0 自动大小 / 1 固定宽度自动换行(宽度=图层 w) / 2 固定宽高(图层 w×h)"),
    RF(UwText, valign, RF_INT, 0, 2, "固定宽高时的垂直对齐 0 顶 / 1 居中 / 2 底"),
    RF(UwText, para_before, RF_F32, 0, 400, "段前间距(像素)"),
    RF(UwText, para_after, RF_F32, 0, 400, "段后间距(像素)"),
    RF(UwText, indent, RF_F32, 0, 10, "首行缩进(字符数)"),
    RF(UwText, italic, RF_BOOL, 0, 0, "倾斜"),
    RF(UwText, underline, RF_BOOL, 0, 0, "下划线"),
    RF(UwText, strike, RF_BOOL, 0, 0, "删除线"),
    RF(UwText, vertical, RF_BOOL, 0, 0, "竖排(从上到下)"),
    RF(UwText, stroke, RF_F32, 0, 40, "描边宽度(像素)"),
    RF(UwText, stroke_color, RF_COLOR, 0, 0, "描边颜色"),
    RF(UwText, shadow, RF_F32, 0, 80, "阴影模糊(像素), 0 关闭"),
    RF(UwText, shadow_color, RF_COLOR, 0, 0, "阴影颜色"),
    RF(UwText, shadow_dx, RF_F32, -100, 100, "阴影水平偏移"),
    RF(UwText, shadow_dy, RF_F32, -100, 100, "阴影垂直偏移"),
};
const ReflStruct REFL_TEXT = { "Text", TEXT_FIELDS, (int)UW_ARRAY_COUNT(TEXT_FIELDS) };

static const ReflField LAYER_FIELDS[] = {
    RF(UwLayer, id, RF_ID, 0, 0, "图层 ID (只读)"),
    RF(UwLayer, name, RF_STR, 0, 0, "图层名称"),
    ENUMF(UwLayer, type, ENUM_LAYER_TYPE, UW_LAYER_TYPE_COUNT, "类型(创建后不可改)"),
    RF(UwLayer, visible, RF_BOOL, 0, 0, "是否可见"),
    RF(UwLayer, locked, RF_BOOL, 0, 0, "是否锁定(编辑器中不可拖动)"),
    RF(UwLayer, x, RF_F32, -20000, 20000, "中心点 X (相对所在墙左边缘, 画布像素)"),
    RF(UwLayer, y, RF_F32, -20000, 20000, "中心点 Y (相对墙顶部, 画布像素, 墙高 1080)"),
    RF(UwLayer, w, RF_F32, 1, 20000, "宽度(像素)"),
    RF(UwLayer, h, RF_F32, 1, 20000, "高度(像素)"),
    RF(UwLayer, scale, RF_F32, 0.01, 50, "缩放"),
    RF(UwLayer, rotation, RF_F32, -3600, 3600, "旋转角度(度, 顺时针)"),
    RF(UwLayer, opacity, RF_F32, 0, 1, "不透明度"),
    ENUMF(UwLayer, blend, ENUM_BLEND, UW_BLEND_COUNT, "混合模式"),
    RF(UwLayer, start, RF_F64, 0, 1e7, "开始时间(秒); start>=end 表示全程显示"),
    RF(UwLayer, end, RF_F64, 0, 1e7, "结束时间(秒)"),
    RF(UwLayer, anchor_clip, RF_ID, 0, 0, "锚定的播放列表片段 ID; 设置后 start/end 相对该片段"),
    ENUMF(UwLayer, anim_in, ENUM_ANIM_IN, UW_IN_COUNT, "入场动画"),
    ENUMF(UwLayer, anim_out, ENUM_ANIM_IN, UW_IN_COUNT, "出场动画(反向播放)"),
    RF(UwLayer, in_dur, RF_F32, 0, 30, "入场时长(秒)"),
    RF(UwLayer, out_dur, RF_F32, 0, 30, "出场时长(秒)"),
    ENUMF(UwLayer, loop, ENUM_ANIM_LOOP, UW_LOOP_COUNT, "循环动画: float 漂浮 / breathe 呼吸缩放 / pulse 明暗脉动 / sway 摇摆 / rotate 旋转 / marquee 跑马灯滚动 / shine 扫光"),
    RF(UwLayer, loop_speed, RF_F32, 0, 10, "循环动画速度"),
    RF(UwLayer, loop_amount, RF_F32, 0, 1, "循环动画幅度"),
    RF(UwLayer, asset, RF_ID, 0, 0, "图片/视频素材 ID"),
    ENUMF(UwLayer, fit, ENUM_FIT, UW_FIT_COUNT, "素材在图层框内的适配"),
    RF(UwLayer, video_mute, RF_BOOL, 0, 0, "视频图层静音"),
    RF(UwLayer, video_volume, RF_F32, 0, 2, "视频图层音量"),
    RFS(UwLayer, text, &REFL_TEXT, "文字属性(文字图层)"),
    ENUMF(UwLayer, effect, ENUM_EFFECT, UW_FX_COUNT, "程序化动效类型(动效图层)"),
    RFA(UwLayer, fx, RF_F32ARR, 8, "动效参数 [速度, 密度, 大小, 强度, ...] 各 0~2"),
    RFA(UwLayer, fx_colors, RF_COLORARR, 4, "动效配色(最多 4 色)"),
    RF(UwLayer, shape_color, RF_COLOR, 0, 0, "形状图层填充色"),
    RF(UwLayer, shape_radius, RF_F32, 0, 2000, "形状圆角"),
    RF(UwLayer, role, RF_ID, 0, 0, "模板内容角色 (title 标题 / subtitle 副标题 / logo / slogan ...)：换模板时用户填写的内容按角色带到新模板"),
    RF(UwLayer, from_template, RF_BOOL, 0, 0, "由模板创建 (换模板时会被新模板替换；用户自己添加的图层会保留)"),
    RF(UwLayer, tpl_sig, RF_INT, 0, 0x7FFFFFFF, "模板原始内容签名 (内部使用)"),
};
const ReflStruct REFL_LAYER = { "Layer", LAYER_FIELDS, (int)UW_ARRAY_COUNT(LAYER_FIELDS) };

static const ReflField WALLBG_FIELDS[] = {
    ENUMF(UwWallBg, type, ENUM_BG, UW_BG_COUNT, "背景类型: color 纯色 / gradient 渐变 / image 图片 / video 循环视频 / effect 程序化动效 / video_blur 视频模糊延伸 (左右墙显示主视频的模糊画面；中墙两侧区域显示中墙的模糊填充)"),
    RF(UwWallBg, c1, RF_COLOR, 0, 0, "颜色1"),
    RF(UwWallBg, c2, RF_COLOR, 0, 0, "颜色2(渐变)"),
    RF(UwWallBg, angle, RF_F32, -360, 360, "渐变角度"),
    RF(UwWallBg, asset, RF_ID, 0, 0, "图片/视频素材 ID"),
    ENUMF(UwWallBg, fit, ENUM_FIT, UW_FIT_COUNT, "素材适配"),
    ENUMF(UwWallBg, effect, ENUM_EFFECT, UW_FX_COUNT, "动效类型"),
    RFA(UwWallBg, fx, RF_F32ARR, 8, "动效参数 [速度, 密度, 大小, 强度, ...]"),
    RFA(UwWallBg, fx_colors, RF_COLORARR, 4, "动效配色"),
    RF(UwWallBg, ambient, RF_F32, 0, 1, "主视频氛围光延伸强度"),
    RF(UwWallBg, ambient_reach, RF_F32, 0, 1, "氛围光延伸距离(占墙宽比例)"),
    ENUMF(UwWallBg, custom_type, ENUM_BG, UW_BG_COUNT, "切回自定义内容时恢复的背景类型"),
    RF(UwWallBg, blur_mirror, RF_BOOL, 0, 0, "视频模糊延伸时水平镜像，使墙角两侧画面衔接"),
};
const ReflStruct REFL_WALLBG = { "WallBackground", WALLBG_FIELDS, (int)UW_ARRAY_COUNT(WALLBG_FIELDS) };

int wall_from_name(const char *s) {
    if (!s) return -1;
    if (!uw_stricmp(s, "left") || !strcmp(s, "左墙") || !strcmp(s, "左")) return UW_WALL_LEFT;
    if (!uw_stricmp(s, "center") || !uw_stricmp(s, "middle") || !strcmp(s, "中墙") || !strcmp(s, "中")) return UW_WALL_CENTER;
    if (!uw_stricmp(s, "right") || !strcmp(s, "右墙") || !strcmp(s, "右")) return UW_WALL_RIGHT;
    if (!uw_stricmp(s, "bar_left") || !strcmp(s, "中墙左侧区域") || !strcmp(s, "中墙左侧") || !strcmp(s, "左侧区域")) return UW_ZONE_BAR_LEFT;
    if (!uw_stricmp(s, "bar_right") || !strcmp(s, "中墙右侧区域") || !strcmp(s, "中墙右侧") || !strcmp(s, "右侧区域")) return UW_ZONE_BAR_RIGHT;
    return -1;
}

/* ---- writers ---------------------------------------------------------------------------- */
yyjson_mut_val *clip_to_json(yyjson_mut_doc *doc, const UwClip *c) { return refl_to_json(doc, &REFL_CLIP, c); }

yyjson_mut_val *layer_to_json(yyjson_mut_doc *doc, const UwLayer *l) {
    yyjson_mut_val *o = refl_to_json(doc, &REFL_LAYER, l);
    yyjson_mut_val *keys = NULL;
    for (int p = 0; p < UW_PROP_COUNT; p++) {
        size_t n = uw_vec_len(l->keys[p]);
        if (!n) continue;
        if (!keys) keys = yyjson_mut_obj(doc);
        yyjson_mut_val *arr = yyjson_mut_arr(doc);
        for (size_t i = 0; i < n; i++) {
            yyjson_mut_val *k = yyjson_mut_arr(doc);
            yyjson_mut_arr_add_real(doc, k, l->keys[p][i].t);
            yyjson_mut_arr_add_real(doc, k, l->keys[p][i].v);
            yyjson_mut_arr_add_str(doc, k, ENUM_EASE[UW_CLAMP((int)l->keys[p][i].ease, 0, UW_EASE_COUNT - 1)]);
            yyjson_mut_arr_append(arr, k);
        }
        yyjson_mut_obj_add_val(doc, keys, ENUM_PROP[p], arr);
    }
    if (keys) yyjson_mut_obj_add_val(doc, o, "keys", keys);
    return o;
}

yyjson_mut_val *asset_to_json(yyjson_mut_doc *doc, const UwAsset *a) {
    yyjson_mut_val *o = yyjson_mut_obj(doc);
    yyjson_mut_obj_add_strcpy(doc, o, "id", a->id);
    yyjson_mut_obj_add_str(doc, o, "type", ENUM_ASSET[UW_CLAMP((int)a->type, 0, UW_ASSET_TYPE_COUNT - 1)]);
    yyjson_mut_obj_add_strcpy(doc, o, "name", a->name ? a->name : "");
    if (a->src_path) yyjson_mut_obj_add_strcpy(doc, o, "src", a->src_path);
    if (a->blob) yyjson_mut_obj_add_strcpy(doc, o, "blob", a->blob);
    yyjson_mut_obj_add_int(doc, o, "size", a->size);
    yyjson_mut_obj_add_uint(doc, o, "crc", a->crc);
    yyjson_mut_val *i = yyjson_mut_obj(doc);
    const MediaInfo *m = &a->info;
    yyjson_mut_obj_add_real(doc, i, "duration", m->duration);
    yyjson_mut_obj_add_int(doc, i, "width", m->width ? m->width : a->img_w);
    yyjson_mut_obj_add_int(doc, i, "height", m->height ? m->height : a->img_h);
    yyjson_mut_obj_add_real(doc, i, "fps", m->fps);
    yyjson_mut_obj_add_bool(doc, i, "has_video", m->has_video);
    yyjson_mut_obj_add_bool(doc, i, "has_audio", m->has_audio);
    yyjson_mut_obj_add_bool(doc, i, "is_image", m->is_image);
    yyjson_mut_obj_add_int(doc, i, "rotation", m->rotation);
    yyjson_mut_obj_add_strcpy(doc, i, "vcodec", m->vcodec);
    yyjson_mut_obj_add_strcpy(doc, i, "acodec", m->acodec);
    yyjson_mut_obj_add_strcpy(doc, i, "pix_fmt", m->pix_fmt);
    yyjson_mut_obj_add_int(doc, i, "bit_depth", m->bit_depth);
    yyjson_mut_obj_add_bool(doc, i, "hdr", m->hdr);
    yyjson_mut_obj_add_val(doc, o, "info", i);
    return o;
}

yyjson_mut_val *project_to_json_val(yyjson_mut_doc *doc, const UwProject *p) {
    yyjson_mut_val *root = yyjson_mut_obj(doc);
    yyjson_mut_obj_add_str(doc, root, "format", "uwv");
    yyjson_mut_obj_add_int(doc, root, "version", UW_PROJECT_VERSION);
    yyjson_mut_obj_add_str(doc, root, "app", UW_APP_NAME " " UW_APP_VERSION);
    yyjson_mut_obj_add_strcpy(doc, root, "title", p->title ? p->title : "");
    yyjson_mut_val *cv = yyjson_mut_obj(doc);
    yyjson_mut_obj_add_int(doc, cv, "width", p->canvas_w);
    yyjson_mut_obj_add_int(doc, cv, "height", p->canvas_h);
    yyjson_mut_val *sp = yyjson_mut_arr(doc);
    yyjson_mut_arr_add_int(doc, sp, p->split[0]);
    yyjson_mut_arr_add_int(doc, sp, p->split[1]);
    yyjson_mut_obj_add_val(doc, cv, "split", sp);
    yyjson_mut_obj_add_int(doc, cv, "safe_margin", p->safe_margin);
    yyjson_mut_obj_add_int(doc, cv, "bar_width", p->bar_width);
    if (project_video_frame_manual(p)) {
        yyjson_mut_val *vf = yyjson_mut_arr(doc);
        for (int k = 0; k < 4; k++) yyjson_mut_arr_add_real(doc, vf, p->vframe[k]);
        yyjson_mut_obj_add_val(doc, cv, "video_frame", vf);
    }
    if (p->bars_follow) yyjson_mut_obj_add_str(doc, cv, "bars_follow", "clip");
    yyjson_mut_obj_add_val(doc, root, "canvas", cv);
    yyjson_mut_val *tr = yyjson_mut_arr(doc);
    for (size_t i = 0; i < uw_vec_len(p->tracks); i++) yyjson_mut_arr_append(tr, refl_to_json(doc, &REFL_TRACK, &p->tracks[i]));
    yyjson_mut_obj_add_val(doc, root, "tracks", tr);
    yyjson_mut_val *tc = yyjson_mut_arr(doc);
    for (size_t i = 0; i < uw_vec_len(p->tclips); i++) yyjson_mut_arr_append(tc, refl_to_json(doc, &REFL_TCLIP, &p->tclips[i]));
    yyjson_mut_obj_add_val(doc, root, "track_clips", tc);
    yyjson_mut_obj_add_bool(doc, root, "loop", p->loop);
    yyjson_mut_obj_add_str(doc, root, "wall_link", ENUM_LINK[UW_CLAMP((int)p->wall_link, 0, 2)]);
    yyjson_mut_obj_add_real(doc, root, "master_volume", p->master_volume);
    yyjson_mut_val *bgm = yyjson_mut_obj(doc);
    yyjson_mut_obj_add_strcpy(doc, bgm, "asset", p->bgm_asset);
    yyjson_mut_obj_add_real(doc, bgm, "volume", p->bgm_volume);
    yyjson_mut_obj_add_val(doc, root, "bgm", bgm);
    yyjson_mut_obj_add_uint(doc, root, "id_counter", p->id_counter);
    yyjson_mut_obj_add_val(doc, root, "fill", refl_to_json(doc, &REFL_FILL, &p->fill));
    yyjson_mut_val *as = yyjson_mut_arr(doc);
    for (size_t i = 0; i < uw_vec_len(p->assets); i++) yyjson_mut_arr_append(as, asset_to_json(doc, &p->assets[i]));
    yyjson_mut_obj_add_val(doc, root, "assets", as);
    yyjson_mut_val *cl = yyjson_mut_arr(doc);
    for (size_t i = 0; i < uw_vec_len(p->clips); i++) yyjson_mut_arr_append(cl, clip_to_json(doc, &p->clips[i]));
    yyjson_mut_obj_add_val(doc, root, "clips", cl);
    yyjson_mut_val *walls = yyjson_mut_obj(doc);
    for (int w = 0; w < UW_REGION_COUNT; w++) {
        yyjson_mut_val *wo = yyjson_mut_obj(doc);
        yyjson_mut_obj_add_val(doc, wo, "bg", refl_to_json(doc, &REFL_WALLBG, &p->walls[w].bg));
        yyjson_mut_val *ls = yyjson_mut_arr(doc);
        for (size_t i = 0; i < uw_vec_len(p->walls[w].layers); i++) yyjson_mut_arr_append(ls, layer_to_json(doc, &p->walls[w].layers[i]));
        yyjson_mut_obj_add_val(doc, wo, "layers", ls);
        const UwWall *wl = &p->walls[w];
        if (wl->mode != UW_REGION_FOLLOW) yyjson_mut_obj_add_str(doc, wo, "mode", ENUM_REGION_MODE[wl->mode]);
        if (wl->tpl_name[0]) yyjson_mut_obj_add_strcpy(doc, wo, "template", wl->tpl_name);
        if (uw_vec_len(wl->content)) {
            yyjson_mut_val *ca = yyjson_mut_arr(doc);
            for (size_t i = 0; i < uw_vec_len(wl->content); i++) {
                yyjson_mut_val *co = yyjson_mut_obj(doc);
                yyjson_mut_obj_add_strcpy(doc, co, "role", wl->content[i].role);
                if (wl->content[i].text) yyjson_mut_obj_add_strcpy(doc, co, "text", wl->content[i].text);
                if (wl->content[i].asset[0]) yyjson_mut_obj_add_strcpy(doc, co, "asset", wl->content[i].asset);
                yyjson_mut_arr_append(ca, co);
            }
            yyjson_mut_obj_add_val(doc, wo, "content", ca);
        }
        yyjson_mut_obj_add_val(doc, walls, ENUM_WALL[w], wo);
    }
    yyjson_mut_obj_add_val(doc, root, "walls", walls);
    return root;
}

char *project_to_json(const UwProject *p, bool compact) {
    yyjson_mut_doc *doc = yyjson_mut_doc_new(NULL);
    yyjson_mut_doc_set_root(doc, project_to_json_val(doc, p));
    char *s = yyjson_mut_write(doc, compact ? 0 : YYJSON_WRITE_PRETTY_TWO_SPACES, NULL);
    yyjson_mut_doc_free(doc);
    return s;
}

/* ---- readers ---------------------------------------------------------------------------- */
static f64 jnum(yyjson_val *o, const char *k, f64 def) {
    yyjson_val *v = yyjson_obj_get(o, k);
    return yyjson_is_num(v) ? yyjson_get_num(v) : def;
}
static const char *jstr(yyjson_val *o, const char *k) {
    yyjson_val *v = yyjson_obj_get(o, k);
    return yyjson_is_str(v) ? yyjson_get_str(v) : NULL;
}
static bool jbool(yyjson_val *o, const char *k, bool def) {
    yyjson_val *v = yyjson_obj_get(o, k);
    return yyjson_is_bool(v) ? yyjson_get_bool(v) : def;
}

bool layer_from_json(UwLayer *l, yyjson_val *v, char *err, size_t errn) {
    yyjson_val *keys = yyjson_obj_get(v, "keys");
    bool ok = refl_from_json(&REFL_LAYER, l, v, err, errn);   /* "keys" is skipped by the reader */
    if (yyjson_is_obj(keys)) {
        for (int p = 0; p < UW_PROP_COUNT; p++) {
            yyjson_val *arr = yyjson_obj_get(keys, ENUM_PROP[p]);
            if (!yyjson_is_arr(arr)) continue;
            uw_vec_clear(l->keys[p]);
            size_t i, n;
            yyjson_val *it;
            yyjson_arr_foreach(arr, i, n, it) {
                if (!yyjson_is_arr(it) || yyjson_arr_size(it) < 2) continue;
                UwKey key;
                key.t = yyjson_get_num(yyjson_arr_get(it, 0));
                key.v = (f32)yyjson_get_num(yyjson_arr_get(it, 1));
                yyjson_val *e = yyjson_arr_get(it, 2);
                int ei = e ? refl_enum_parse(ENUM_EASE, UW_EASE_COUNT, yyjson_get_str(e)) : 0;
                key.ease = (UwEase)(ei < 0 ? 0 : ei);
                uw_vec_push(l->keys[p], key);
            }
        }
    }
    return ok;
}

static void asset_from_json(UwAsset *a, yyjson_val *o) {
    memset(a, 0, sizeof *a);
    snprintf(a->id, UW_ID_LEN, "%s", jstr(o, "id") ? jstr(o, "id") : "");
    int t = refl_enum_parse(ENUM_ASSET, UW_ASSET_TYPE_COUNT, jstr(o, "type"));
    a->type = (UwAssetType)(t < 0 ? 0 : t);
    a->name = uw_strdup(jstr(o, "name") ? jstr(o, "name") : "");
    if (jstr(o, "src")) a->src_path = uw_strdup(jstr(o, "src"));
    if (jstr(o, "blob")) a->blob = uw_strdup(jstr(o, "blob"));
    a->size = (i64)jnum(o, "size", 0);
    a->crc = (u32)jnum(o, "crc", 0);
    yyjson_val *i = yyjson_obj_get(o, "info");
    if (i) {
        MediaInfo *m = &a->info;
        m->duration = jnum(i, "duration", 0);
        m->width = (int)jnum(i, "width", 0);
        m->height = (int)jnum(i, "height", 0);
        m->fps = jnum(i, "fps", 0);
        m->has_video = jbool(i, "has_video", false);
        m->has_audio = jbool(i, "has_audio", false);
        m->is_image = jbool(i, "is_image", false);
        m->rotation = (int)jnum(i, "rotation", 0);
        m->bit_depth = (int)jnum(i, "bit_depth", 8);
        m->hdr = jbool(i, "hdr", false);
        snprintf(m->vcodec, sizeof m->vcodec, "%s", jstr(i, "vcodec") ? jstr(i, "vcodec") : "");
        snprintf(m->acodec, sizeof m->acodec, "%s", jstr(i, "acodec") ? jstr(i, "acodec") : "");
        snprintf(m->pix_fmt, sizeof m->pix_fmt, "%s", jstr(i, "pix_fmt") ? jstr(i, "pix_fmt") : "");
        if (a->type == UW_ASSET_IMAGE) { a->img_w = m->width; a->img_h = m->height; }
    }
}

UwProject *project_from_json(const char *json, size_t len, char *err, size_t errn) {
    if (err) err[0] = 0;
    yyjson_read_err rerr;
    yyjson_doc *doc = yyjson_read_opts((char *)json, len, YYJSON_READ_ALLOW_TRAILING_COMMAS, NULL, &rerr);
    if (!doc) {
        if (err) snprintf(err, errn, "JSON 解析失败: %s (位置 %zu)", rerr.msg, rerr.pos);
        return NULL;
    }
    yyjson_val *root = yyjson_doc_get_root(doc);
    UwProject *p = project_new();
    p->version = (int)jnum(root, "version", 1);
    if (jstr(root, "title")) { uw_free(p->title); p->title = uw_strdup(jstr(root, "title")); }
    yyjson_val *cv = yyjson_obj_get(root, "canvas");
    if (cv) {
        p->canvas_w = (int)jnum(cv, "width", 7680);
        p->canvas_h = (int)jnum(cv, "height", 1080);
        yyjson_val *sp = yyjson_obj_get(cv, "split");
        if (yyjson_arr_size(sp) == 2) {
            p->split[0] = (int)yyjson_get_num(yyjson_arr_get(sp, 0));
            p->split[1] = (int)yyjson_get_num(yyjson_arr_get(sp, 1));
        }
        p->safe_margin = (int)jnum(cv, "safe_margin", 60);
        p->bar_width = (int)jnum(cv, "bar_width", 0);
        yyjson_val *vf = yyjson_obj_get(cv, "video_frame");
        if (yyjson_arr_size(vf) == 4)
            for (int k = 0; k < 4; k++) p->vframe[k] = (f32)yyjson_get_num(yyjson_arr_get(vf, (size_t)k));
        p->bars_follow = jstr(cv, "bars_follow") && !strcmp(jstr(cv, "bars_follow"), "clip") ? 1 : 0;
    }
    {
        size_t ti, tn;
        yyjson_val *tv;
        yyjson_arr_foreach(yyjson_obj_get(root, "tracks"), ti, tn, tv) {
            UwTrack t;
            memset(&t, 0, sizeof t);
            t.volume = 1.0f;
            refl_from_json(&REFL_TRACK, &t, tv, NULL, 0);
            if (t.id[0]) uw_vec_push(p->tracks, t);
        }
        yyjson_arr_foreach(yyjson_obj_get(root, "track_clips"), ti, tn, tv) {
            UwTrackClip c;
            project_defaults_tclip(&c);
            refl_from_json(&REFL_TCLIP, &c, tv, NULL, 0);
            if (c.id[0] && project_find_track(p, c.track, NULL)) uw_vec_push(p->tclips, c);
        }
    }
    p->canvas_w = UW_CLAMP(p->canvas_w, 64, 32768);
    p->canvas_h = UW_CLAMP(p->canvas_h, 64, 16384);
    p->split[0] = UW_CLAMP(p->split[0], 0, p->canvas_w);
    p->split[1] = UW_CLAMP(p->split[1], p->split[0], p->canvas_w);
    p->loop = jbool(root, "loop", true);
    int lk = refl_enum_parse(ENUM_LINK, 3, jstr(root, "wall_link"));
    p->wall_link = (UwWallLink)(lk < 0 ? 0 : lk);
    p->master_volume = (f32)jnum(root, "master_volume", 1.0);
    yyjson_val *bgm = yyjson_obj_get(root, "bgm");
    if (bgm) {
        snprintf(p->bgm_asset, UW_ID_LEN, "%s", jstr(bgm, "asset") ? jstr(bgm, "asset") : "");
        p->bgm_volume = (f32)jnum(bgm, "volume", 0.8);
    }
    p->id_counter = (u32)jnum(root, "id_counter", 0);
    yyjson_val *fill = yyjson_obj_get(root, "fill");
    if (fill) refl_from_json(&REFL_FILL, &p->fill, fill, NULL, 0);
    size_t i, n;
    yyjson_val *it;
    yyjson_val *as = yyjson_obj_get(root, "assets");
    yyjson_arr_foreach(as, i, n, it) {
        UwAsset a;
        asset_from_json(&a, it);
        uw_vec_push(p->assets, a);
    }
    yyjson_val *cl = yyjson_obj_get(root, "clips");
    yyjson_arr_foreach(cl, i, n, it) {
        UwClip c;
        memset(&c, 0, sizeof c);
        c.fit = UW_FIT_CONTAIN;
        c.scale = 1.0f;
        c.volume = 1.0f;
        c.transition_dur = 1.0;
        project_defaults_fill(&c.fill);
        refl_from_json(&REFL_CLIP, &c, it, NULL, 0);
        uw_vec_push(p->clips, c);
    }
    yyjson_val *walls = yyjson_obj_get(root, "walls");
    for (int w = 0; w < UW_REGION_COUNT && walls; w++) {
        yyjson_val *wo = yyjson_obj_get(walls, ENUM_WALL[w]);
        if (!wo) continue;
        yyjson_val *bg = yyjson_obj_get(wo, "bg");
        if (bg) refl_from_json(&REFL_WALLBG, &p->walls[w].bg, bg, NULL, 0);
        yyjson_val *ls = yyjson_obj_get(wo, "layers");
        yyjson_arr_foreach(ls, i, n, it) {
            int ti = refl_enum_parse(ENUM_LAYER_TYPE, UW_LAYER_TYPE_COUNT, jstr(it, "type"));
            UwLayer l;
            project_defaults_layer(&l, (UwLayerType)(ti < 0 ? 0 : ti));
            layer_from_json(&l, it, NULL, 0);
            uw_vec_push(p->walls[w].layers, l);
        }
        if (p->version < 2)   /* before roles existed every layer was replaced by the next template */
            for (size_t i = 0; i < uw_vec_len(p->walls[w].layers); i++) p->walls[w].layers[i].from_template = true;
        int md = refl_enum_parse(ENUM_REGION_MODE, UW_REGION_MODE_COUNT, jstr(wo, "mode"));
        p->walls[w].mode = (UwRegionMode)(md < 0 ? 0 : md);
        snprintf(p->walls[w].tpl_name, sizeof p->walls[w].tpl_name, "%s", jstr(wo, "template") ? jstr(wo, "template") : "");
        yyjson_val *ca = yyjson_obj_get(wo, "content");
        size_t ci, cn;
        yyjson_val *cv;
        yyjson_arr_foreach(ca, ci, cn, cv) project_role_content_set(&p->walls[w], jstr(cv, "role"), jstr(cv, "text"), jstr(cv, "asset"));
    }
    p->version = UW_PROJECT_VERSION;   /* migrated above */
    yyjson_doc_free(doc);
    return p;
}

UwProject *project_clone(const UwProject *p) {
    char *s = project_to_json(p, true);
    UwProject *c = project_from_json(s, strlen(s), NULL, 0);
    free(s);
    return c;
}
