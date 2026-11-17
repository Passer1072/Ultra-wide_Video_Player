/* Preset library UI: the "预设" tab in the left panel, the template gallery and the save-template dialog. */
#include "library.h"
#include "../font/font.h"
#include "editor_ui.h"
#include "../ai/agent.h"
#include "../platform/dialogs.h"
#include "../project/refl.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>

static int g_cat = LIB_TEMPLATES;
/* template scope ("套用到"): mixing templates = applying different templates to different regions */
static const char *k_tpl_scope[] = { "所有区域", "仅左墙", "仅右墙", "左右墙", "中墙两侧区域", "中墙叠加层" };
static const u32 k_tpl_mask[] = { 0, 1u << UW_WALL_LEFT, 1u << UW_WALL_RIGHT, (1u << UW_WALL_LEFT) | (1u << UW_WALL_RIGHT),
                                  (1u << UW_ZONE_BAR_LEFT) | (1u << UW_ZONE_BAR_RIGHT), 1u << UW_WALL_CENTER };
static int g_tpl_scope;

static void tpl_scope_picker(const char *id) {
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        ui_text("套用到", FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT } } }) { ui_dropdown(id, &g_tpl_scope, k_tpl_scope, (int)UW_ARRAY_COUNT(k_tpl_scope)); }
    }
}
static int g_target = -1;            /* -1 = follow the selection */
static int g_gallery_cat;            /* 0 = all */
static char g_tpl_name[64], g_tpl_cat[32] = "我的模板", g_tpl_desc[200];

static UwWallId target(void) { return g_target >= 0 ? (UwWallId)g_target : library_default_target(); }

/* the user's own presets: a "我的" badge that turns into a delete button on hover (asks before deleting) */
static struct { int cat; char key[64]; char name[64]; } g_del;
static void ask_delete(LibCat cat, const char *key, const char *name) {
    g_del.cat = (int)cat;
    snprintf(g_del.key, sizeof g_del.key, "%s", key);
    snprintf(g_del.name, sizeof g_del.name, "%s", name);
    ui_modal_open("lib-del");
}
static bool user_mark(const char *id, bool hover, LibCat cat, const char *key, const char *name) {
    bool asked = false;
    CLAY({ .layout = { .sizing = { CLAY_SIZING_FIT(0), CLAY_SIZING_FIXED(ui_dp(20)) }, .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        if (hover) {
            if (ui_icon_button_sized(ui_fmt("lib-del-%s", id), ICON_TRASH_2, "删除这个预设", false, 20, 11)) { ask_delete(cat, key, name); asked = true; }
        } else ui_badge("我的", g_theme.accent_soft, g_theme.dark ? g_theme.accent_hover : g_theme.accent);
    }
    return asked;
}

/* ---- small building blocks ------------------------------------------------------------------------------- */
/* wraps (long Chinese hints are cut off by a single-line text at narrow panel widths) */
static void help_caption(const char *s) { ui_help(ui_fmt("lib-help-%u", uw_hash_str(s)), s); }
static void caption(const char *s) { ui_paragraph(ui_fmt("lib-cap-%u", uw_hash_str(s)), s, FONT_REGULAR, UI_FS_SMALL, g_theme.text3, 1.35f); }

static bool card_begin(Clay_ElementId id, UiState *st, bool selected) {
    *st = ui_interact(id, true);
    Clay__OpenElement();
    Clay_ElementDeclaration d;
    memset(&d, 0, sizeof d);
    d.id = id;
    d.layout.sizing = (Clay_Sizing){ CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0) };
    d.layout.layoutDirection = CLAY_TOP_TO_BOTTOM;
    d.layout.childGap = (uint16_t)ui_dp(4);
    d.layout.padding = UI_PAD(4, 4, 4, 6);
    d.backgroundColor = ui_col(ui_mix(g_theme.panel2, g_theme.panel3, st->hover_t));
    d.cornerRadius = UI_RADIUS_ALL(9);
    d.border = (Clay_BorderElementConfig){ ui_col(selected ? g_theme.accent : ui_mix(g_theme.border, g_theme.accent, st->hover_t * 0.7f)), { 1, 1, 1, 1, 0 } };
    Clay__ConfigureOpenElement(d);
    if (st->hovered) ui_set_cursor(2);
    return true;
}
static void card_end(void) { Clay__CloseElement(); }

static void preview_box(const char *id, ID3D11ShaderResourceView *srv, int w, int h, f32 height_dp, UwColor ph) {
    if (srv) ui_image_cover(ui_id(id), srv, w, h, (Clay_Sizing){ CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_dp(height_dp)) }, 6);
    else {
        CLAY({ .id = ui_id(id), .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_dp(height_dp)) }, .childAlignment = { CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER } },
               .backgroundColor = ui_col(ph), .cornerRadius = UI_RADIUS_ALL(6) }) {
            ui_icon(ICON_LOADER_CIRCLE, 14, g_theme.text3);
        }
    }
}

static void region_picker(void) {
    static const char *names[] = { "跟随选中", "左墙", "中墙左侧区域", "中墙（叠加）", "中墙右侧区域", "右墙" };
    static const int map[] = { -1, UW_WALL_LEFT, UW_ZONE_BAR_LEFT, UW_WALL_CENTER, UW_ZONE_BAR_RIGHT, UW_WALL_RIGHT };
    int cur = 0;
    for (int i = 0; i < 6; i++) if (map[i] == g_target) cur = i;
    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
        ui_icon(ICON_MOUSE_POINTER_CLICK, 13, g_theme.text3);
        ui_text("应用到", FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT } } }) {
            if (ui_dropdown("lib-target", &cur, names, 6)) g_target = map[cur];
        }
    }
    if (g_target < 0) caption(ui_fmt("当前：%s", project_wall_name(target())));
}

/* ---- categories ------------------------------------------------------------------------------------------------ */
static void list_templates(void) {
    const Library *lib = library_get();
    for (int i = 0; i < lib->ntemplates; i++) {
        const UwTemplateInfo *t = &lib->templates[i];
        UiState st;
        Clay_ElementId cid = ui_idi("lib-tpl", i);
        card_begin(cid, &st, false);
        bool del = false;
        int w, h;
        ID3D11ShaderResourceView *srv = library_template_preview(i, &w, &h);
        preview_box(ui_fmt("lib-tpl-p-%d", i), srv, w, h, 64, g_theme.panel3);
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(4), .padding = UI_PAD(4, 4, 0, 0), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
               .clip = { .horizontal = true } }) {
            ui_text(t->name, FONT_MEDIUM, UI_FS_LABEL, g_theme.text);
            ui_spacer();
            if (t->user) del = user_mark(ui_fmt("tpl-%d", i), Clay_PointerOver(cid), LIB_TEMPLATES, t->name, t->name);
            for (int k = 0; k < t->npalette; k++) {
                UwColor c;
                refl_color_from_hex(t->palette[k], &c);
                CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(9)), CLAY_SIZING_FIXED(ui_dp(9)) } }, .backgroundColor = ui_col(c), .cornerRadius = UI_RADIUS_ALL(4.5f) }) {}
            }
        }
        card_end();
        ui_tooltip_for(cid, t->desc[0] ? t->desc : t->name);
        if (st.clicked && !del) library_apply_template_ui(i, k_tpl_mask[g_tpl_scope]);
    }
}

static void grid_images(const LibImage *items, int n, bool decor) {
    for (int i = 0; i < n; i += 2) {
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(6) } }) {
            for (int k = i; k < i + 2; k++) {
                if (k >= n) { CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT } } }) {} continue; }
                const LibImage *it = &items[k];
                UiState st;
                Clay_ElementId cid = ui_idi(decor ? "lib-dec" : "lib-bg", k);
                card_begin(cid, &st, false);
                bool del = false;
                int w, h;
                ID3D11ShaderResourceView *srv = library_thumb(it->thumb, &w, &h);
                if (decor && srv) {
                    /* decorations: contain on a dark backdrop so transparency reads */
                    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_dp(62)) }, .padding = UI_PAD_ALL(4) },
                           .backgroundColor = ui_col(uw_hex(0x15171C, 1)), .cornerRadius = UI_RADIUS_ALL(6) }) {
                        f32 ar = (f32)w / UW_MAX(h, 1);
                        f32 bh = ui_dp(54), bw = UW_MIN(bh * ar, ui_dp(100));
                        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0) }, .childAlignment = { CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER } } }) {
                            ui_image_cover(ui_idi("lib-dec-i", k), srv, w, h, (Clay_Sizing){ CLAY_SIZING_FIXED(bw), CLAY_SIZING_FIXED(bw / ar) }, 0);
                        }
                    }
                } else {
                    preview_box(ui_fmt("lib-bg-p-%d", k), srv, w, h, 62, g_theme.panel3);
                }
                CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .padding = UI_PAD(3, 3, 0, 0), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } }, .clip = { .horizontal = true } }) {
                    ui_text(it->name, FONT_REGULAR, UI_FS_SMALL, g_theme.text2);
                    if (it->user) { ui_spacer(); del = user_mark(ui_fmt("bg-%d", k), Clay_PointerOver(cid), LIB_BACKGROUNDS, it->id, it->name); }
                }
                card_end();
                ui_tooltip_for(cid, decor ? ui_fmt("%s · %s\n点击添加到%s", it->name, it->category, project_wall_name(target()))
                                          : ui_fmt("%s · %s\n点击设为%s背景", it->name, it->category, project_wall_name(target())));
                if (st.clicked && !del && editor_region_guard(target())) {
                    UwWallId w2 = target();
                    if (decor) library_add_decor(k, w2);
                    else if (w2 == UW_WALL_CENTER) ui_toast(UI_TOAST_INFO, "中墙播放视频；请把背景应用到左右墙或中墙两侧区域");
                    else library_apply_background(k, w2);
                }
            }
        }
    }
}

static void grid_effects(void) {
    const Library *lib = library_get();
    int n = (int)uw_vec_len(lib->effects);
    for (int i = 0; i < n; i += 2) {
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(6) } }) {
            for (int k = i; k < i + 2; k++) {
                if (k >= n) { CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT } } }) {} continue; }
                const LibEffect *e = &lib->effects[k];
                UiState st;
                Clay_ElementId cid = ui_idi("lib-fx", k);
                card_begin(cid, &st, false);
                bool del = false;
                int w, h;
                ID3D11ShaderResourceView *srv = library_effect_preview(k, st.hover_t > 0.05f, &w, &h);
                preview_box(ui_fmt("lib-fx-p-%d", k), srv, w, h, 62, e->colors[3]);
                CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .padding = UI_PAD(3, 3, 0, 0), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } }, .clip = { .horizontal = true } }) {
                    ui_text(e->name, FONT_REGULAR, UI_FS_SMALL, g_theme.text2);
                    if (e->user) { ui_spacer(); del = user_mark(ui_fmt("fx-%d", k), Clay_PointerOver(cid), LIB_EFFECTS, e->id, e->name); }
                }
                card_end();
                UwWallId w2 = target();
                if (del || ((st.clicked || st.right_clicked) && !editor_region_guard(w2))) st.clicked = st.right_clicked = false;
                if (st.clicked) {
                    if (w2 == UW_WALL_CENTER) library_apply_effect(k, w2, true);
                    else library_apply_effect(k, w2, false);
                }
                if (st.right_clicked) library_apply_effect(k, w2, true);
            }
        }
    }
}

static void list_motions(void) {
    const Library *lib = library_get();
    UwWallId w;
    UwLayer *l = editor_sel_layer(&w);
    for (int i = 0; i < (int)uw_vec_len(lib->motions); i++) {
        const LibMotion *m = &lib->motions[i];
        Clay_ElementId rid = ui_idi("lib-mo", i);
        UiState st = ui_interact(rid, true);
        bool del = false;
        CLAY({ .id = rid, .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .padding = UI_PAD(10, 8, 7, 7), .childGap = (uint16_t)ui_dp(10),
                                      .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
               .backgroundColor = ui_col(ui_mix(g_theme.panel2, g_theme.panel3, st.hover_t)), .cornerRadius = UI_RADIUS_ALL(8) }) {
            ui_icon(ICON_WAND_SPARKLES, 14, l ? g_theme.accent : g_theme.text3);
            CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(1) }, .clip = { .horizontal = true } }) {
                ui_text(m->name, FONT_MEDIUM, UI_FS_LABEL, l ? g_theme.text : g_theme.text3);
                ui_text(m->desc, FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
            }
            if (m->user) del = user_mark(ui_fmt("mo-%d", i), Clay_PointerOver(rid), LIB_MOTIONS, m->id, m->name);
        }
        if (st.clicked && !del && l && editor_region_guard(w)) { library_apply_motion(i, l); ui_toast(UI_TOAST_SUCCESS, "已应用「%s」", m->name); }
    }
}

static void list_textstyles(void) {
    const Library *lib = library_get();
    UwWallId w;
    UwLayer *l = editor_sel_layer(&w);
    bool text_sel = l && l->type == UW_LAYER_TEXT;
    for (int i = 0; i < (int)uw_vec_len(lib->styles); i++) {
        const LibTextStyle *s = &lib->styles[i];
        UiState st;
        Clay_ElementId cid = ui_idi("lib-ts", i);
        card_begin(cid, &st, false);
        bool del = false;
        int pw, ph;
        ID3D11ShaderResourceView *srv = library_textstyle_preview(i, &pw, &ph);
        preview_box(ui_fmt("lib-ts-p-%d", i), srv, pw, ph, 58, g_theme.panel3);
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .padding = UI_PAD(4, 4, 0, 0), .childGap = (uint16_t)ui_dp(6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } }, .clip = { .horizontal = true } }) {
            ui_text(s->name, FONT_MEDIUM, UI_FS_SMALL, g_theme.text2);
            ui_spacer();
            if (s->user) del = user_mark(ui_fmt("ts-%d", i), Clay_PointerOver(cid), LIB_TEXTSTYLES, s->id, s->name);
            else ui_text(s->category, FONT_REGULAR, UI_FS_SMALL, g_theme.text3);
        }
        card_end();
        if (st.clicked && !del && editor_region_guard(text_sel ? w : target())) {
            UwLayer *nl = library_apply_textstyle(i, text_sel ? l : NULL, text_sel ? w : target());
            if (nl && !text_sel) editor_select(SEL_LAYER, target(), nl->id);
        }
    }
}

/* Fixed part of the "预设" tab (does not scroll): categories, target region and the hint for the category. */
void library_panel_header(void) {
    static const char *cats[] = { "模板", "背景", "特效", "动效", "艺术字", "装饰" };
    static const char *icons[] = { ICON_LAYOUT_TEMPLATE, ICON_IMAGES, ICON_SPARKLES, ICON_WAND_SPARKLES, ICON_TYPE_OUTLINE, ICON_SHAPES };
    for (int row = 0; row < 2; row++) {
        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(4) } }) {
            for (int k = row * 3; k < row * 3 + 3; k++) {
                Clay_ElementId id = ui_idi("lib-cat", k);
                UiState st = ui_interact(id, true);
                if (st.clicked) g_cat = k;
                bool sel = g_cat == k;
                CLAY({ .id = id, .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_dp(28)) }, .childGap = (uint16_t)ui_dp(4),
                                             .childAlignment = { CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER } },
                       .backgroundColor = ui_col(sel ? g_theme.accent_soft : ui_mix(g_theme.panel2, g_theme.panel3, st.hover_t)), .cornerRadius = UI_RADIUS_ALL(7) }) {
                    ui_icon(icons[k], 12, sel ? (g_theme.dark ? g_theme.accent_hover : g_theme.accent) : g_theme.text3);
                    ui_text(cats[k], sel ? FONT_SEMIBOLD : FONT_REGULAR, UI_FS_SMALL, sel ? g_theme.text : g_theme.text2);
                }
            }
        }
    }
    if (g_cat != LIB_TEMPLATES && g_cat != LIB_MOTIONS) region_picker();
    UwWallId w;
    UwLayer *l = editor_sel_layer(&w);
    switch (g_cat) {
    case LIB_TEMPLATES:
        tpl_scope_picker("lib-tpl-scope");
        if (ui_button_sized("lib-aitpl", ICON_SPARKLES, "AI 按主视频定制模板", UI_BTN_ACCENT_SOFT, -1, 30)) ai_panel_custom_template(NULL, NULL, 1);
        if (ui_button_sized("lib-savetpl", ICON_SAVE, "把当前设计存为模板", UI_BTN_SECONDARY, -1, 28)) ui_modal_open("tpl-save");
        help_caption("点击即可套用，Ctrl+Z 撤销。换模板时你改过的文字和图片会保留；设为“自定义”或“锁定”的区域不会被改动。");
        break;
    case LIB_EFFECTS: help_caption("点击设为背景；右键叠加为图层（不替换背景）。"); break;
    case LIB_MOTIONS: caption(l ? ui_fmt("应用到图层「%s」", l->name ? l->name : "") : "先选中一个图层，再点击动效"); break;
    case LIB_TEXTSTYLES:
        caption(l && l->type == UW_LAYER_TEXT ? "点击替换选中文字的样式" : ui_fmt("点击在%s添加艺术字", project_wall_name(target())));
        break;
    default: break;
    }
}

int library_panel_category(void) { return g_cat; }

/* Scrolling part of the "预设" tab: the items of the current category. */
void library_panel(void) {
    const Library *lib = library_get();
    switch (g_cat) {
    case LIB_TEMPLATES: list_templates(); break;
    case LIB_BACKGROUNDS: grid_images(lib->backgrounds, (int)uw_vec_len(lib->backgrounds), false); break;
    case LIB_EFFECTS: grid_effects(); break;
    case LIB_MOTIONS: list_motions(); break;
    case LIB_TEXTSTYLES: list_textstyles(); break;
    default: grid_images(lib->decor, (int)uw_vec_len(lib->decor), true); break;
    }
}

/* ---- template gallery (modal) ------------------------------------------------------------------------------------ */
void library_dialogs(void) {
    if (ui_modal_begin("lib-del", "删除预设", 420)) {
        ui_paragraph("lib-del-t", ui_fmt("要删除你保存的预设「%s」吗？这个操作不能撤销；已经用在项目里的内容不受影响。", g_del.name), FONT_REGULAR, UI_FS_BODY, g_theme.text2, 1.45f);
        ui_modal_footer();
        ui_spacer();
        if (ui_button("lib-del-no", ICON_X, "取消", UI_BTN_GHOST)) ui_modal_close();
        if (ui_button("lib-del-yes", ICON_TRASH_2, "删除", UI_BTN_DANGER)) {
            bool ok = library_user_delete((LibCat)g_del.cat, g_del.key);
            ui_toast(ok ? UI_TOAST_SUCCESS : UI_TOAST_ERROR, ok ? "已删除「%s」" : "删除失败", g_del.name);
            ui_modal_close();
        }
        ui_modal_end();
    }
    if (ui_modal_begin("tpl-gallery", "模板库", 1060)) {
        const Library *lib = library_get();
        /* category chips */
        const char *cats[24];
        int nc = 0;
        cats[nc++] = "全部";
        for (int i = 0; i < lib->ntemplates && nc < 24; i++) {
            bool seen = false;
            for (int k = 1; k < nc; k++) if (!strcmp(cats[k], lib->templates[i].category)) seen = true;
            if (!seen) cats[nc++] = lib->templates[i].category;
        }
        if (g_gallery_cat >= nc) g_gallery_cat = 0;
        /* content width of the dialog (last frame) - the chips wrap and the grid picks its column count from it */
        UwRect body = ui_rect_of(ui_id("tpl-gallery##body"));
        f32 cw = body.w > 0 ? body.w : ui_dp(1016);
        /* category chips, wrapped onto as many rows as needed (fixed above the scrolling grid) */
        int chip_rows = 0;
        for (int k = 0; k < nc;) {
            chip_rows++;
            CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
                f32 x = 0;
                for (; k < nc; k++) {
                    f32 chip = font_measure(FONT_SEMIBOLD, (int)ui_dp(UI_FS_SMALL), cats[k], (int)strlen(cats[k]), 0) + ui_dp(24);
                    if (x > 0 && x + chip > cw) break;
                    x += chip + ui_dp(6);
                    Clay_ElementId id = ui_idi("gal-cat", k);
                    UiState st = ui_interact(id, true);
                    if (st.clicked) g_gallery_cat = k;
                    bool sel = g_gallery_cat == k;
                    CLAY({ .id = id, .layout = { .sizing = { UI_FIT, CLAY_SIZING_FIXED(ui_dp(28)) }, .padding = UI_PAD(12, 12, 0, 0), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
                           .backgroundColor = ui_col(sel ? g_theme.accent_soft : ui_mix(g_theme.panel2, g_theme.panel3, st.hover_t)), .cornerRadius = UI_RADIUS_ALL(14) }) {
                        ui_text(cats[k], sel ? FONT_SEMIBOLD : FONT_REGULAR, UI_FS_SMALL, sel ? g_theme.text : g_theme.text2);
                    }
                }
            }
        }
        int cols = cw >= ui_dp(3 * 290 + 20) ? 3 : cw >= ui_dp(2 * 270 + 10) ? 2 : 1;
        f32 reserved = chip_rows * ui_dp(28 + 14) + ui_dp(40 + 14) + ui_dp(36 + 14);   /* chips, caption, footer */
        CLAY({ .id = CLAY_IDI("gal-body", g_gallery_cat), .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_modal_fit_h(ui_dp(560), reserved - ui_dp(28 + 14))) }, .layoutDirection = CLAY_TOP_TO_BOTTOM,
                                                      .childGap = (uint16_t)ui_dp(10), .padding = UI_PAD(0, 6, 2, 6) },
               .clip = { .vertical = true, .childOffset = Clay_GetScrollOffset() } }) {
            if (g_gallery_cat == 0) {
                /* a template made for this very video: the assistant watches the main video and designs around it */
                static char brand[96], style[96];
                static int nvar;
                static const char *counts[] = { "1 个方案", "3 个方案" };
                CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .padding = UI_PAD(14, 14, 12, 12), .childGap = (uint16_t)ui_dp(12),
                                   .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } },
                       .backgroundColor = ui_col(g_theme.accent_soft), .cornerRadius = UI_RADIUS_ALL(12),
                       .border = { ui_cola(g_theme.accent, 0.45f), { 1, 1, 1, 1, 0 } } }) {
                    ui_icon(ICON_SPARKLES, 22, g_theme.dark ? g_theme.accent_hover : g_theme.accent);
                    CLAY({ .layout = { .layoutDirection = CLAY_TOP_TO_BOTTOM, .childGap = (uint16_t)ui_dp(2) } }) {
                        CLAY({ .layout = { .childGap = (uint16_t)ui_dp(6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
                            ui_text("为当前主视频定制模板", FONT_SEMIBOLD, UI_FS_TITLE, g_theme.text);
                            ui_help("gal-ai-help", "AI 助手会看懂中墙的主视频（画面、文字、讲话、配色、节奏），再为左右墙和中墙两侧区域设计一套专属模板并保存到「我的模板」。\n"
                                                   "大约需要 1~3 分钟，过程中可以随时取消，每一步都能撤销。\n"
                                                   "隐私：从视频里挑出的十几张画面和讲话的文字稿会发送给你设置的 AI 供应商；声音识别和画面文字识别都在本机完成。");
                        }
                        ui_text(uw_vec_len(E->proj->clips) ? "AI 看视频，按它的内容和配色来设计" : "先把主视频加入播放列表", FONT_REGULAR, UI_FS_SMALL, g_theme.text2);
                    }
                    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT } } }) { ui_text_input("gal-ai-brand", brand, sizeof brand, "单位 / 品牌名称（可不填）"); }
                    CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT } } }) { ui_text_input("gal-ai-style", style, sizeof style, "风格偏好，如：沉稳大气（可不填）"); }
                    CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(170)), UI_FIT } } }) { ui_segmented("gal-ai-n", &nvar, counts, NULL, 2); }
                    if (ui_button_sized("gal-ai-go", ICON_WAND_SPARKLES, "开始定制", UI_BTN_PRIMARY, 0, 32)) {
                        ai_panel_custom_template(brand, style, nvar ? 3 : 1);
                        if (uw_vec_len(E->proj->clips)) ui_modal_close();
                    }
                }
            }
            int shown[128], ns = 0;
            for (int i = 0; i < lib->ntemplates; i++)
                if (g_gallery_cat == 0 || !strcmp(lib->templates[i].category, cats[g_gallery_cat])) shown[ns++] = i;
            for (int r = 0; r < ns; r += cols) {
                CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(10) } }) {
                    for (int c = r; c < r + cols; c++) {
                        if (c >= ns) { CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT } } }) {} continue; }
                        int i = shown[c];
                        const UwTemplateInfo *t = &lib->templates[i];
                        UiState st;
                        card_begin(ui_idi("gal-card", i), &st, false);
                        int w, h;
                        ID3D11ShaderResourceView *srv = library_template_preview(i, &w, &h);
                        preview_box(ui_fmt("gal-p-%d", i), srv, w, h, 92, g_theme.panel3);
                        CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .layoutDirection = CLAY_TOP_TO_BOTTOM, .padding = UI_PAD(6, 6, 2, 2), .childGap = (uint16_t)ui_dp(3) } }) {
                            CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
                                ui_text(t->name, FONT_SEMIBOLD, UI_FS_BODY, g_theme.text);
                                ui_spacer();
                                if (t->user) ui_badge("我的", g_theme.accent_soft, g_theme.dark ? g_theme.accent_hover : g_theme.accent);
                                else ui_badge(t->category, g_theme.panel3, g_theme.text3);
                            }
                            CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(ui_dp(36)) } }, .clip = { .vertical = true } }) {
                                ui_paragraph(ui_fmt("gal-d-%d", i), t->desc[0] ? t->desc : "自定义模板", FONT_REGULAR, UI_FS_SMALL, g_theme.text3, 1.4f);
                            }
                            CLAY({ .layout = { .sizing = { CLAY_SIZING_GROW(0), UI_FIT }, .childGap = (uint16_t)ui_dp(6), .childAlignment = { .y = CLAY_ALIGN_Y_CENTER } } }) {
                                for (int k = 0; k < t->npalette; k++) {
                                    UwColor col;
                                    refl_color_from_hex(t->palette[k], &col);
                                    CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(12)), CLAY_SIZING_FIXED(ui_dp(12)) } }, .backgroundColor = ui_col(col), .cornerRadius = UI_RADIUS_ALL(6) }) {}
                                }
                                ui_spacer();
                                if (t->user && ui_icon_button(ui_fmt("gal-del-%d", i), ICON_TRASH_2, "删除这个模板", false)) {
                                    template_delete(t->path);
                                    library_reload_templates();
                                }
                                if (ui_button_sized(ui_fmt("gal-use-%d", i), ICON_CHECK, "套用", UI_BTN_PRIMARY, 0, 26) &&
                                    library_apply_template_ui(i, k_tpl_mask[g_tpl_scope]))
                                    ui_modal_close();
                            }
                        }
                        card_end();
                    }
                }
            }
        }
        help_caption("模板只替换左右墙、中墙两侧区域（以及模板包含的中墙叠加层）的背景和图层，不影响播放列表。所有模板按「设置 › 场地配置」中的尺寸自动适配。");
        /* fixed at the bottom */
        ui_modal_footer();
        CLAY({ .layout = { .sizing = { CLAY_SIZING_FIXED(ui_dp(230)), UI_FIT } } }) { tpl_scope_picker("gal-tpl-scope"); }
        if (ui_button("gal-import", ICON_FILE_DOWN, "导入…", UI_BTN_GHOST)) {
            char **ps = uw_dialog_open(E->win ? uw_window_hwnd(E->win) : NULL, "导入模板", UW_FILES_TEMPLATE, true);
            if (ps) {
                int ok = 0;
                for (size_t i = 0; i < uw_vec_len(ps); i++) ok += template_import(ps[i], NULL, 0);
                uw_free_paths(ps);
                library_reload_templates();
                ui_toast(ok ? UI_TOAST_SUCCESS : UI_TOAST_ERROR, ok ? "已导入 %d 个模板" : "不是有效的模板文件", ok);
            }
        }
        if (ui_button("gal-folder", ICON_FOLDER_OPEN, "我的模板文件夹", UI_BTN_GHOST)) {
            char *d = template_user_dir();
            wchar_t *w = uw_utf8_to_wide(d);
            uw_shell_open(w, NULL);
            uw_free(w);
            uw_free(d);
        }
        ui_spacer();
        if (ui_button("gal-save", ICON_SAVE, "保存当前为模板", UI_BTN_SECONDARY)) ui_modal_open("tpl-save");
        ui_modal_end();
    }
    if (ui_modal_begin("tpl-save", "保存为模板", 520)) {
        ui_help("tpl-save-hint", "把当前左右墙、中墙两侧区域与中墙叠加层的背景和图层保存为模板。图片会一并打包进模板文件，换电脑后也能使用；视频背景只记录文件位置。");
        ui_prop_begin("模板名称");
        ui_text_input("tpl-name", g_tpl_name, sizeof g_tpl_name, "例如：公司标准迎宾");
        ui_prop_end();
        ui_prop_begin("分类");
        ui_text_input("tpl-cat", g_tpl_cat, sizeof g_tpl_cat, "我的模板");
        ui_prop_end();
        ui_prop_begin("说明");
        ui_text_input("tpl-desc", g_tpl_desc, sizeof g_tpl_desc, "可选");
        ui_prop_end();
        ui_modal_footer(); {
            ui_spacer();
            if (ui_button("tpl-cancel", NULL, "取消", UI_BTN_SECONDARY)) ui_modal_close();
            if (ui_button("tpl-ok", ICON_SAVE, "保存", g_tpl_name[0] ? UI_BTN_PRIMARY : UI_BTN_SECONDARY) && g_tpl_name[0]) {
                char err[256];
                if (!library_ui_template_form_submit(err, sizeof err)) ui_toast(UI_TOAST_ERROR, "保存失败：%s", err);
            }
        }
        ui_modal_end();
    }
}

void library_ui_set_category(int c) { g_cat = UW_CLAMP(c, 0, LIB_CAT_COUNT - 1); }
int  library_ui_target(void) { return g_target; }
void library_ui_set_target(int region) { g_target = region < 0 || region >= UW_REGION_COUNT ? -1 : region; }

/* "保存为模板" form - the AI can fill it in for the user (and press save when asked) */
void library_ui_template_form(const char *name, const char *category, const char *desc) {
    if (name) snprintf(g_tpl_name, sizeof g_tpl_name, "%s", name);
    if (category) snprintf(g_tpl_cat, sizeof g_tpl_cat, "%s", category);
    if (desc) snprintf(g_tpl_desc, sizeof g_tpl_desc, "%s", desc);
}

void library_ui_template_form_get(const char **name, const char **category, const char **desc) {
    *name = g_tpl_name;
    *category = g_tpl_cat;
    *desc = g_tpl_desc;
}

bool library_ui_template_form_submit(char *err, size_t errn) {
    if (!g_tpl_name[0]) { snprintf(err, errn, "模板名称为空"); return false; }
    char path[260];
    if (!template_save_from_project(E->proj, g_tpl_name, g_tpl_cat, g_tpl_desc, path, sizeof path, err, errn)) return false;
    ui_toast(UI_TOAST_SUCCESS, "已保存模板「%s」", g_tpl_name);
    library_reload_templates();
    g_tpl_name[0] = 0;
    g_tpl_desc[0] = 0;
    if (ui_modal_is_open("tpl-save")) ui_modal_close();
    return true;
}

void library_open_gallery(void) { library_reload_templates(); ui_modal_open("tpl-gallery"); }
