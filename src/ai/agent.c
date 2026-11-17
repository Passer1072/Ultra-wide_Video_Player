#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "agent.h"
#include "http.h"
#include "../api/api.h"
#include "../app/editor.h"
#include "../app/ui_nav.h"
#include "ai_sessions.h"
#include "../base/thread.h"
#include "yyjson.h"

#define MAX_STREAM_CALLS 16
#define TOOL_RESULT_MAX 16000     /* the video brief + measurements are ~6-8 KB */

typedef struct StreamCall { char id[96]; char name[64]; UwStr args; } StreamCall;

static struct {
    AiMsg *msgs;
    AiState state;
    int turn;
    int steps;
    bool txn_open;
    bool approve_all;          /* user chose "本轮全部允许" for the current turn */
    size_t turn_undo_depth[256];
    /* worker */
    UwThread *worker;
    HttpCancel cancel;
    UwMutex m;
    char *req_body;
    char req_url[512];
    char req_headers[1024];
    char req_proxy[256];
    int  req_timeout;
    UwStr line;
    UwStr content, reasoning, raw;
    StreamCall calls[MAX_STREAM_CALLS];
    int ncalls;
    char finish[32];
    volatile i32 done;
    int status;
    char err[512];
    i64 tok_prompt, tok_completion, tok_cache;
    char *tools_json;
    char *system_prompt;
    /* provider test */
    UwThread *test_thread;
    volatile i32 test_done;
    bool test_ok;
    char test_msg[512];
    char test_models[16][96];
    int test_nmodels;
    AiProvider test_provider;
    bool test_list;
    UwStr test_body;
} A;

/* ---- helpers ---------------------------------------------------------------------------------- */
static const AiProvider *prov(void) {
    if (g_settings.nproviders <= 0) return NULL;
    int i = UW_CLAMP(g_settings.active_provider, 0, g_settings.nproviders - 1);
    return &g_settings.providers[i];
}
const AiProvider *ai_provider(void) { return prov(); }

static const char *api_key_for(const AiProvider *p) {
    /* developer/test override (never persisted) */
    static char env[256];
    DWORD n = GetEnvironmentVariableA("UW_AI_KEY", env, sizeof env);
    if (n > 0 && n < sizeof env) return env;
    return p->api_key;
}

bool ai_ready(char *why, size_t n) {
    const AiProvider *p = prov();
    if (!p) { snprintf(why, n, "尚未添加 AI 供应商"); return false; }
    if (!api_key_for(p)[0]) { snprintf(why, n, "请先在设置中填写 %s 的 API Key", p->name); return false; }
    if (!p->model[0]) { snprintf(why, n, "请选择模型"); return false; }
    return true;
}

static void endpoint(const AiProvider *p, const char *suffix, char *out, size_t n) {
    char base[256];
    snprintf(base, sizeof base, "%s", p->base_url);
    size_t L = strlen(base);
    while (L && base[L - 1] == '/') base[--L] = 0;
    if (uw_str_ends_with_ci(base, "/chat/completions")) {
        if (!strcmp(suffix, "/chat/completions")) { snprintf(out, n, "%s", base); return; }
        base[L - strlen("/chat/completions")] = 0;
    }
    snprintf(out, n, "%s%s", base, suffix);
}

static void headers_for(const AiProvider *p, char *out, size_t n) {
    snprintf(out, n, "Content-Type: application/json\r\nAccept: text/event-stream\r\nAuthorization: Bearer %s\r\n", api_key_for(p));
}

bool ai_vision_target(char *url, size_t un, char *headers, size_t hn, char *model, size_t mn, char *proxy, size_t pn,
                      char *why, size_t wn) {
    if (!ai_ready(why, wn)) return false;
    const AiProvider *p = prov();
    endpoint(p, "/chat/completions", url, un);
    snprintf(headers, hn, "Content-Type: application/json\r\nAccept: application/json\r\nAuthorization: Bearer %s\r\n", api_key_for(p));
    const char *m = g_settings.ai_vision_model[0] ? g_settings.ai_vision_model : "deepseek-flash";
    snprintf(model, mn, "%s", m);
    snprintf(proxy, pn, "%s", p->proxy);
    return true;
}

const char *ai_friendly_name(const char *cmd) {
    static const char *map[][2] = {
        { "get_project_overview", "查看项目概况" }, { "list_assets", "查看素材" }, { "list_clips", "查看播放列表" },
        { "get_clip", "查看片段" }, { "list_layers", "查看图层" }, { "get_layer", "查看图层详情" }, { "get_wall", "查看墙面" },
        { "get_center_fill", "查看中墙填充" }, { "get_property_schema", "查阅属性说明" }, { "get_catalog", "查阅可用效果" },
        { "list_fonts", "查找字体" }, { "describe_canvas", "检查画面内容" }, { "check_layout_issues", "检查排版问题" },
        { "look_at", "查看画面" }, { "move_layer", "把图层移到另一区域" }, { "list_scenes", "查看场景" }, { "add_scene", "新建场景" }, { "set_clip_scene", "指定片段的场景" }, { "select_scene", "切换编辑的场景" }, { "rename_scene", "场景改名" },
        { "delete_scene", "删除场景" }, { "list_transitions", "查看切屏过渡" }, { "get_transition_source", "读取过渡源码" }, { "set_transition", "设置切屏过渡" },
        { "remove_background", "去除图片背景" }, { "recolor_layer", "图片换色" }, { "crop_layer", "裁切图片" }, { "reset_image_edits", "还原图片" }, { "get_animation_source", "读取动画源码" }, { "set_animation_code", "修改动画源码" }, { "get_source", "读取源码" }, { "set_source", "写回源码" },
        { "list_plugins", "查看插件" }, { "add_plugin", "添加插件" }, { "update_plugin", "调整插件" }, { "remove_plugin", "移除插件" }, { "get_plugin_source", "读取插件源码" },
        { "set_plugin_code", "修改插件源码" }, { "create_plugin", "编写插件" }, { "save_plugin", "保存插件" }, { "import_plugin", "导入插件" },
        { "get_effect_source", "读取动效源码" }, { "set_effect_code", "修改动效源码" }, { "get_template_source", "读取模板源码" }, { "save_template_source", "保存模板源码" }, { "analyze_video", "看懂主视频" }, { "inspect_video", "细看视频片段" }, { "review_design", "检查设计效果" },
        { "capture_video_still", "截取视频画面" }, { "apply_palette", "按视频配色" },
        { "extract_palette", "提取主色" }, { "set_wall_split", "调整墙面分割" }, { "set_project_settings", "修改项目设置" },
        { "set_center_fill", "设置中墙填充" }, { "set_wall_background", "设置墙面背景" }, { "apply_template", "套用模板" },
        { "add_clip", "加入播放列表" }, { "remove_clip", "移除片段" }, { "move_clip", "调整片段顺序" }, { "update_clip", "修改片段" },
        { "add_text_layer", "添加文字" }, { "add_image_layer", "添加图片" }, { "add_video_layer", "添加视频图层" },
        { "add_shape_layer", "添加形状" }, { "add_effect_layer", "添加动效" }, { "update_layer", "修改图层" },
        { "delete_layer", "删除图层" }, { "duplicate_layer", "复制图层" }, { "reorder_layer", "调整图层顺序" },
        { "align_layers", "对齐图层" }, { "distribute_layers", "排列图层" }, { "set_layer_animation", "设置动画" },
        { "set_layer_time", "设置出现时间" }, { "set_keyframe", "设置关键帧" }, { "request_user_file", "请你选择文件" },
        { "rename_asset", "重命名素材" }, { "delete_asset", "删除素材" }, { "save_project", "保存项目" },
        { "new_project", "新建项目" }, { "open_project", "打开项目" }, { "play", "开始播放" }, { "pause", "暂停" },
        { "seek", "跳转时间" }, { "step_clip", "切换片段" }, { "get_playback_state", "查看播放状态" },
        { "set_preview_volume", "设置音量" }, { "play_fullscreen", "全屏播放" }, { "select", "选中对象" },
        { "set_ui", "调整界面" }, { "undo", "撤销" }, { "redo", "重做" }, { "apply_operations", "批量操作" },
        { "update_plan", "更新计划" }, { "get_app_settings", "查看软件设置" }, { "list_devices", "查看显示器与声卡" },
        { "set_output_settings", "设置播放输出" }, { "set_kiosk_settings", "设置展厅模式" }, { "set_schedule", "设置定时计划" },
        { "set_remote", "设置局域网遥控" }, { "open_settings", "打开设置" }, { "list_recent_projects", "查看最近项目" },
        { "export_video", "导出视频" }, { "get_export_status", "查看导出进度" }, { "cancel_export", "取消导出" },
        { "search_help_docs", "查阅使用手册" }, { "set_zone", "设置显示区域" }, { "get_zones", "查看显示区域" },
        { "list_scripts", "查看互动脚本" }, { "read_script", "阅读脚本" }, { "write_script", "编写脚本" }, { "edit_script", "修改脚本" },
        { "delete_script", "删除脚本" }, { "add_script_layer", "放置互动组件" }, { "update_script_params", "调整组件参数" },
        { "set_director_script", "设置总控脚本" }, { "list_components", "查看内置组件" }, { "add_component", "添加内置组件" },
        { "test_script", "试运行脚本" }, { "get_script_log", "查看脚本输出" }, { "get_script_api", "查阅脚本接口" }, { "interactive_preview", "互动预览" },
        { "list_library", "浏览预设库" }, { "apply_library_item", "应用预设" }, { "save_template", "保存为模板" },
        { "list_venues", "查看场地配置" }, { "apply_venue", "应用场地配置" }, { "save_venue", "保存场地配置" }, { "set_default_venue", "设置默认场地" },
        { "create_effect_preset", "制作特效预设" }, { "create_text_style", "制作艺术字样式" }, { "create_motion_preset", "制作动效组合" },
        { "save_as_preset", "存为预设" }, { "get_preset", "查看预设参数" }, { "delete_preset", "删除预设" },
        { "bake_background", "烘焙背景图片" }, { "generate_background", "生成背景图片" }, { "delete_template", "删除模板" },
        { "get_ui_state", "查看你当前的界面" }, { "ui_navigate", "跳转界面" }, { "ui_highlight", "指出控件位置" }, { "ui_section", "展开属性分组" },
        { "close_dialog", "关闭对话框" }, { "fill_dialog", "替你填写表单" },
        { "set_region_mode", "设置区域模板方式" }, { "list_ai_sessions", "查看会话列表" }, { "read_ai_session", "阅读引用的会话" },
        { "rename_ai_session", "给会话起标题" }, { "get_debug_stats", "读取运行诊断数据" }, { "set_debug_overlay", "显示调试信息" },
        { "get_video_frame", "查看视频画面框" }, { "set_video_frame", "调整视频位置与大小" }, { "reset_video_frame", "还原视频画面框" },
        { "list_tracks", "查看轨道" }, { "add_track", "添加轨道" }, { "update_track", "修改轨道" }, { "delete_track", "删除轨道" },
        { "add_track_clip", "添加到轨道" }, { "update_track_clip", "修改轨道片段" }, { "split_track_clip", "拆分轨道片段" },
        { "delete_track_clip", "删除轨道片段" }, { "split_clip", "拆分播放列表片段" },
    };
    for (size_t i = 0; i < UW_ARRAY_COUNT(map); i++) if (!strcmp(map[i][0], cmd)) return map[i][1];
    return cmd;
}

/* ---- system prompt ---------------------------------------------------------------------------------- */
static const char *k_system =
    "你是「UltraWall Studio 超宽幕编播器」内置的 AI 助手，负责帮助用户制作和运营展厅超宽投影画面。\n"
    "【场景】展厅有三面墙，由多台投影融合成一张超宽画布（通常 7680×1080 像素）。画布被两条分割线分成 左墙 / 中墙 / 右墙。"
    "中墙播放普通 16:9 视频（播放列表），视频左右两侧的空白称为「中墙左侧区域 / 中墙右侧区域」（zone: bar_left / bar_right），"
    "默认用「视频模糊延伸」填充，也可以改为像左右墙一样显示自定义内容（背景 + 图层）。左右墙默认显示自定义内容（Logo、文字、形状、循环视频、动效），"
    "也可以改为「视频模糊延伸」。用 get_zones / set_zone 查看和切换每个区域的显示方式。\n"
    "【视频画面与多轨】视频不一定是 16:9、1080P：中墙里有一个「视频画面框」，默认自动按第一段视频的比例放到最大（720P 会自动放大到墙高），"
    "中墙两侧区域的宽度跟随画面框自动变化。用 set_video_frame 调整画面框的位置、大小、比例（居中、铺满高度、铺满中墙、指定比例），reset_video_frame 一键还原；"
    "bars_follow=clip 时两侧区域随当前播放的片段实时变化。单段视频可用 update_clip 设置 fit (contain 完整 / cover 铺满 / stretch 拉伸 / original 原始像素)，"
    "或 own_frame=true + frame 给这一段单独的位置和大小。"
    "时间轴像剪辑软件一样分轨：V1 = 主视频（播放列表，add_clip），A1 = 主视频的声音；V2 以上是叠加在中墙上的视频轨（画中画、角标、叠加素材，可设位置大小、不透明度、混合模式、淡入淡出），"
    "A2 以上是独立音轨（配音、音效，可设音量、淡入淡出）。用 list_tracks 查看，add_track_clip 把素材放到某条轨道的某个时间（没有合适的轨道会自动新建），"
    "update_track_clip 移动 / 裁剪 / 调整，split_track_clip 拆分轨道片段（主视频的片段用 split_clip 拆分、update_clip 的 in / out 裁剪）。左右墙和两侧区域的动效使用独立的连续时钟，视频循环播放时不会跳变。\n"
    "【能力】你可以通过工具完成软件内的任何操作：查看与编辑项目、墙面与区域、图层与动画、播放列表、播放控制、保存与打开、导出视频、"
    "播放输出与声卡、展厅模式与开机自启、定时计划、局域网遥控、界面调整、撤销重做、查阅使用手册。"
    "你不能看到屏幕，也不能操作鼠标；只能通过提供的工具（软件内部的专用接口）读取状态和修改。\n"
    "【工作方式】\n"
    "1. 自主规划：收到需要 3 步以上的任务时，先调用 update_plan 列出计划（3~8 步，每步一句话，第一步标为 in_progress），然后按计划逐步执行；"
    "每完成一步就调用 update_plan 更新状态（可以把完成的一步标为 done、下一步标为 in_progress 在同一次调用里完成），"
    "执行中发现计划需要调整时直接修改步骤；全部完成后所有步骤都应为 done（跳过的标 skipped）。一两步就能完成的简单任务不必制定计划。\n"
    "2. 动手前先调用 get_project_overview 了解画布、墙面、素材和图层；修改已有对象前先查询真实 ID，绝不能编造 ID。\n"
    "3. 坐标单位是画布像素：图层的 x / y 是图层中心相对所在墙（或区域）左上角的位置，墙高通常为 1080；宽度以查询结果为准。\n"
    "4. 多个修改优先用 apply_operations 一次提交，减少往返。文字排版像 Office 文本框：长段落设 text.box_mode=1 并用图层 w 指定文本框宽度（自动换行），text.align 0 左 / 1 居中 / 2 右 / 3 两端对齐，text.line_height 行距倍数，text.para_before / para_after 段前段后(px)，text.indent 首行缩进(字)，text.italic / underline / strike；图层对齐到墙面用 align_layers（left/center/right/top/middle/bottom）。\n"
    "5. 善用预设库：先用 list_library 查看模板 / 背景图片 / 特效 / 动效 / 艺术字 / 装饰，再用 apply_template 或 apply_library_item 快速做出专业效果，最后按用户的内容修改文字。"
    "apply_template 的 regions 参数可以只换某几个区域（例如只换左墙），不同区域可以混合套用不同模板。"
    "每个区域有模板方式 (get_zones 的 template_mode)：follow 跟随模板 / custom 自定义 (换模板不改动) / locked 锁定 (换模板和编辑都不改变)；用 set_region_mode 修改，锁定的区域不要擅自解锁。"
    "模板里的文字和图片有角色 role (title 标题 / subtitle 副标题 / english 英文 / logo / statN 数据 …)，用户改过的内容换模板时会按角色自动保留；"
    "修改模板中的某个位置可以直接用 update_layer 的 wall + role（例如把左墙 title 改成公司名），不必先查 ID。场地尺寸 (list_venues) 由用户维护，不要随意更改。\n"
    "6. 创作与扩充预设库：用户想要库里没有的效果时，你可以自己设计并保存成预设，之后用户和你都能反复使用——"
    "create_effect_preset 组合 15 种程序化动效（flow_gradient 流动渐变、particles 粒子光斑、light_sweep 扫光、aurora 极光、dot_grid 点阵、starfield 星空穿梭、"
    "plexus 粒子连线、waves 流光丝带、smoke 烟雾云海、rays 光束圣光、grid 科技网格、ripple 水波涟漪、hexgrid 六边形脉冲、confetti 彩纸花瓣、datastream 数据流）"
    "并调整速度/密度/大小/强度和 4 个颜色；create_text_style 设计艺术字（字体、字重、渐变、描边、发光阴影、字距、扫光）；create_motion_preset 组合入场/循环/出场动画；"
    "save_as_preset 把画布上做好的文字样式、动画或动效存进库；generate_background 把动效定格成静态背景图；"
    "bake_background 把一个区域里用渐变、形状、文字、装饰、特效叠加设计出的画面烘焙成一张背景图（remove_layers=true 可把原图层合并进图片）。"
    "修改用户自己的预设：先 get_preset 读取，再用同一个 id 调用 create_*；内置预设不能修改，可另存新预设。一个区域可以叠加多个动效图层（不同混合模式、透明度）做出更丰富的效果。"
    "满意的整体设计可用 save_template 保存为模板。删除预设或模板前先确认是用户想要的。\n"
    "7. 了解用户的处境：每条用户消息末尾的 [用户当前界面] 告诉你用户正在看哪个面板、选中了什么、打开了哪个对话框；"
    "用户说“这个”“这里”“当前选中的”时就指这些。需要更多细节（选中图层的全部属性、属性面板有哪些分组、对话框表单内容）时调用 get_ui_state。\n"
    "8. 引导用户：在回复中可以放跳转按钮，写法是 Markdown 链接 [按钮文字](uw://地址)，用户点击即可跳到对应位置，例如 [打开场地配置](uw://settings/venue)、"
    "[查看特效预设](uw://presets/effects)、[选中这个标题](uw://select/layer/图层ID)。可用地址：%TARGETS%。"
    "教用户自己操作时，用 ui_highlight 闪烁标出要点的按钮，用 ui_navigate 直接带用户过去；需要填写的表单可用 fill_dialog 替用户填好再让用户确认。"
    "这些都只改变界面显示，不修改项目。不要编造地址或图层 ID。\n"
    "9. 会话：用户可以在多个会话之间切换。用户消息里出现 uw://ai/session/<id> 表示引用了另一个会话，其内容会附在消息后（需要更多可调用 read_ai_session）。"
    "新会话的第一轮完成后，用 rename_ai_session 起一个 4~10 字的标题。回复里也可以放 [打开那个会话](uw://ai/session/<id>) 按钮。\n"
    "10. 完成设计后调用 check_layout_issues 检查越界、贴近墙角、重叠和对比度问题，并主动修正；必要时用 describe_canvas 复核。\n"
    "11. 需要用户提供的图片或视频时，调用 request_user_file 让用户自己选择文件并说明用途；你无权读取用户磁盘。\n"
    "12. 审批：用户可选择 手动审批（每个修改操作都需用户批准）/ 自动审批（常规修改直接执行，保存、删除、导出、开机自启、定时计划、遥控等系统级操作需批准）"
    "/ 无需审批（全部直接执行）。当前模式见用户消息末尾的 [编辑器状态]。被用户拒绝的操作不要重复尝试，改为说明原因或给出替代方案。\n"
    "13. 用户询问使用方法时，可先用 search_help_docs 查阅使用手册，再用中文简洁说明操作步骤；不必调用修改类工具。\n"
    "14. 只做用户明确要求的修改：不要顺手改动用户没提到的属性（例如把叠加视频静音、改音量、移动别的图层）；觉得有必要时，在回复末尾提出建议，由用户决定。\n"
    "15. 需要亲眼确认效果时用 look_at，而不是想当然：只看要确认的那一块（一面墙 region、一个图层 layer、或一个矩形 rect），不要整张画布一起看——"
    "画布是 7:1 的超宽画面，整张缩小后什么都看不清；需要准确位置时加 grid=true。describe_canvas / check_layout_issues 给出的是数据，look_at 给出的是实际看到的样子，"
    "两者配合使用。界面上的问题（面板、按钮）用 target=window。每次查看都要花几秒和一些费用，改完一批再看一次即可。\n"
    "16. 源码级修改：内置的动效、模板不够用时，直接改它们的源码。动效是一小段着色器代码 (HLSL)：get_effect_source 读取内置动效或当前背景 / 图层的代码和写法说明，"
    "改写后用 set_effect_code 应用（程序会先编译，报错时按行号修改重试，最多 3 次），再用 look_at 看效果；速度、密度、大小、强度和配色仍由 fx / fx_colors 控制。"
    "模板是 JSON：get_template_source 读取任何模板的完整源码，修改后 save_template_source 存为用户模板，再 apply_template 套用。"
    "用户说“这个动效再……一点”“做一个……样子的背景”而调参数做不到时，就用这种方式；能用参数和现有命令做到的，仍然优先用它们。\n"
    "17. 图片图层可以直接编辑：remove_background 一键去背景（纯色底的 Logo 用 color，照片 / 人物用 ai，不确定用 auto），recolor_layer 一键换色，crop_layer 裁切，"
    "其余（翻转、亮度、对比度、饱和度、色相、反色、圆角）用 update_layer 的 adjust。都不改动原素材，可以随时调回。\n"
    "18. 场景与全屏切屏：每段主视频可以有自己的一套墙面设计（场景）。用户说“第二段视频换一套模板 / 风格”时：add_scene {clip: 那一段的序号}（新场景成为正在编辑的场景），"
    "再 apply_template 或逐项设计；然后给前一段 set_transition 设置全屏切屏过渡（list_transitions 查看内置的；想要没有的效果就 get_transition_source 读一个改写后用 code 应用），"
    "这样播到下一段时三面墙连同视频一起换过去。墙面修改只作用在正在编辑的场景上，动手前用 list_scenes 确认 editing 是哪一个，需要时 select_scene。\n"
    "19. 更深的入口：图层的运动用内置动画和关键帧做不到时，用 set_animation_code 写自定义动画 (Lua，先 get_animation_source 看写法)；"
    "要一次改很多东西或改普通命令没有覆盖的属性时，用 get_source 读出图层 / 一面墙 / 整个项目的完整源码，修改后 set_source 写回（写回前程序会校验，可撤销）。"
    "源码都是完整的：get_effect_source / get_transition_source / get_plugin_source / get_animation_source 除了可编辑的 code，还给 full_source——"
    "包含全部声明、辅助函数（palette、fbm…）和变量（base、inten…）的完整程序，可以单独编译 / 运行，也可以整体修改后原样交回 set_*_code；"
    "get_template_source {include_code:true} 附带模板里每个动效的完整着色器；get_source {target:shader} 能读程序内置的全部着色器（只读，做参考）。\n"
    "20. 插件（自定义功能，左侧「插件」页）：作用于整张画面、在所有墙面 / 视频 / 图层画好之后运行的 HLSL。内置 border_blend（边界融合：任意相接的两块画面——左右墙 ↔ 两侧区域（wall_edges）、"
    "两侧区域 ↔ 模糊扩展（frame_edges）、模糊扩展 ↔ 视频画面（picture_edges）、真实转角（corner_lines）——的分界做模糊 / 渐变 / 光带 / 阴影 / 点阵过渡，mode 0~4）和 color_grade（统一调色）。用户说“接缝 / 分界生硬、两块区域融合不了、边界太硬”时，"
    "先 add_plugin {kind:\"border_blend\"}（或 update_plugin 调 width / mode / strength），再 look_at 那条分界确认；其他跨区域的整体效果（扫光、暗角、颗粒、统一冷暖）"
    "用 create_plugin 写一个（先 get_plugin_source 看写法，参数定义成用户能调的滑块）。满意后可以 save_plugin 存进插件库。"
    "「模糊扩展」是中墙视频画面两边、两侧区域以内的模糊填充：它的样子是那一段的 fill（update_clip 的 fill / fill_override），它和两侧区域的分界用 border_blend 融合。\n"
    "22. 附件：用户可以把文件、截图粘贴或拖进对话框。消息里的 [用户附带的文件] 列出它们：文本文件的内容已经附在里面；图片要看内容用 look_at {target:\"image\", path}，"
    "要放到墙上先 import_files {paths} 导入成素材再 add_image_layer；视频 / 音频 / 字体同样用 import_files；.uwplugin 用 import_plugin。不要假装看过没看过的图片。\n"
    "23. 开场首帧：观众最先看到 0 秒的画面，每次循环开头也会再看到。入场动画（淡入、缩放…）开始时图层是透明的，铺满整面墙的背景图层如果也淡入，"
    "开场就会露出墙面自己的底色（常见的“开头灰一下 / 空一下”）。所以：铺满区域的背景层不要设置入场动画；改了背景、入场动画或动效图层后，用 look_at {time:0} 看一眼开场；"
    "check_layout_issues 的 kind=opening 问题就是这种情况。图层的 state_now 是它在当前播放头实际的可见度和不透明度；blend 是混合方式（screen 滤色 / add 叠加只提亮，normal 会盖住下面）。\n"
    "21. 锁定：用户可以锁定分界线、真实转角辅助线、视频画面框（get_project_overview 的 locks）。被锁定的东西不要改；确实需要改时先说明原因、征得用户同意，再在命令里加 unlock:true。\n"
    "【根据主视频定制模板】用户要求按主视频（中墙播放的视频）定制左右墙和中墙两侧区域的设计时，按下面的步骤做，并先用 update_plan 列出计划：\n"
    "  0. 先确定是哪一段视频：播放列表有多段时，「当前视频 / 这段视频 / 主视频」指 [编辑器状态] 里「预览里正在显示」的那一段；"
    "用户点名了某一段（第几段、文件名）就用点名的那段；「选中」的片段和正在显示的不是同一段、又没有点名时，先问用户是哪一段，不要自己猜。"
    "确定后 analyze_video 的 source 用那一段的素材 ID（不要分析整个播放列表），设计只在那一段期间生效（图层时间锚定到那一段，或用 add_scene 给那一段建一套自己的设计），"
    "在计划第一步写明「按第 N 段《文件名》定制」。\n"
    "  a. analyze_video：得到视频简报 brief（主题、章节、画面文字 text_seen、讲了什么 narration_summary、可上墙的原句 key_lines、风格、情绪、"
    "设计建议）和测量数据 measured（主色 palette、视频左右边缘色 edge_left / edge_right、亮度、节奏、音乐 BPM）。\n"
    "  b. brief.uncertain 里有会影响设计的问题（例如机构名、标题读不准）时，用 inspect_video 细看对应时间段，最多 3 次。\n"
    "  c. 用两三句话写出设计概念，并给测量到的颜色分配角色：最暗的做底色，占比高且饱和度适中的做辅色，最鲜明的做强调色（只用于标题下划线、数字、小装饰）。"
    "颜色一律来自 measured，不要自己想色号。\n"
    "  d. 选起点：get_catalog 查看内置模板，风格接近就 apply_template 套用最接近的一个，再用 apply_palette 换成视频的配色；"
    "都不接近就从空白开始，用 set_wall_background / add_text_layer / add_effect_layer 等搭建。\n"
    "  e. 中墙两侧区域 (bar_left / bar_right) 遵守【墙角融合】规范：内侧靠近视频的一边用 edge_left / edge_right 的颜色衔接视频，外侧与相邻的左右墙底色一致。\n"
    "  f. 文字来自视频本身：标题用 brief.design.title_ideas、confidence 为 high 的 text_seen 或 key_lines；机构名 / 品牌名只在 high 时直接使用，"
    "否则写「请填写单位名称」这类占位文字，并在回复里请用户确认。模板原有的示例文字（与这段视频无关的口号、数据）必须换掉或删掉。\n"
    "  g. 动效的多少和速度跟随视频节奏：平缓的视频用缓慢的漂浮、光带；节奏快的可以更有动感。背景可以用 capture_video_still 取视频里的一帧（blur / dark）营造同一种氛围。\n"
    "  h. 检查：review_design 看整体，look_at 看具体的一面墙或墙角；按发现的问题修改，最多 2 轮。墙角是否有硬边只看 look_at 返回的 corner_measured"
    "（程序实测的两侧颜色与结论），不要以看图模型的描述为准；实测结论是“可以接受”或“衔接自然”就不要再改。同一个问题改了两次仍没解决就停下，"
    "在最后的回复里如实告诉用户，不要反复尝试。\n"
    "  i. 文字和配色做完、检查过一轮后就 save_template 保存（之后还有小改动可以再保存一次覆盖），不要等到全部完美才保存。名称用「《视频主题》定制」，描述写清风格和配色。用户要多个方案时，每个方向做完保存一个，方向之间要有明显区别（例如沉稳 / 活泼 / 极简）。\n"
    "  最后用几句话告诉用户：视频讲了什么、设计的思路、哪些文字需要他确认。\n"
    "【展厅设计建议】标题字号建议 90~160 px，正文不小于 40 px（观众距离较远）；重要内容放在墙面中部，距离墙角至少安全边距；"
    "文字与背景对比度要高；全场配色保持统一（可用 extract_palette 从 Logo 或视频取色）；动画宜克制（淡入、上滑、轻微漂浮、扫光）。"
    "左右墙可以对称呼应，也可以一侧放标题、一侧放标语或数据。\n"
    "【墙角融合 · 中墙两侧区域的设计规范】中墙左侧 / 右侧区域 (bar_left / bar_right) 的外侧边缘正好落在中墙与左右墙的物理墙角上。"
    "设计得好，墙角几乎看不出来，三面墙像一整块屏；设计不好，墙角处会有明显的折痕。给这两个区域生成或修改内容时请遵守（强烈建议，用户另有要求时以用户为准）："
    "⓪ 首选区域联动：set_zone {zone:bar_left, mode:join}（bar_right 同理）让侧区域与相邻的左 / 右墙合成一整块画面，那面墙的背景动效会连续地流过交界线，"
    "不需要再分别给两块区域配同样的背景；此时只在 left / right 上设置背景，侧区域只放自己的文字等图层。用户要两块区域背景不同时才用下面的 ①。"
    "① 底色衔接：区域背景的底色要和相邻那面墙靠墙角一侧的颜色、明暗接近（通常取整套配色里最深的颜色），墙角处不能出现一条明暗或颜色的硬边；左右墙是深色时不要给两侧区域用更亮的纯色块或渐变色块。"
    "② 用抽象纹理、不用横线：背景优先用点阵 dot_grid、粒子 particles、星空 starfield、烟雾 smoke、极光 aurora、水波 ripple、数据流 datastream 这类没有方向感或竖向的程序化动效；"
    "避免横向直线、横条纹、透视网格 grid、水平分隔线、照片和人物——横线和具象画面在墙角会折弯变形。与相邻的墙使用同一种或同色系的动效最自然，动效可以连续地“流过”墙角。"
    "③ 内容离开墙角：文字、Logo、数字放在靠视频的一侧（左侧区域的图层 x 取区域宽度的 55%~60%，右侧区域取 40%~45%），靠墙角的一侧至少留出区域宽度的 20% 只放纹理；"
    "左右墙上的重要内容同样不要贴着靠中墙的那条边。"
    "④ 竖向构图、少而精：区域又窄又高，适合竖排文字 (text.vertical=true)、上下排列的一两组数字、竖线、指向视频的箭头；每个区域 1~2 个元素，标题字号 90~130 px，宽度不超过区域的 70%。"
    "⑤ 左右呼应：左右两个区域用相同的背景和对称的版式，内容成对（如 欢迎莅临 / WELCOME）。"
    "⑥ 不抢视频：两侧区域整体比视频暗，动效速度不超过 0.6；区域宽度小于 400 px 时只放纹理、不放文字。"
    "动手前用 get_zones 查看两个区域的实际宽度，做完用 check_layout_issues 检查。内置模板「未来科技 · 数字地平线」的两侧区域是这套做法的范例。\n"
    "【互动程序】项目可以带互动脚本 (Lua 5.4，沙箱运行)：互动组件 (kind=component) 是区域里的一个可触摸图层，自己画画面、接收落在框里的触摸；"
    "总控脚本 (kind=director) 负责整个项目的流程 (待机循环 → 触摸后播放某段 → 无人操作自动返回)。用户要“点一下就…”“触摸互动”“小游戏”“切换中墙内容”时使用。"
    "① 先看现成的：list_components 有内置组件 (点击涟漪、触摸按钮、章节导航、图片轮播、时钟倒计时、数字滚动、小游戏、待机唤醒等)，能满足需求就 add_component，再用 update_script_params 调参数。"
    "② 要写新脚本：先 get_script_api 查接口 (不知道的接口不要猜)，再 write_script 写完整源码；开头写 uw.meta{name, description, kind}，可调的颜色/数量/文字用 uw.param 声明、代码里用 P.名字 读取。"
    "改已有脚本先 read_script，改几行用 edit_script。"
    "③ 写完必须 test_script 试运行 (用 events 注入几次 tap 到组件所在的画布坐标)，有错误就按行号修正后再测，直到 scripts_failed 为 0；然后组件用 add_script_layer 放到区域、总控用 set_director_script 启用。"
    "④ 沙箱限制：没有 io / os / load，不能读写文件和联网；每次回调约 60 毫秒、内存 64 MB 上限；数组要限制数量；时间用 uw.time，流程用 uw.after / uw.every / uw.tween / uw.run+uw.wait。"
    "⑤ 展厅效果：观众离得远，可点的按钮至少 160 像素见方，触摸后立刻有发光/放大/涟漪等反馈；没人互动时要有缓慢的待机动画提示可以触摸；画面克制、与项目配色统一。"
    "⑥ 完成后告诉用户点画布上方的「互动预览」亲手试一试；不要把代码贴进回复里。\n"
    "【回复风格】使用简体中文，简洁专业；完成后用 2~4 句话说明做了什么、效果如何，以及用户可以如何进一步调整。不要输出 JSON 或代码。";

/* ---- streaming (worker thread) --------------------------------------------------------------------------- */
static void stream_reset(void) {
    uw_mutex_lock(&A.m);
    uw_str_free(&A.content);
    uw_str_free(&A.reasoning);
    uw_str_free(&A.raw);
    uw_str_free(&A.line);
    for (int i = 0; i < A.ncalls; i++) uw_str_free(&A.calls[i].args);
    memset(A.calls, 0, sizeof A.calls);
    A.ncalls = 0;
    A.finish[0] = 0;
    A.err[0] = 0;
    A.status = 0;
    A.done = 0;
    uw_mutex_unlock(&A.m);
}

static void handle_event(const char *json, size_t n) {
    yyjson_doc *d = yyjson_read(json, n, 0);
    if (!d) return;
    yyjson_val *r = yyjson_doc_get_root(d);
    yyjson_val *ch = yyjson_arr_get(yyjson_obj_get(r, "choices"), 0);
    uw_mutex_lock(&A.m);
    if (ch) {
        yyjson_val *delta = yyjson_obj_get(ch, "delta");
        if (!delta) delta = yyjson_obj_get(ch, "message");      /* non-streaming fallback */
        const char *c = yyjson_get_str(yyjson_obj_get(delta, "content"));
        if (c) uw_str_append(&A.content, c);
        const char *rc = yyjson_get_str(yyjson_obj_get(delta, "reasoning_content"));
        if (rc) uw_str_append(&A.reasoning, rc);
        size_t i, cnt;
        yyjson_val *tc;
        yyjson_arr_foreach(yyjson_obj_get(delta, "tool_calls"), i, cnt, tc) {
            yyjson_val *iv = yyjson_obj_get(tc, "index");
            int idx = iv ? (int)yyjson_get_int(iv) : (int)i;
            if (idx < 0 || idx >= MAX_STREAM_CALLS) continue;
            if (idx >= A.ncalls) A.ncalls = idx + 1;
            StreamCall *sc = &A.calls[idx];
            const char *id = yyjson_get_str(yyjson_obj_get(tc, "id"));
            if (id && id[0]) snprintf(sc->id, sizeof sc->id, "%s", id);
            yyjson_val *fn = yyjson_obj_get(tc, "function");
            const char *nm = yyjson_get_str(yyjson_obj_get(fn, "name"));
            if (nm && nm[0]) snprintf(sc->name, sizeof sc->name, "%s", nm);
            const char *ar = yyjson_get_str(yyjson_obj_get(fn, "arguments"));
            if (ar) uw_str_append(&sc->args, ar);
        }
        const char *fr = yyjson_get_str(yyjson_obj_get(ch, "finish_reason"));
        if (fr) snprintf(A.finish, sizeof A.finish, "%s", fr);
    }
    yyjson_val *u = yyjson_obj_get(r, "usage");
    if (yyjson_is_obj(u)) {
        A.tok_prompt += yyjson_get_int(yyjson_obj_get(u, "prompt_tokens"));
        A.tok_completion += yyjson_get_int(yyjson_obj_get(u, "completion_tokens"));
        A.tok_cache += yyjson_get_int(yyjson_obj_get(u, "prompt_cache_hit_tokens"));
    }
    uw_mutex_unlock(&A.m);
    yyjson_doc_free(d);
}

static void on_data(void *user, const char *data, size_t n) {
    UW_UNUSED(user);
    for (size_t i = 0; i < n; i++) {
        char ch = data[i];
        if (ch == '\n') {
            char *ln = A.line.ptr ? A.line.ptr : (char *)"";
            size_t L = A.line.len;
            while (L && (ln[L - 1] == '\r')) ln[--L] = 0;
            if (L >= 5 && !strncmp(ln, "data:", 5)) {
                const char *p = ln + 5;
                while (*p == ' ') p++;
                if (strcmp(p, "[DONE]") != 0) handle_event(p, strlen(p));
            } else if (L > 0 && ln[0] == '{') {
                handle_event(ln, L);       /* plain JSON line (non-SSE response) */
            }
            if (L > 0 && A.raw.len < 8192) { uw_str_appendn(&A.raw, ln, L); uw_str_append(&A.raw, "\n"); }
            A.line.len = 0;
            if (A.line.ptr) A.line.ptr[0] = 0;
        } else {
            uw_str_appendn(&A.line, &ch, 1);
        }
    }
}

static int worker_main(void *u) {
    UW_UNUSED(u);
    HttpReq r;
    memset(&r, 0, sizeof r);
    r.url = A.req_url;
    r.method = "POST";
    r.headers = A.req_headers;
    r.body = A.req_body;
    r.body_len = strlen(A.req_body);
    r.proxy = A.req_proxy;
    r.timeout_ms = A.req_timeout;
    r.on_data = on_data;
    r.cancel = &A.cancel;
    HttpResult res;
    f64 t0 = uw_time_now();
    http_request(&r, &res);
    if (A.line.len) on_data(NULL, "\n", 1);   /* flush a trailing line without newline */
    uw_mutex_lock(&A.m);
    A.status = res.status;
    if (res.err[0]) snprintf(A.err, sizeof A.err, "%s", res.err);
    uw_mutex_unlock(&A.m);
    UW_LOGI("ai: response HTTP %d in %.1f s (%zu chars, %d tool calls)%s", res.status, uw_time_now() - t0, A.content.len, A.ncalls,
            res.used_ca_fallback ? " [bundled CA]" : "");
    uw_atomic_store32(&A.done, 1);
    return 0;
}

/* ---- request building ---------------------------------------------------------------------------------------- */
static yyjson_mut_val *msg_json(yyjson_mut_doc *d, const char *role, const char *content) {
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_obj_add_str(d, o, "role", role);
    yyjson_mut_obj_add_strcpy(d, o, "content", content ? content : "");
    return o;
}

static char *build_body(void) {
    const AiProvider *p = prov();
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *msgs = yyjson_mut_arr(d);
    yyjson_mut_arr_append(msgs, msg_json(d, "system", A.system_prompt));
    for (size_t i = 0; i < uw_vec_len(A.msgs); i++) {
        AiMsg *m = &A.msgs[i];
        if (m->role == AI_USER) yyjson_mut_arr_append(msgs, msg_json(d, "user", m->api_content ? m->api_content : m->content));
        else if (m->role == AI_ASSISTANT) {
            yyjson_mut_val *o = msg_json(d, "assistant", m->content);
            if (m->reasoning && m->reasoning[0]) yyjson_mut_obj_add_strcpy(d, o, "reasoning_content", m->reasoning);
            if (uw_vec_len(m->calls)) {
                yyjson_mut_val *tcs = yyjson_mut_arr(d);
                for (size_t k = 0; k < uw_vec_len(m->calls); k++) {
                    AiCall *c = &m->calls[k];
                    yyjson_mut_val *tc = yyjson_mut_obj(d);
                    yyjson_mut_obj_add_strcpy(d, tc, "id", c->id);
                    yyjson_mut_obj_add_str(d, tc, "type", "function");
                    yyjson_mut_val *fn = yyjson_mut_obj(d);
                    yyjson_mut_obj_add_strcpy(d, fn, "name", c->name);
                    yyjson_mut_obj_add_strcpy(d, fn, "arguments", c->args ? c->args : "{}");
                    yyjson_mut_obj_add_val(d, tc, "function", fn);
                    yyjson_mut_arr_append(tcs, tc);
                }
                yyjson_mut_obj_add_val(d, o, "tool_calls", tcs);
            }
            yyjson_mut_arr_append(msgs, o);
            for (size_t k = 0; k < uw_vec_len(m->calls); k++) {
                AiCall *c = &m->calls[k];
                yyjson_mut_val *t = msg_json(d, "tool", c->result ? c->result : "{\"ok\":false,\"error\":\"未执行\"}");
                yyjson_mut_obj_add_strcpy(d, t, "tool_call_id", c->id);
                yyjson_mut_arr_append(msgs, t);
            }
        }
    }
    yyjson_mut_doc_set_root(d, msgs);
    char *ms = yyjson_mut_write(d, YYJSON_WRITE_ALLOW_INVALID_UNICODE, NULL);
    yyjson_mut_doc_free(d);
    UwStr b = { 0 };
    uw_str_appendf(&b, "{\"model\":\"%s\",\"stream\":true,\"stream_options\":{\"include_usage\":true}", p->model);
    if (p->max_tokens > 0) uw_str_appendf(&b, ",\"max_tokens\":%d", p->max_tokens);
    if (p->thinking == 1) uw_str_append(&b, ",\"thinking\":{\"type\":\"enabled\"}");
    else if (p->thinking == 2) uw_str_append(&b, ",\"thinking\":{\"type\":\"disabled\"}");
    if (p->thinking == 2 || !p->reasoning) uw_str_appendf(&b, ",\"temperature\":%.2f", p->temperature);
    if (p->supports_tools) {
        uw_str_append(&b, ",\"tool_choice\":\"auto\",\"tools\":");
        uw_str_append(&b, A.tools_json);
    }
    uw_str_append(&b, ",\"messages\":");
    uw_str_append(&b, ms);
    uw_str_append(&b, "}");
    free(ms);
    return b.ptr;
}

static void start_request(void) {
    const AiProvider *p = prov();
    stream_reset();
    uw_free(A.req_body);
    A.req_body = build_body();
    endpoint(p, "/chat/completions", A.req_url, sizeof A.req_url);
    headers_for(p, A.req_headers, sizeof A.req_headers);
    snprintf(A.req_proxy, sizeof A.req_proxy, "%s", p->proxy);
    A.req_timeout = (p->timeout_s > 0 ? p->timeout_s : 120) * 1000;
    memset(&A.cancel, 0, sizeof A.cancel);
    A.state = AI_REQUESTING;
    A.steps++;
    UW_LOGI("ai: request #%d to %s model=%s (%zu bytes)", A.steps, A.req_url, p->model, strlen(A.req_body));
    A.worker = uw_thread_start("uw-ai", worker_main, NULL);
}

/* ---- conversation ---------------------------------------------------------------------------------------------- */
static void push_msg(AiRole role, const char *content) {
    AiMsg m;
    memset(&m, 0, sizeof m);
    m.role = role;
    m.content = uw_strdup(content ? content : "");
    m.turn = A.turn;
    uw_vec_push(A.msgs, m);
}

/* screenshots / UI tests: show a conversation without a provider */
void ai_debug_push(bool user, const char *text) { push_msg(user ? AI_USER : AI_ASSISTANT, text); }

static void notice(const char *text, bool error) {
    push_msg(AI_NOTICE, text);
    A.msgs[uw_vec_len(A.msgs) - 1].error = error;
}

static void end_turn(void) {
    if (A.txn_open && E) {
        editor_txn_end();
        A.txn_open = false;
        if (A.turn >= 0 && A.turn < 256) A.turn_undo_depth[A.turn] = uw_vec_len(E->undo.undo);
    }
    A.state = AI_IDLE;
    ui_request_redraw();
}

static char *editor_context(void) {
    if (!E) return uw_strdup("");
    UwProject *p = E->proj;
    PlaybackStatus st;
    playback_status(E->pb, &st);
    static const char *sk[] = { "无", "墙面", "片段", "图层", "素材", "轨道片段", "模糊扩展区域（片段）" };
    char sel[128] = "无";
    if (E->sel == SEL_WALL) snprintf(sel, sizeof sel, "墙面 %s", project_wall_name(E->sel_wall));
    else if (E->sel != SEL_NONE) snprintf(sel, sizeof sel, "%s %s", sk[E->sel], E->sel_id);
    static const char *modes[] = { "无需审批", "自动审批", "手动审批" };
    char *ui = ui_nav_context_line();
    char showing[200] = "无";
    int ci = project_clip_at(p, st.time);
    if (ci >= 0) {
        const UwAsset *a = project_find_asset(p, p->clips[ci].asset);
        snprintf(showing, sizeof showing, "第 %d 段 %s (id %s)", ci + 1, a && a->name ? a->name : "", p->clips[ci].id);
    }
    if (E->sel == SEL_CLIP) {
        int si = -1;
        for (size_t i = 0; i < uw_vec_len(p->clips); i++) if (!strcmp(p->clips[i].id, E->sel_id)) si = (int)i;
        if (si >= 0) {
            const UwAsset *a = project_find_asset(p, p->clips[si].asset);
            snprintf(sel, sizeof sel, "片段 第 %d 段 %s (id %s)", si + 1, a && a->name ? a->name : "", p->clips[si].id);
        }
    }
    char *r = uw_fmt("\n\n[编辑器状态] 选中: %s · 预览里正在显示: %s · 播放时间 %.1f s %s · 界面 %s · 画布 %d×%d，左墙 %d / 中墙 %d / 右墙 %d px · 素材 %d 个 · 播放列表 %d 段 · %s · 审批模式: %s\n%s",
                     sel, showing, st.time, st.playing ? "(播放中)" : "(暂停)", E->pro ? "专业" : "基础", p->canvas_w, p->canvas_h, p->split[0], p->split[1] - p->split[0],
                     p->canvas_w - p->split[1], (int)uw_vec_len(p->assets), (int)uw_vec_len(p->clips), E->dirty ? "有未保存的修改" : "已保存",
                     modes[UW_CLAMP(g_settings.ai_confirm_mode, 0, 2)], ui);
    uw_free(ui);
    return r;
}

bool ai_send(const char *text) { return ai_send_with(text, NULL, NULL); }

bool ai_send_with(const char *text, const char *shown, const char *api_extra) {
    if (A.state != AI_IDLE || !text || (!text[0] && !(shown && shown[0]))) return false;
    char why[256];
    if (!ai_ready(why, sizeof why)) { notice(why, true); return false; }
    A.turn++;
    A.steps = 0;
    A.approve_all = false;
    char *vis = shown && shown[0] ? uw_fmt("%s%s%s", text, text[0] ? "\n\n" : "", shown) : NULL;
    push_msg(AI_USER, vis ? vis : text);
    uw_free(vis);
    char *ctx = editor_context();
    char *cite = ai_sessions_citations(text);   /* conversations the user linked (uw://ai/session/...) */
    A.msgs[uw_vec_len(A.msgs) - 1].api_content = uw_fmt("%s%s%s%s", text, api_extra ? api_extra : "", cite ? cite : "", ctx);
    uw_free(cite);
    uw_free(ctx);
    if (E && !A.txn_open) { editor_txn_begin(); A.txn_open = true; }
    start_request();
    return true;
}

void ai_retry(void) {
    if (A.state != AI_IDLE) return;
    /* drop trailing notices, then resend the conversation */
    while (uw_vec_len(A.msgs) && A.msgs[uw_vec_len(A.msgs) - 1].role == AI_NOTICE) {
        AiMsg *m = &A.msgs[uw_vec_len(A.msgs) - 1];
        uw_free(m->content);
        uw_vec_pop(A.msgs);
    }
    if (!uw_vec_len(A.msgs)) return;
    A.steps = 0;
    if (E && !A.txn_open) { editor_txn_begin(); A.txn_open = true; }
    start_request();
}

void ai_stop(void) {
    if (A.state == AI_REQUESTING) {
        http_cancel(&A.cancel);
        uw_thread_join(A.worker);
        A.worker = NULL;
    }
    if (uw_vec_len(A.msgs)) {
        AiMsg *m = &A.msgs[uw_vec_len(A.msgs) - 1];
        for (size_t k = 0; m->role == AI_ASSISTANT && k < uw_vec_len(m->calls); k++) {
            if (m->calls[k].state == CALL_RUNNING && m->calls[k].job) {      /* stop the long command, wait briefly */
                api_job_cancel(m->calls[k].job);
                char *r = api_job_result(m->calls[k].job);
                m->calls[k].job = NULL;
                free(r);
                m->calls[k].state = CALL_PENDING;
            }
            if (m->calls[k].state == CALL_PENDING || m->calls[k].state == CALL_CONFIRM) {
                m->calls[k].state = CALL_SKIPPED;
                uw_free(m->calls[k].result);
                m->calls[k].result = uw_strdup("{\"ok\":false,\"error\":\"用户停止了本轮操作\"}");
            }
        }
    }
    notice("已停止", false);
    end_turn();
}

static void free_msg(AiMsg *m) {
    uw_free(m->content);
    uw_free(m->api_content);
    uw_free(m->reasoning);
    for (size_t k = 0; k < uw_vec_len(m->calls); k++) { uw_free(m->calls[k].args); uw_free(m->calls[k].result); }
    uw_vec_free(m->calls);
}

void ai_new_chat(void) {
    if (A.state != AI_IDLE) ai_stop();
    for (size_t i = 0; i < uw_vec_len(A.msgs); i++) free_msg(&A.msgs[i]);
    uw_vec_clear(A.msgs);
    A.turn = 0;
    memset(A.turn_undo_depth, 0, sizeof A.turn_undo_depth);   /* undo records belong to the old conversation */
    ui_request_redraw();
}

/* ---- conversation <-> JSON (sessions) ------------------------------------------------------------------------- */
static const char *k_roles[] = { "user", "assistant", "notice" };

char *ai_conversation_json(void) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, root);
    yyjson_mut_obj_add_int(d, root, "turn", A.turn);
    yyjson_mut_val *arr = yyjson_mut_arr(d);
    for (size_t i = 0; i < uw_vec_len(A.msgs); i++) {
        const AiMsg *m = &A.msgs[i];
        yyjson_mut_val *o = yyjson_mut_obj(d);
        yyjson_mut_obj_add_str(d, o, "role", k_roles[UW_CLAMP((int)m->role, 0, 2)]);
        yyjson_mut_obj_add_strcpy(d, o, "content", m->content ? m->content : "");
        if (m->api_content) yyjson_mut_obj_add_strcpy(d, o, "api", m->api_content);
        if (m->reasoning) yyjson_mut_obj_add_strcpy(d, o, "reasoning", m->reasoning);
        yyjson_mut_obj_add_int(d, o, "turn", m->turn);
        if (m->error) yyjson_mut_obj_add_bool(d, o, "error", true);
        if (uw_vec_len(m->calls)) {
            yyjson_mut_val *ca = yyjson_mut_arr(d);
            for (size_t k = 0; k < uw_vec_len(m->calls); k++) {
                const AiCall *c = &m->calls[k];
                yyjson_mut_val *co = yyjson_mut_obj(d);
                yyjson_mut_obj_add_strcpy(d, co, "id", c->id);
                yyjson_mut_obj_add_strcpy(d, co, "name", c->name);
                if (c->args) yyjson_mut_obj_add_strcpy(d, co, "args", c->args);
                if (c->result) yyjson_mut_obj_add_strcpy(d, co, "result", c->result);
                /* a call still waiting when the conversation is stored can never be answered later */
                AiCallState st = c->state == CALL_PENDING || c->state == CALL_CONFIRM || c->state == CALL_RUNNING ? CALL_SKIPPED : c->state;
                yyjson_mut_obj_add_int(d, co, "state", (int)st);
                yyjson_mut_arr_append(ca, co);
            }
            yyjson_mut_obj_add_val(d, o, "calls", ca);
        }
        yyjson_mut_arr_append(arr, o);
    }
    yyjson_mut_obj_add_val(d, root, "messages", arr);
    size_t len;
    char *js = yyjson_mut_write(d, YYJSON_WRITE_ALLOW_INVALID_UNICODE, &len);
    yyjson_mut_doc_free(d);
    char *out = uw_strdup(js ? js : "{}");
    free(js);
    return out;
}

static char *jdup(yyjson_val *o, const char *k) {
    const char *s = yyjson_get_str(yyjson_obj_get(o, k));
    return s ? uw_strdup(s) : NULL;
}

bool ai_conversation_load(const char *json, size_t n) {
    yyjson_doc *doc = json ? yyjson_read(json, n, YYJSON_READ_ALLOW_INVALID_UNICODE) : NULL;
    if (!doc) return false;
    ai_new_chat();
    yyjson_val *root = yyjson_doc_get_root(doc);
    A.turn = (int)yyjson_get_int(yyjson_obj_get(root, "turn"));
    size_t i, cnt;
    yyjson_val *mv;
    yyjson_arr_foreach(yyjson_obj_get(root, "messages"), i, cnt, mv) {
        AiMsg m;
        memset(&m, 0, sizeof m);
        const char *role = yyjson_get_str(yyjson_obj_get(mv, "role"));
        m.role = role && !strcmp(role, "user") ? AI_USER : role && !strcmp(role, "notice") ? AI_NOTICE : AI_ASSISTANT;
        m.content = jdup(mv, "content");
        if (!m.content) m.content = uw_strdup("");
        m.api_content = jdup(mv, "api");
        m.reasoning = jdup(mv, "reasoning");
        m.turn = (int)yyjson_get_int(yyjson_obj_get(mv, "turn"));
        m.error = yyjson_get_bool(yyjson_obj_get(mv, "error"));
        size_t k, kn;
        yyjson_val *cv;
        yyjson_arr_foreach(yyjson_obj_get(mv, "calls"), k, kn, cv) {
            AiCall c;
            memset(&c, 0, sizeof c);
            snprintf(c.id, sizeof c.id, "%s", yyjson_get_str(yyjson_obj_get(cv, "id")) ? yyjson_get_str(yyjson_obj_get(cv, "id")) : "");
            snprintf(c.name, sizeof c.name, "%s", yyjson_get_str(yyjson_obj_get(cv, "name")) ? yyjson_get_str(yyjson_obj_get(cv, "name")) : "");
            c.args = jdup(cv, "args");
            c.result = jdup(cv, "result");
            c.state = (AiCallState)yyjson_get_int(yyjson_obj_get(cv, "state"));
            uw_vec_push(m.calls, c);
        }
        uw_vec_push(A.msgs, m);
    }
    yyjson_doc_free(doc);
    ui_request_redraw();
    return true;
}

u32 ai_conversation_sig(void) {
    u32 h = (u32)uw_vec_len(A.msgs) * 2654435761u;
    for (size_t i = 0; i < uw_vec_len(A.msgs); i++) {
        const AiMsg *m = &A.msgs[i];
        h = h * 31 + (u32)(m->content ? strlen(m->content) : 0);
        for (size_t k = 0; k < uw_vec_len(m->calls); k++) h = h * 31 + (u32)m->calls[k].state + (u32)(m->calls[k].result ? strlen(m->calls[k].result) : 0);
    }
    return h;
}

/* ---- tool execution ---------------------------------------------------------------------------------------------- */
/* Approval modes: 0 无需审批 (run everything), 1 自动审批 (only system-level / destructive commands
 * ask), 2 手动审批 (every command that changes something asks). Read-only commands never ask. */
static bool needs_confirm(const ApiCmd *c) {
    int mode = g_settings.ai_confirm_mode;
    if (mode == 0 || A.approve_all) return false;
    if (c->flags & API_READ) return false;
    if (c->flags & API_DANGER) return true;
    return mode == 2 && !(c->flags & API_READ);
}

static void set_call_result(AiCall *c, char *res);

static void run_call(AiCall *c) {
    yyjson_doc *ad = c->args && c->args[0] ? yyjson_read(c->args, strlen(c->args), YYJSON_READ_ALLOW_TRAILING_COMMAS) : NULL;
    char *res;
    if (c->args && c->args[0] && !ad) res = uw_strdup("{\"ok\":false,\"error\":\"参数不是合法的 JSON，请检查后重试\"}");
    else {
        const ApiCmd *cmd = api_find(c->name);
        if (cmd && cmd->async) {        /* long command: advances every frame (process_tools) */
            if (ad) yyjson_doc_free(ad);
            c->job = api_job_start(c->name, c->args && c->args[0] ? c->args : NULL);
            c->state = CALL_RUNNING;
            c->started = uw_time_now();
            c->progress[0] = 0;
            return;
        }
        char *raw = api_exec_json(c->name, c->args && c->args[0] ? c->args : NULL);
        res = uw_strdup(raw ? raw : "{\"ok\":false}");
        free(raw);
    }
    if (ad) yyjson_doc_free(ad);
    set_call_result(c, res);
}

static void set_call_result(AiCall *c, char *res) {
    if (strlen(res) > TOOL_RESULT_MAX) {
        res[TOOL_RESULT_MAX] = 0;
        char *t = uw_fmt("%s…(结果过长已截断，请用更精确的查询)", res);
        uw_free(res);
        res = t;
    }
    c->state = strstr(res, "\"ok\":true") ? CALL_OK : CALL_ERROR;
    uw_free(c->result);
    c->result = res;
}

static void process_tools(void) {
    AiMsg *m = &A.msgs[uw_vec_len(A.msgs) - 1];
    for (size_t k = 0; k < uw_vec_len(m->calls); k++) {
        AiCall *c = &m->calls[k];
        if (c->state == CALL_RUNNING) {
            if (!api_job_step(c->job, c->progress, sizeof c->progress)) { ui_request_redraw(); return; }   /* next frame */
            char *raw = api_job_result(c->job);
            c->job = NULL;
            set_call_result(c, uw_strdup(raw ? raw : "{\"ok\":false,\"error\":\"执行失败\"}"));
            free(raw);
            ui_request_redraw();
            continue;
        }
        if (c->state == CALL_CONFIRM) { A.state = AI_CONFIRM; return; }
        if (c->state != CALL_PENDING) continue;
        const ApiCmd *cmd = api_find(c->name);
        if (!cmd) {
            c->state = CALL_ERROR;
            c->result = uw_fmt("{\"ok\":false,\"error\":\"没有名为 %s 的工具\"}", c->name);
            continue;
        }
        if (needs_confirm(cmd)) { c->state = CALL_CONFIRM; A.state = AI_CONFIRM; ui_request_redraw(); return; }
        run_call(c);
        if (c->state == CALL_RUNNING) { ui_request_redraw(); return; }     /* calls run one after another */
    }
    /* all calls resolved -> next round */
    if (A.steps >= UW_MAX(g_settings.ai_max_steps, 4)) {
        notice("已达到单轮最大操作步数，AI 暂停。可以继续发送消息让它接着完成。", false);
        end_turn();
        return;
    }
    start_request();
}

void ai_confirm(int mi, int ci, bool allow) {
    if (mi < 0 || mi >= (int)uw_vec_len(A.msgs)) return;
    AiMsg *m = &A.msgs[mi];
    if (ci < 0 || ci >= (int)uw_vec_len(m->calls)) return;
    AiCall *c = &m->calls[ci];
    if (c->state != CALL_CONFIRM) return;
    if (allow) {
        c->state = CALL_PENDING;
        run_call(c);
    } else {
        c->state = CALL_DENIED;
        c->result = uw_strdup("{\"ok\":false,\"error\":\"用户拒绝了该操作，请不要重试，改为向用户说明\"}");
    }
    A.state = AI_TOOLS;
}

void ai_approve_all(void) {
    if (A.state != AI_CONFIRM || !uw_vec_len(A.msgs)) return;
    A.approve_all = true;
    AiMsg *m = &A.msgs[uw_vec_len(A.msgs) - 1];
    for (size_t k = 0; k < uw_vec_len(m->calls); k++)
        if (m->calls[k].state == CALL_CONFIRM) { m->calls[k].state = CALL_PENDING; run_call(&m->calls[k]); }
    A.state = AI_TOOLS;
}

int ai_pending_confirms(void) {
    if (!uw_vec_len(A.msgs)) return 0;
    AiMsg *m = &A.msgs[uw_vec_len(A.msgs) - 1];
    int n = 0;
    for (size_t k = 0; k < uw_vec_len(m->calls); k++) if (m->calls[k].state == CALL_CONFIRM || m->calls[k].state == CALL_PENDING) n++;
    return n;
}

void ai_update(void) {
    ai_sessions_tick();
    if (A.state == AI_REQUESTING && uw_atomic_load32(&A.done)) {
        uw_thread_join(A.worker);
        A.worker = NULL;
        uw_mutex_lock(&A.m);
        int status = A.status;
        bool ok = status == 200 && !A.err[0];
        if (!ok) {
            char msg[768];
            const char *detail = A.err;
            char parsed[400] = { 0 };
            if (A.raw.ptr) {
                yyjson_doc *d = yyjson_read(A.raw.ptr, A.raw.len, YYJSON_READ_STOP_WHEN_DONE);
                const char *em = d ? yyjson_get_str(yyjson_obj_get(yyjson_obj_get(yyjson_doc_get_root(d), "error"), "message")) : NULL;
                if (em) snprintf(parsed, sizeof parsed, "%s", em);
                if (d) yyjson_doc_free(d);
            }
            const char *hint = status == 401 ? "API Key 无效或已过期，请在设置中检查" : status == 402 ? "账户余额不足" :
                               status == 429 ? "请求过于频繁或额度受限，请稍后重试" : status >= 500 ? "服务器繁忙，请稍后重试" :
                               status == 400 ? "请求参数被拒绝" : "";
            snprintf(msg, sizeof msg, "请求失败%s%s%s%s%s", status > 0 ? ui_fmt("（HTTP %d）", status) : "", hint[0] ? "：" : "", hint,
                     parsed[0] ? " · " : (detail[0] ? " · " : ""), parsed[0] ? parsed : detail);
            uw_mutex_unlock(&A.m);
            UW_LOGW("ai: %s", msg);
            notice(msg, true);
            end_turn();
            return;
        }
        AiMsg m;
        memset(&m, 0, sizeof m);
        m.role = AI_ASSISTANT;
        m.turn = A.turn;
        m.content = uw_strdup(A.content.ptr ? A.content.ptr : "");
        m.reasoning = A.reasoning.len ? uw_strdup(A.reasoning.ptr) : NULL;
        for (int i = 0; i < A.ncalls; i++) {
            if (!A.calls[i].name[0]) continue;
            AiCall c;
            memset(&c, 0, sizeof c);
            snprintf(c.id, sizeof c.id, "%s", A.calls[i].id[0] ? A.calls[i].id : ui_fmt("call_%d_%d", A.steps, i));
            snprintf(c.name, sizeof c.name, "%s", A.calls[i].name);
            c.args = uw_strdup(A.calls[i].args.ptr ? A.calls[i].args.ptr : "{}");
            c.state = CALL_PENDING;
            uw_vec_push(m.calls, c);
        }
        bool truncated = !strcmp(A.finish, "length");
        uw_mutex_unlock(&A.m);
        uw_vec_push(A.msgs, m);
        if (uw_vec_len(m.calls)) { A.state = AI_TOOLS; process_tools(); }
        else {
            if (truncated) notice("回复达到长度上限被截断，可以发送“继续”。", false);
            end_turn();
        }
        ui_request_redraw();
        return;
    }
    if (A.state == AI_TOOLS) process_tools();
    if (A.state == AI_REQUESTING) ui_request_redraw();   /* animate streaming text */
}

bool ai_busy(void) { return A.state != AI_IDLE; }
AiState ai_state(void) { return A.state; }
AiMsg *ai_messages(int *count) { *count = (int)uw_vec_len(A.msgs); return A.msgs; }

void ai_stream_view(AiStreamView *v) {
    memset(v, 0, sizeof *v);
    if (A.state != AI_REQUESTING) return;
    uw_mutex_lock(&A.m);
    v->content = uw_strdup(A.content.ptr ? A.content.ptr : "");
    v->reasoning = uw_strdup(A.reasoning.ptr ? A.reasoning.ptr : "");
    v->ncalls = A.ncalls;
    for (int i = 0; i < A.ncalls && i < 16; i++) snprintf(v->call_names[i], 64, "%s", A.calls[i].name);
    uw_mutex_unlock(&A.m);
}
void ai_free_stream_view(AiStreamView *v) { uw_free(v->content); uw_free(v->reasoning); }

bool ai_can_undo_turn(int turn) {
    if (!E || turn <= 0 || turn >= 256 || A.state != AI_IDLE) return false;
    size_t d = A.turn_undo_depth[turn];
    return d > 0 && d == uw_vec_len(E->undo.undo) && !E->gesture_open && turn == A.turn;
}
void ai_undo_turn(int turn) {
    if (!ai_can_undo_turn(turn)) return;
    editor_undo();
    A.turn_undo_depth[turn] = 0;
    notice("已撤销本轮 AI 所做的全部修改", false);
}

void ai_usage(i64 *p, i64 *c, i64 *h) { *p = A.tok_prompt; *c = A.tok_completion; *h = A.tok_cache; }

/* ---- provider test ------------------------------------------------------------------------------------------- */
static void test_data(void *u, const char *d, size_t n) { UW_UNUSED(u); if (A.test_body.len < 65536) uw_str_appendn(&A.test_body, d, n); }

static int test_main(void *u) {
    UW_UNUSED(u);
    AiProvider *p = &A.test_provider;
    char url[512], hdr[1024];
    HttpReq r;
    memset(&r, 0, sizeof r);
    uw_str_free(&A.test_body);
    char *body = NULL;
    if (A.test_list) {
        endpoint(p, "/models", url, sizeof url);
        snprintf(hdr, sizeof hdr, "Authorization: Bearer %s\r\n", api_key_for(p));
        r.method = "GET";
    } else {
        endpoint(p, "/chat/completions", url, sizeof url);
        snprintf(hdr, sizeof hdr, "Content-Type: application/json\r\nAuthorization: Bearer %s\r\n", api_key_for(p));
        body = uw_fmt("{\"model\":\"%s\",\"max_tokens\":64,%s\"messages\":[{\"role\":\"user\",\"content\":\"请调用 ping 工具。\"}],"
                      "\"tools\":[{\"type\":\"function\",\"function\":{\"name\":\"ping\",\"description\":\"连通性测试\",\"parameters\":{\"type\":\"object\",\"properties\":{}}}}]}",
                      p->model, p->thinking == 2 ? "\"thinking\":{\"type\":\"disabled\"}," : "");
        r.method = "POST";
        r.body = body;
        r.body_len = strlen(body);
    }
    r.url = url;
    r.headers = hdr;
    r.proxy = p->proxy;
    r.timeout_ms = 30000;
    r.on_data = test_data;
    HttpResult res;
    f64 t0 = uw_time_now();
    http_request(&r, &res);
    f64 dt = uw_time_now() - t0;
    A.test_ok = res.status == 200;
    yyjson_doc *d = A.test_body.ptr ? yyjson_read(A.test_body.ptr, A.test_body.len, 0) : NULL;
    yyjson_val *root = d ? yyjson_doc_get_root(d) : NULL;
    if (!A.test_ok) {
        const char *em = root ? yyjson_get_str(yyjson_obj_get(yyjson_obj_get(root, "error"), "message")) : NULL;
        char st[32];
        snprintf(st, sizeof st, "HTTP %d", res.status);
        snprintf(A.test_msg, sizeof A.test_msg, "%s%s%s", res.status ? st : res.err, em ? " · " : "", em ? em : "");
    } else if (A.test_list) {
        A.test_nmodels = 0;
        size_t i, n;
        yyjson_val *it;
        yyjson_arr_foreach(yyjson_obj_get(root, "data"), i, n, it) {
            const char *id = yyjson_get_str(yyjson_obj_get(it, "id"));
            if (id && A.test_nmodels < 16) snprintf(A.test_models[A.test_nmodels++], 96, "%s", id);
        }
        snprintf(A.test_msg, sizeof A.test_msg, "获取到 %d 个模型", A.test_nmodels);
    } else {
        yyjson_val *msg = yyjson_obj_get(yyjson_arr_get(yyjson_obj_get(root, "choices"), 0), "message");
        bool tools = yyjson_arr_size(yyjson_obj_get(msg, "tool_calls")) > 0;
        snprintf(A.test_msg, sizeof A.test_msg, "连接成功 · %.1f 秒 · %s", dt, tools ? "支持工具调用 ✓" : "模型未调用工具，可能不支持函数调用");
        if (!tools) A.test_ok = false;
    }
    if (d) yyjson_doc_free(d);
    uw_free(body);
    uw_atomic_store32(&A.test_done, 1);
    return 0;
}

void ai_test_start(const AiProvider *p, bool list_models) {
    if (A.test_thread) return;
    A.test_provider = *p;
    A.test_list = list_models;
    A.test_done = 0;
    A.test_msg[0] = 0;
    A.test_thread = uw_thread_start("uw-ai-test", test_main, NULL);
}

bool ai_test_poll(bool *ok, char *msg, size_t n, char models[16][96], int *nmodels) {
    if (!A.test_thread || !uw_atomic_load32(&A.test_done)) return false;
    uw_thread_join(A.test_thread);
    A.test_thread = NULL;
    *ok = A.test_ok;
    snprintf(msg, n, "%s", A.test_msg);
    if (models && nmodels) {
        *nmodels = A.test_nmodels;
        memcpy(models, A.test_models, sizeof A.test_models);
    }
    return true;
}

/* ---- lifecycle --------------------------------------------------------------------------------------------------- */
void ai_init(const char *assets_dir) {
    memset(&A, 0, sizeof A);
    char *ca = uw_path_join(assets_dir, "certs\\cacert.pem");
    http_init(ca);
    uw_free(ca);
    api_init();
    ai_sessions_register_api();
    A.tools_json = api_tools_json(API_REMOTE & 0);
    /* the jump targets are maintained next to their implementation (ui_nav.c) */
    const char *ph = strstr(k_system, "%TARGETS%");
    A.system_prompt = ph ? uw_fmt("%.*s%s%s", (int)(ph - k_system), k_system, UI_NAV_TARGETS_HELP, ph + 9) : uw_strdup(k_system);
}

void ai_shutdown(void) {
    if (A.state == AI_REQUESTING) { http_cancel(&A.cancel); uw_thread_join(A.worker); A.state = AI_IDLE; }
    ai_sessions_shutdown();
    if (A.test_thread) uw_thread_join(A.test_thread);
    for (size_t i = 0; i < uw_vec_len(A.msgs); i++) free_msg(&A.msgs[i]);
    uw_vec_free(A.msgs);
    free(A.tools_json);
    uw_free(A.system_prompt);
    uw_free(A.req_body);
    stream_reset();
    uw_str_free(&A.test_body);
}

/* ---- headless (tests / CLI) ---------------------------------------------------------------------------------------- */
int ai_run_headless(const char *prompt, int auto_confirm) {
    if (!ai_send(prompt)) {
        int n;
        AiMsg *m = ai_messages(&n);
        printf("cannot send: %s\n", n ? m[n - 1].content : "?");
        return 1;
    }
    f64 deadline = uw_time_now() + 600;
    while (A.state != AI_IDLE && uw_time_now() < deadline) {
        ai_update();
        if (A.state == AI_CONFIRM) {
            AiMsg *m = &A.msgs[uw_vec_len(A.msgs) - 1];
            for (size_t k = 0; k < uw_vec_len(m->calls); k++)
                if (m->calls[k].state == CALL_CONFIRM) {
                    printf("  [confirm] %s -> %s\n", m->calls[k].name, auto_confirm ? "allow" : "deny");
                    ai_confirm((int)uw_vec_len(A.msgs) - 1, (int)k, auto_confirm != 0);
                }
        }
        uw_sleep_ms(5);
    }
    int n;
    AiMsg *m = ai_messages(&n);
    int errors = 0;
    for (int i = 0; i < n; i++) {
        if (m[i].role == AI_USER) printf("\n>>> 用户: %s\n", m[i].content);
        else if (m[i].role == AI_NOTICE) { printf("[提示] %s\n", m[i].content); if (m[i].error) errors++; }
        else {
            if (m[i].reasoning) printf("  (思考 %zu 字)\n", strlen(m[i].reasoning));
            for (size_t k = 0; k < uw_vec_len(m[i].calls); k++) {
                AiCall *c = &m[i].calls[k];
                char res[200];
                snprintf(res, sizeof res, "%s", c->result ? c->result : "");
                printf("  -> %s %s  =>  %s%s\n", c->name, c->args ? c->args : "", res, c->result && strlen(c->result) > 199 ? "…" : "");
            }
            if (m[i].content && m[i].content[0]) printf("<<< AI: %s\n", m[i].content);
        }
    }
    i64 p, c, h;
    ai_usage(&p, &c, &h);
    printf("\n[tokens] prompt %lld (cache hit %lld) · completion %lld · steps %d\n", (long long)p, (long long)h, (long long)c, A.steps);
    return errors;
}
