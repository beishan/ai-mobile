#include "app/reader_library_path.h"
#include "app/epub_reader.h"
#include "app/notes.h"
#include "app/reading_position.h"
#include "ui/page_internal.h"
#include "app/reader_metrics.h"
#include "platform/epd_frame.h"
#include "app/reader_library.h"

#include <stdio.h>
#include <string.h>

static unsigned char marks[4096/8],formatted_marks[8192/8];
static const char *reader_formatted_text(const char *source, int indent_enabled, int gap, int epub) {
    static char formatted[8192];
    const char *original=source;
    memset(formatted_marks,0,sizeof(formatted_marks));
    size_t out = 0;
    int paragraph_start = indent_enabled;
    if (source == NULL) return "";
    while (*source != '\0' && out + 8 < sizeof(formatted)) {
        if (epub && epub_heading_depth((unsigned char)*source)) { source++; continue; }
        if (paragraph_start && *source != '\n' && *source != '\r') {
            const char indent[] = "　　";
            memcpy(formatted + out, indent, sizeof(indent) - 1);
            out += sizeof(indent) - 1;
            paragraph_start = 0;
        }
        if (*source == '\r') {
            source++;
            continue;
        }
        size_t pos=(size_t)(source-original);
        if (pos<sizeof(marks)*8 && (marks[pos/8]&(1u<<(pos%8))))
            formatted_marks[out/8]|=1u<<(out%8);
        formatted[out++] = *source;
        if (*source == '\n') {
            if (gap) formatted[out++] = '\n';
            paragraph_start = indent_enabled;
        }
        source++;
    }
    formatted[out] = '\0';
    return formatted;
}

static void reader_settings_doc_icon(gfx_framebuffer_t *fb, int x, int y) {
    gfx_draw_rect(fb, x, y, 16, 20, GFX_BLACK);
    ui_draw_line(fb, x + 11, y, x + 16, y + 5, 1, GFX_BLACK);
    gfx_fill_rect(fb, x + 12, y + 5, 4, 1, GFX_BLACK);
    gfx_fill_rect(fb, x + 4, y + 8, 8, 1, GFX_BLACK);
    gfx_fill_rect(fb, x + 4, y + 12, 8, 1, GFX_BLACK);
    gfx_fill_rect(fb, x + 4, y + 16, 6, 1, GFX_BLACK);
}

static void reader_settings_divider(gfx_framebuffer_t *fb, int y) {
    gfx_fill_rect(fb, 23, y, 434, 1, GFX_BLACK);
}

static void reader_settings_selection(gfx_framebuffer_t *fb, const app_state_t *app, int index, int y, int h) {
    if (app->reader_settings_selection == index) {
        int thickness = app->reader_settings_editing ? 3 : 1;
        gfx_draw_rounded_rect_thick(fb, 27, y + 5, 426, h - 10, 3, thickness, GFX_BLACK);
    }
}

static void reader_settings_slider(gfx_framebuffer_t *fb, int x, int y, int w, int steps, int value) {
    int knob_x;
    if (steps < 2) {
        steps = 2;
    }
    if (value < 0) {
        value = 0;
    }
    if (value >= steps) {
        value = steps - 1;
    }
    knob_x = x + value * w / (steps - 1);
    gfx_fill_rect(fb, x, y, w, 2, GFX_BLACK);
    for (int i = 0; i < steps; i++) {
        int tick_x = x + i * w / (steps - 1);
        gfx_fill_rect(fb, tick_x, y + 10, 1, 5, GFX_BLACK);
    }
    ui_fill_circle(fb, knob_x, y + 1, 7, GFX_BLACK);
}

static void reader_settings_segment(gfx_framebuffer_t *fb, int x, int y, int w, int h,
                                    const char **labels, int count, int selected) {
    int seg_w = w / count;
    gfx_draw_rounded_rect_thick(fb, x, y, w, h, 4, 1, GFX_BLACK);
    for (int i = 0; i < count; i++) {
        int seg_x = x + i * seg_w;
        gfx_color_t color = GFX_BLACK;
        if (i > 0) {
            gfx_fill_rect(fb, seg_x, y, 1, h, GFX_BLACK);
        }
        if (i == selected) {
            gfx_fill_rect(fb, seg_x + 1, y + 1, seg_w - 1, h - 2, GFX_BLACK);
            color = GFX_WHITE;
        }
        font_draw_text_aligned_builtin(18, fb, seg_x, y + 6, seg_w, labels[i], FONT_ALIGN_CENTER, color);
    }
}

static void reader_settings_toggle(gfx_framebuffer_t *fb, int x, int y, int enabled) {
    if (enabled) {
        gfx_fill_rounded_rect(fb, x, y, 50, 24, 12, GFX_BLACK);
        ui_fill_circle(fb, x + 38, y + 12, 10, GFX_WHITE);
    } else {
        gfx_draw_rounded_rect_thick(fb, x, y, 50, 24, 12, 1, GFX_BLACK);
        ui_fill_circle(fb, x + 12, y + 12, 8, GFX_WHITE);
        ui_draw_circle(fb, x + 12, y + 12, 8, 1, GFX_BLACK);
    }
}

static void reader_settings_margin_preview(gfx_framebuffer_t *fb, int x, int y, int selected, const char *label) {
    int card_w = 64;
    int card_h = 86;
    int page_x = x + 12;
    int page_y = y + 8;
    int page_w = 38;
    int page_h = 54;
    if (selected) {
        gfx_draw_rounded_rect_thick(fb, x - 1, y - 5, card_w + 2, card_h + 10, 4, 1, GFX_BLACK);
    }
    gfx_draw_rect(fb, page_x, page_y, page_w, page_h, GFX_BLACK);
    for (int i = 0; i < 6; i++) {
        int line_w = 22 - (i % 2) * 5;
        gfx_fill_rect(fb, page_x + 8, page_y + 14 + i * 6, line_w, 1, GFX_BLACK);
    }
    font_draw_text_aligned_builtin(16, fb, x, y + 68, card_w, label, FONT_ALIGN_CENTER, GFX_BLACK);
}

void ui_page_reader_settings(gfx_framebuffer_t *fb, const app_state_t *app, const font_t *font) {
    const int panel_x = 23;
    const int panel_y = 90;
    const int panel_w = 434;
    const int panel_h = 626;
    const char *refresh_labels[] = {"清晰", "均衡", "快速"};
    const char *spacing_labels[] = {"紧凑", "标准", "宽松", "超宽"};
    const char *margin_labels[] = {"窄", "适中", "宽", "超宽"};
    int font_value = app->reader_settings_editing
                         && app->reader_settings_selection == 0
                         ? app->reader_pending_font_size_index
                         : app->font_size_index;
    int font_family_value = app->reader_settings_editing && app->reader_settings_selection == 1
                                ? app->reader_pending_font_index
                                : app->reader_font_index;
    int spacing_value = app->reader_settings_editing && app->reader_settings_selection == 2
                            ? app->reader_pending_line_spacing_index
                            : app->line_spacing_index;
    int margin = app->reader_settings_editing && app->reader_settings_selection == 3
                     ? app->reader_pending_margin_index
                     : app->reader_margin_index;
    int indent_enabled = app->reader_settings_editing && app->reader_settings_selection == 4
                             ? app->reader_pending_indent_enabled
                             : app->reader_indent_enabled;
    int bold_enabled = app->reader_settings_editing && app->reader_settings_selection == 5
                           ? app->reader_pending_bold_enabled
                           : app->reader_bold_enabled;
    int page_turn_mode = app->reader_settings_editing && app->reader_settings_selection == 6
                             ? app->reader_pending_page_turn_mode
                             : app->reader_page_turn_mode;
    int refresh_mode = app->reader_settings_editing && app->reader_settings_selection == 7
                           ? app->reader_pending_refresh_mode
                           : app->reader_refresh_mode;
    char reader_font_name[40];
    (void)font;
    if (font_value < 0 || font_value > 4) {
        font_value = 2;
    }
    if (spacing_value < 0 || spacing_value > 3) {
        spacing_value = 2;
    }
    if (margin < 0 || margin > 3) {
        margin = 1;
    }
    ui_copy_short_text(reader_font_name, sizeof(reader_font_name),
                    font_manager_family_name(font_family_value), 36);

    ui_draw_status_bar(fb, app, font);
    font_draw_text_aligned_builtin(28, fb, 0, 50, GFX_WIDTH, "阅读设置", FONT_ALIGN_CENTER, GFX_BLACK);

    gfx_draw_rounded_rect_thick(fb, panel_x, panel_y, panel_w, panel_h, 5, 1, GFX_BLACK);
    reader_settings_doc_icon(fb, 40, 105);
    font_draw_text_builtin(20, fb, 66, 105, "排版设置", GFX_BLACK);
    reader_settings_divider(fb, 136);

    reader_settings_selection(fb, app, 0, 136, 66);
    font_draw_text_builtin(20, fb, 40, 164, "字号", GFX_BLACK);
    font_draw_text_builtin(20, fb, 132, 162, "A-", GFX_BLACK);
    reader_settings_slider(fb, 162, 172, 216, 5, font_value);
    font_draw_text_builtin(20, fb, 390, 162, "A+", GFX_BLACK);
    {
        char size_text[8];
        int size_text_w;
        snprintf(size_text, sizeof(size_text), "%d", reader_font_size(font_value));
        size_text_w = font_measure_text_builtin(20, size_text);
        font_draw_text_builtin(20, fb, 444 - size_text_w, 162, size_text, GFX_BLACK);
    }
    reader_settings_divider(fb, 202);

    reader_settings_selection(fb, app, 1, 202, 66);
    font_draw_text_builtin(20, fb, 40, 231, "字体", GFX_BLACK);
    gfx_draw_rounded_rect_thick(fb, 132, 222, 312, 30, 4, 1, GFX_BLACK);
    font_draw_text_aligned_builtin(16, fb, 142, 229, 292,
                                   reader_font_name,
                                   FONT_ALIGN_CENTER, GFX_BLACK);
    reader_settings_divider(fb, 268);

    reader_settings_selection(fb, app, 2, 268, 70);
    font_draw_text_builtin(20, fb, 40, 296, "行距", GFX_BLACK);
    reader_settings_segment(fb, 132, 292, 312, 30,
                            spacing_labels, 4, spacing_value);
    reader_settings_divider(fb, 338);

    reader_settings_selection(fb, app, 3, 338, 124);
    font_draw_text_builtin(20, fb, 40, 389, "页边距", GFX_BLACK);
    for (int i = 0; i < 4; i++) {
        reader_settings_margin_preview(fb, 132 + i * 78, 360, margin == i, margin_labels[i]);
    }
    reader_settings_divider(fb, 462);

    reader_settings_selection(fb, app, 4, 462, 68);
    font_draw_text_builtin(20, fb, 40, 482, "段首缩进", GFX_BLACK);
    font_draw_text_builtin(14, fb, 40, 512, "每段首行自动缩进两个字符", GFX_BLACK);
    reader_settings_toggle(fb, 392, 490, indent_enabled);
    reader_settings_divider(fb, 530);

    reader_settings_selection(fb, app, 5, 530, 68);
    font_draw_text_builtin(20, fb, 40, 550, "加粗", GFX_BLACK);
    font_draw_text_builtin(14, fb, 40, 580, "启用后正文将以加粗字体显示", GFX_BLACK);
    reader_settings_toggle(fb, 392, 558, bold_enabled);
    reader_settings_divider(fb, 598);

    reader_settings_selection(fb, app, 6, 598, 58);
    font_draw_text_builtin(20, fb, 40, 619, "长按翻页", GFX_BLACK);
    font_draw_text_builtin(20, fb, 378, 619, page_turn_mode == 0 ? "单页" : page_turn_mode == 1 ? "五页" : "关闭", GFX_BLACK);
    ui_draw_arrow(fb, 432, 619);
    reader_settings_divider(fb, 656);

    reader_settings_selection(fb, app, 7, 656, 60);
    font_draw_text_builtin(20, fb, 40, 680, "刷新模式", GFX_BLACK);
    reader_settings_segment(fb, 216, 672, 228, 30, refresh_labels, 3, refresh_mode);

    if (app->reader_settings_selection == 8) {
        gfx_draw_rect(fb, 30, 738, 420, 50, GFX_BLACK);
    }
    gfx_draw_rounded_rect_thick(fb, 32, 744, 416, 40, 4, 1, GFX_BLACK);
    ui_draw_arc(fb, 168, 764, 10, 1, 0, 1, 1);
    ui_draw_line(fb, 159, 760, 164, 755, 2, GFX_BLACK);
    ui_draw_line(fb, 159, 760, 153, 758, 2, GFX_BLACK);
    font_draw_text_aligned_builtin(20, fb, 190, 755, 130,
                                   "恢复默认", FONT_ALIGN_CENTER, GFX_BLACK);
}

static void reader_catalog_draw_triangle(gfx_framebuffer_t *fb, int x, int y) {
    for (int row = 0; row < 14; row++) {
        int w = row + 1;
        gfx_fill_rect(fb, x, y - row / 2 + row, w, 1, GFX_BLACK);
    }
}

void ui_page_reader_catalog(gfx_framebuffer_t *fb, const app_state_t *app, const font_t *font) {
    const int row_height = 54;
    const int visible_rows = (GFX_HEIGHT - STATUS_BAR_HEIGHT) / row_height;
    int chapter_count = reader_library_chapter_count(app->current_book);
    int start = app->reader_catalog_selection >= visible_rows
                    ? app->reader_catalog_selection - visible_rows + 1
                    : 0;

    for (int row = 0; row < visible_rows && start + row < chapter_count; row++) {
        int i = start + row;
        int row_y = STATUS_BAR_HEIGHT + row * row_height;
        int page = reader_library_chapter_page(app->current_book, i) + 1;
        char page_text[16];
        if (app->reading.chapter == i)
            gfx_fill_rect(fb, 6, row_y + 12, 5, 30, GFX_BLACK);
        if (app->reader_catalog_selection == i) {
            gfx_draw_rounded_rect_thick(fb, 14, row_y + 4, 452, 46, 4, 1, GFX_BLACK);
            reader_catalog_draw_triangle(fb, 28, row_y + 21);
        } else if (i > 0) {
            gfx_fill_rect(fb, 22, row_y, 436, 1, GFX_BLACK);
        }
        snprintf(page_text, sizeof(page_text), "%d", page);
        font_draw_text_builtin(20, fb, app->reader_catalog_selection == i ? 48 : 40, row_y + 18,
                               reader_library_chapter_title(app->current_book, i), GFX_BLACK);
        font_draw_text_aligned_builtin(20, fb, 386, row_y + 18, 60, page_text, FONT_ALIGN_RIGHT, GFX_BLACK);
    }
    if (chapter_count > visible_rows) {
        char position[32];
        snprintf(position, sizeof(position), "%d / %d",
                 app->reader_catalog_selection + 1, chapter_count);
        font_draw_text_aligned_builtin(14, fb, 344, GFX_HEIGHT - 18, 112,
                                       position, FONT_ALIGN_RIGHT, GFX_BLACK);
    }
    ui_draw_status_bar(fb, app, font);
}

void ui_page_reader(gfx_framebuffer_t *fb, const app_state_t *app, const font_t *font) {
    reader_metrics_t metrics = reader_metrics(app);
    char chapter_progress[64];
    char percent_text[8];
    int total_pages = reader_library_page_count(app->current_book);
    int current_page = app->reader_page + 1;
    int percent = total_pages > 0 ? (int)((int64_t)current_page * 100 / total_pages) : 0;
    if (app->reader_resume_pending) {
        ui_draw_status_bar(fb, app, font);
        font_draw_text_aligned_builtin(20, fb, 20, 385, 440,
                                       app->reader_pagination_failed ? "分页失败，请重新打开" : "正在恢复阅读进度",
                                       FONT_ALIGN_CENTER, GFX_BLACK);
        return;
    }
    notes_marks(reader_library_book_id(app->current_book),reader_library_anchor(app->current_book,app->reader_page),
                marks,sizeof(marks)*8);
    const char *body_text = reader_formatted_text(
        reader_library_raw_page(app->current_book, app->reader_page),
        app->reader_indent_enabled, app->paragraph_gap,
        reader_path_has_epub_extension(reader_library_book_path(app->current_book)));
    (void)font;
    font_marks(body_text,formatted_marks);
    font_highlight(app->search_jump ? app->search.keyword : NULL);
    for (int offset = 0; offset <= (app->reader_bold_enabled != 0); ++offset) {
        font_draw_text_box_spaced_family(metrics.size, app->reader_font_index, fb,
                                         metrics.margin + offset, metrics.top,
                                         metrics.width, metrics.height, body_text,
                                         metrics.line_height, GFX_BLACK);
    }
    font_marks(NULL,NULL);
    font_highlight(NULL);
    epd_expand_reader_rows(fb, metrics.top, metrics.height);
    if (!app->hide_header) ui_draw_status_bar(fb, app, font);
    if (app->progress_bar)
        gfx_fill_rect(fb, 20, 766, 440 * percent / 100, 4, GFX_BLACK);
    if (!app->hide_footer || app->reader_pagination_failed || app->reader_page_turn_pending) {
        gfx_fill_rect(fb, 20, 770, 440, 1, GFX_BLACK);
        snprintf(percent_text, sizeof(percent_text), "%d", percent);
        font_draw_text_builtin(14, fb, 28, 782, percent_text, GFX_BLACK);
        font_draw_text_builtin(14, fb, 50, 782, "%", GFX_BLACK);

        snprintf(chapter_progress, sizeof(chapter_progress), "全书 %d / %d  |  全书还剩 %d 页",
                 current_page, total_pages, total_pages > current_page ? total_pages - current_page : 0);
        if (app->reader_pagination_failed) {
            font_draw_text_aligned_builtin(14, fb, 180, 782, 275, "分页失败，请重新打开",
                                           FONT_ALIGN_RIGHT, GFX_BLACK);
        } else if (app->reader_page_turn_pending) {
            snprintf(chapter_progress, sizeof(chapter_progress),
                     "下一页分页中  |  当前可读 %d 页", total_pages);
            font_draw_text_aligned_builtin(14, fb, 180, 782, 275,
                                           chapter_progress, FONT_ALIGN_RIGHT, GFX_BLACK);
        } else if (app->reader_background_pagination_active) {
            snprintf(chapter_progress, sizeof(chapter_progress), "后台分页 %d%%  |  当前可读 %d 页",
                     app->reader_background_pagination_progress, total_pages);
            font_draw_text_aligned_builtin(14, fb, 180, 782, 275,
                                           chapter_progress, FONT_ALIGN_RIGHT, GFX_BLACK);
        } else if (reader_library_is_truncated(app->current_book) && app->reader_page == total_pages - 1) {
            font_draw_text_aligned_builtin(12, fb, 170, 782, 285,
                                           "分页未完成", FONT_ALIGN_RIGHT, GFX_BLACK);
        } else {
            font_draw_text_aligned_builtin(14, fb, 250, 782, 205,
                                           chapter_progress, FONT_ALIGN_RIGHT, GFX_BLACK);
        }
    }
    if (app->jump_open) {
        const char *kind[] = {"百分比", "页码", "章节"};
        char line[80];
        gfx_fill_rect(fb, 40, 270, 400, 260, GFX_WHITE);
        gfx_draw_rounded_rect_thick(fb, 40, 270, 400, 260, 10, 2, GFX_BLACK);
        snprintf(line, sizeof(line), "%s   %d / %d", kind[app->jump_kind],
                 app->jump_value, app_jump_limit(app));
        font_draw_text_aligned_builtin(22, fb, 48, 304, 384, line, FONT_ALIGN_CENTER, GFX_BLACK);
        snprintf(line, sizeof(line), "上下调整   + / - %d", app->jump_digit);
        font_draw_text_aligned_builtin(18, fb, 48, 366, 384, line, FONT_ALIGN_CENTER, GFX_BLACK);
        font_draw_text_aligned_builtin(16, fb, 48, 425, 384, "长按换步长    电源键切换类型", FONT_ALIGN_CENTER, GFX_BLACK);
        font_draw_text_aligned_builtin(16, fb, 48, 470, 384, "HOME 跳转    BACK 返回", FONT_ALIGN_CENTER, GFX_BLACK);
    } else if (app->bookmark_list_open) {
        gfx_fill_rect(fb, 56, 178, 368, 444, GFX_WHITE);
        gfx_draw_rounded_rect_thick(fb, 56, 178, 368, 444, 10, 2, GFX_BLACK);
        font_draw_text_aligned_builtin(20, fb, 64, 198, 352, "我的书签", FONT_ALIGN_CENTER, GFX_BLACK);
        if (!app->reading.mark_count)
            font_draw_text_aligned_builtin(18, fb, 64, 375, 352, "暂无书签", FONT_ALIGN_CENTER, GFX_BLACK);
        for (int i = 0; i < app->reading.mark_count; i++) {
            char label[48];
            int page = reading_mark_page(app, i);
            int y = 242 + i * 40;
            if (page < 0) snprintf(label, sizeof(label), "%d   分页中", i + 1);
            else snprintf(label, sizeof(label), "%d   第 %d 页", i + 1, page + 1);
            int selected = app->bookmark_selection == i;
            if (selected) gfx_fill_rect(fb, 72, y - 5, 336, 32, GFX_BLACK);
            font_draw_text_aligned_builtin(18, fb, 72, y, 336, label, FONT_ALIGN_CENTER,
                                           selected ? GFX_WHITE : GFX_BLACK);
        }
        font_draw_text_aligned_builtin(14, fb, 64, 580, 352, "确认跳转   电源键移去书签   返回关闭",
                                       FONT_ALIGN_CENTER, GFX_BLACK);
    } else if (app->reader_menu_open) {
        const font_face_t *menu = font_get_face(FONT_SIZE_18);
        int has_bookmark = reading_current_mark(app) >= 0;
        const char *items[] = {
            "查看目录",
            has_bookmark ? "移去书签" : (app->bookmark_full ? "书签已满" : "添加书签"),
            "阅读设置",
            "我的书签",
            reader_library_book_layout_complete(app->current_book) ? "进度跳转" : "进度跳转  (分页中)",
            app->return_valid ? "返回上次位置" : "暂无跳转记录",
            "全屏刷新", "全文搜索", "阅读统计", "页面样式", "封面与插图",
            "添加摘录", "我的笔记", "导出笔记"
        };
        /* Centered menu overlay */
        int menu_w = 320;
        int item_count = (int)(sizeof(items) / sizeof(items[0]));
        int menu_h = item_count * 40 + 24;
        int menu_x = (GFX_WIDTH - menu_w) / 2;
        int menu_y = (GFX_HEIGHT - menu_h) / 2;
        gfx_fill_rect(fb, menu_x, menu_y, menu_w, menu_h, GFX_WHITE);
        gfx_draw_rounded_rect_thick(fb, menu_x, menu_y, menu_w, menu_h, 10, 2, GFX_BLACK);
        for (int i = 0; i < item_count; i++) {
            int y = menu_y + 20 + i * 40;
            gfx_color_t color = GFX_BLACK;
            if (app->reader_menu_selection == i) {
                gfx_fill_rect(fb, menu_x + 12, y - 4, menu_w - 24, 32, GFX_BLACK);
                color = GFX_WHITE;
            }
            font_draw_text_aligned(menu, fb, menu_x + 12, y, menu_w - 24, items[i], FONT_ALIGN_CENTER, color);
        }
    }
}

void ui_page_reader_font_picker(gfx_framebuffer_t *fb, const app_state_t *app,
                                      const font_t *font) {
    const int row_top = 126;
    const int row_height = 62;
    const int visible_rows = 9;
    int count = font_manager_family_count();
    int selection = app->reader_font_selection;
    int first;
    (void)font;
    if (count < 1) count = 1;
    if (selection < 0 || selection >= count) selection = 0;
    first = selection - visible_rows / 2;
    if (first < 0) first = 0;
    if (first > count - visible_rows) first = count - visible_rows;
    if (first < 0) first = 0;

    ui_draw_status_bar(fb, app, font);
    font_draw_text_aligned_builtin(28, fb, 20, 58, 440,
                                   "选择阅读字体", FONT_ALIGN_CENTER, GFX_BLACK);
    font_draw_text_aligned_builtin(14, fb, 20, 94, 440,
                                   "按 HOME 确认，退出阅读设置后应用",
                                   FONT_ALIGN_CENTER, GFX_BLACK);
    for (int row = 0; row < visible_rows && first + row < count; row++) {
        int index = first + row;
        int y = row_top + row * row_height;
        char name[64];
        char detail[24] = "";
        gfx_color_t color = GFX_BLACK;
        ui_copy_short_text(name, sizeof(name), font_manager_family_name(index), 48);
        if (index == app->reader_font_index) snprintf(detail, sizeof(detail), "当前");
        if (index == selection) {
            gfx_fill_rounded_rect(fb, 24, y, 432, row_height - 6, 8, GFX_BLACK);
            color = GFX_WHITE;
        } else {
            gfx_draw_rounded_rect_thick(fb, 24, y, 432, row_height - 6, 8, 1, GFX_BLACK);
        }
        font_draw_text_builtin(20, fb, 44, y + 17, name, color);
        font_draw_text_aligned_builtin(14, fb, 350, y + 20, 82,
                                       detail, FONT_ALIGN_RIGHT, color);
    }
    font_draw_text_aligned_builtin(14, fb, 20, 760, 440,
                                   "UP/DOWN 选择   HOME 确认   BACK 取消",
                                   FONT_ALIGN_CENTER, GFX_BLACK);
}
