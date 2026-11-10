/* What the user sees, guiding them around the editor and interacting with dialogs - all through editor
   functions (never synthetic mouse / keyboard input). */
#include "api.h"
#include "../app/editor.h"
#include "../app/editor_ui.h"
#include "../app/library.h"
#include "../app/ui_nav.h"
#include "../app/debug_overlay.h"
#include "../app/ui_host.h"
#include "../ui/ui.h"

static bool cmd_get_ui_state(ApiCall *c) {
    ui_nav_state_json(c->doc, c->out);
    return true;
}

static bool cmd_ui_navigate(ApiCall *c) {
    const char *t = api_str(c, "target");
    char err[512];
    if (!ui_nav_open(t, err, sizeof err)) return api_fail(c, "%s", err);
    yyjson_mut_obj_add_strcpy(c->doc, c->out, "done", ui_nav_describe(t));
    return true;
}

static bool cmd_ui_highlight(ApiCall *c) {
    char err[768];
    if (!ui_nav_highlight(api_str(c, "control"), api_num(c, "seconds", 3.0), err, sizeof err)) return api_fail(c, "%s", err);
    return true;
}

static bool cmd_ui_section(ApiCall *c) {
    const char *id = api_str(c, "id");
    if (!id || !ui_section_set_open(id, api_bool(c, "open", true)))
        return api_fail(c, "当前属性面板中没有分组 %s（用 get_ui_state 查看 inspector.sections）", id ? id : "");
    return true;
}

static bool cmd_close_dialog(ApiCall *c) {
    if (ui_modal_is_open("settings") || ui_modal_is_open("export") || ui_modal_is_open("tpl-save") || ui_modal_is_open("tpl-gallery")) ui_modal_close();
    else return api_fail(c, "当前没有打开的对话框");
    return true;
}

static bool cmd_fill_dialog(ApiCall *c) {
    const char *dlg = api_str(c, "dialog");
    if (!dlg || strcmp(dlg, "save_template")) return api_fail(c, "目前支持 dialog=save_template（其它设置请直接用对应的命令修改）");
    yyjson_val *f = api_val(c, "fields");
    library_ui_template_form(yyjson_get_str(yyjson_obj_get(f, "name")), yyjson_get_str(yyjson_obj_get(f, "category")),
                             yyjson_get_str(yyjson_obj_get(f, "description")));
    if (api_bool(c, "submit", false)) {
        char err[256];
        if (!library_ui_template_form_submit(err, sizeof err)) return api_fail(c, "%s", err);
        yyjson_mut_obj_add_str(c->doc, c->out, "result", "模板已保存");
    } else {
        if (!ui_modal_is_open("tpl-save")) ui_modal_open("tpl-save");
        ui_highlight(ui_id("tpl-ok"), 3.0);
        yyjson_mut_obj_add_str(c->doc, c->out, "result", "已为用户填好表单并打开对话框，等待用户确认保存");
    }
    return true;
}

static bool cmd_debug_stats(ApiCall *c) {
    debug_stats_json(c->doc, c->out);
    return true;
}

static bool cmd_debug_overlay(ApiCall *c) {
    if (api_has(c, "show")) debug_overlay_set(api_bool(c, "show", true));
    if (api_has(c, "continuous")) ui_host_set_continuous(api_bool(c, "continuous", false));
    return true;
}

#define S(x) x
static const ApiCmd k_ui[] = {
    { "get_ui_state", "界面", API_READ,
      "读取用户此刻看到的界面：窗口与主题、左侧面板分页/预设分类、聚焦墙、打开的对话框（及表单内容）、选中的对象（图层完整属性）、"
      "右侧属性面板显示的分组（id/标题/是否展开）、播放状态、项目概况、导出进度。回答“这个怎么调”“我现在选的是什么”之类的问题前先调用。", NULL, cmd_get_ui_state },
    { "ui_navigate", "界面", API_READ,
      "带用户跳转到软件内的某个页面/对话框/对象（只改变界面显示，不修改项目）。target 为 uw:// 地址，例如 uw://settings/venue、uw://presets/effects、"
      "uw://select/layer/<ID>、uw://section/<分组ID>。也可以在回复里写 [按钮文字](uw://...) 让用户自己点击跳转。",
      S("{\"type\":\"object\",\"properties\":{\"target\":{\"type\":\"string\",\"description\":\"uw:// 跳转地址\"}},\"required\":[\"target\"]}"), cmd_ui_navigate },
    { "ui_highlight", "界面", API_READ,
      "在界面上闪烁标出某个按钮/面板几秒钟，引导用户去点（会先切换到能看到它的分页）。control 例如 save、export、inspector、preset:effects、section:<分组ID>、layer:<图层ID>。",
      S("{\"type\":\"object\",\"properties\":{\"control\":{\"type\":\"string\"},\"seconds\":{\"type\":\"number\"}},\"required\":[\"control\"]}"), cmd_ui_highlight },
    { "ui_section", "界面", API_READ, "展开或收起右侧属性面板中的分组（id 见 get_ui_state 的 inspector.sections）。",
      S("{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"open\":{\"type\":\"boolean\"}},\"required\":[\"id\"]}"), cmd_ui_section },
    { "close_dialog", "界面", API_READ, "关闭当前打开的对话框（设置、导出、模板库、保存模板）。", NULL, cmd_close_dialog },
    { "fill_dialog", "界面", 0,
      "替用户填写对话框表单：dialog=save_template，fields {name, category, description}。submit=false (默认) 只填好并打开对话框、标出“保存”按钮，由用户确认；"
      "submit=true 直接保存（仅在用户明确要求时）。",
      S("{\"type\":\"object\",\"properties\":{\"dialog\":{\"type\":\"string\",\"enum\":[\"save_template\"]},\"fields\":{\"type\":\"object\",\"properties\":{\"name\":{\"type\":\"string\"},\"category\":{\"type\":\"string\"},\"description\":{\"type\":\"string\"}}},\"submit\":{\"type\":\"boolean\"}},\"required\":[\"dialog\",\"fields\"]}"),
      cmd_fill_dialog },
    { "get_debug_stats", "诊断", API_READ,
      "读取运行诊断数据：界面帧率/帧间隔/各阶段耗时、画布合成 CPU/GPU 耗时、每个视频的解码方式与解码/显示帧率、队列、播放时钟、CPU/内存/显存。"
      "用户反馈“卡顿”“掉帧”“视频不流畅”时先调用它定位原因。", NULL, cmd_debug_stats },
    { "set_debug_overlay", "诊断", API_READ, "显示/隐藏调试信息面板 (F12)；continuous=true 让界面持续刷新以测量最大帧率。",
      S("{\"type\":\"object\",\"properties\":{\"show\":{\"type\":\"boolean\"},\"continuous\":{\"type\":\"boolean\"}}}"), cmd_debug_overlay },
};

void api_register_ui(void) { api_register(k_ui, (int)UW_ARRAY_COUNT(k_ui)); }
