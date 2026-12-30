#include "ui/page_internal.h"

#include <stdio.h>

/* ====== Settings Page Helper Functions ====== */

/* Draw a section group box with rounded corners */
static void draw_settings_group_box(gfx_framebuffer_t *fb, int x, int y, int w, int h, int radius) {
    gfx_draw_rounded_rect_thick(fb, x, y, w, h, radius, 1, GFX_BLACK);
}

static void settings_draw_value(gfx_framebuffer_t *fb, int x_right, int y, const char *value) {
    if (value != NULL && value[0] != '\0') {
        int value_w = font_measure_text_builtin(18, value);
        font_draw_text_builtin(18, fb, x_right - value_w, y, value, GFX_BLACK);
    }
}

static void settings_draw_item(gfx_framebuffer_t *fb, int y, int row_h, settings_icon_t icon,
                               const char *label, const char *value, int toggle_on) {
    const int icon_x = 42;
    const int label_x = 82;
    const int arrow_x = 435;
    int icon_y = y + (row_h - 34) / 2;
    int label_y = y + (row_h - 20) / 2;
    int value_y = y + (row_h - 18) / 2;

    ui_draw_settings_icon(fb, icon, icon_x, icon_y);
    font_draw_text_builtin(20, fb, label_x, label_y, label, GFX_BLACK);
    ui_draw_arrow(fb, arrow_x, y + (row_h - 18) / 2);

    if (toggle_on >= 0) {
        int toggle_x = 371;
        int toggle_y = y + (row_h - 24) / 2;
        if (toggle_on) {
            gfx_fill_rounded_rect(fb, toggle_x, toggle_y, 46, 24, 12, GFX_BLACK);
            ui_fill_circle(fb, toggle_x + 34, toggle_y + 12, 10, GFX_WHITE);
        } else {
            gfx_draw_rounded_rect_thick(fb, toggle_x, toggle_y, 46, 24, 12, 2, GFX_BLACK);
            ui_fill_circle(fb, toggle_x + 12, toggle_y + 12, 8, GFX_BLACK);
        }
    } else {
        settings_draw_value(fb, arrow_x - 18, value_y, value);
    }
}

static void settings_divider(gfx_framebuffer_t *fb, int y) {
    gfx_fill_rect(fb, 34, y, 412, 1, GFX_BLACK);
}

static void settings_draw_selection(gfx_framebuffer_t *fb, const app_state_t *app,
                                    int index, int y, int row_h) {
    if (app->settings_selection == index && y > 32 && y < GFX_HEIGHT - 32) {
        gfx_draw_rounded_rect_thick(fb, 30, y + 2, 420, row_h - 4, 7, 2, GFX_BLACK);
    }
}

static void settings_draw_dynamic_value(gfx_framebuffer_t *fb, int y, const char *value) {
    gfx_fill_rect(fb, 270, y + 5, 150, 46, GFX_WHITE);
    settings_draw_value(fb, 417, y + 19, value);
}

static void draw_section_header(gfx_framebuffer_t *fb, int x, int y, const char *text) {
    font_draw_text_builtin(20, fb, x, y, text, GFX_BLACK);
}

void ui_page_settings(gfx_framebuffer_t *fb, const app_state_t *app, const font_t *font) {
    const char *cities[] = {"北京市", "上海市", "杭州市"};
    int city = app->weather_city_index;
    const int title_y = 80;
    const int section_x = 32;
    const int group_x = 27;
    const int group_w = 428;
    const int row_h = 56;
    char system_font_name[40];
    if (city < 0 || city > 2) {
        city = 0;
    }
    ui_copy_short_text(system_font_name, sizeof(system_font_name),
                    font_manager_family_name(app->system_font_index), 30);

    font_draw_text_builtin(36, fb, 30, title_y, "系统设置", GFX_BLACK);

    if (app->settings_selection < APP_SETTINGS_ITEMS_PER_PAGE) {
        draw_section_header(fb, section_x, 150, "网络与连接");
        draw_settings_group_box(fb, group_x, 184, group_w, row_h * 2, 7);
        settings_draw_selection(fb, app, 0, 184, row_h);
        settings_draw_item(fb, 184, row_h, SETTINGS_ICON_WIFI, "Wi-Fi",
                           app->wifi_connected ? "已连接" : "未连接", -1);
        settings_divider(fb, 184 + row_h);
        settings_draw_selection(fb, app, 1, 184 + row_h, row_h);
        settings_draw_item(fb, 184 + row_h, row_h, SETTINGS_ICON_BLUETOOTH, "蓝牙", "已关闭", -1);

        draw_section_header(fb, section_x, 330, "系统与时间");
        draw_settings_group_box(fb, group_x, 364, group_w, row_h * 2, 7);
        settings_draw_selection(fb, app, 2, 364, row_h);
        settings_draw_item(fb, 364, row_h, SETTINGS_ICON_WEATHER, "天气城市", cities[city], -1);
        settings_divider(fb, 364 + row_h);
        settings_draw_selection(fb, app, 3, 364 + row_h, row_h);
        {
            char sync_text[32];
            char time_text[8];
            ui_format_time(time_text, sizeof(time_text));
            snprintf(sync_text, sizeof(sync_text), "已同步 %s", time_text);
            settings_draw_item(fb, 364 + row_h, row_h, SETTINGS_ICON_CLOCK, "时间同步", sync_text, -1);
        }

        draw_section_header(fb, section_x, 510, "电源与性能");
        draw_settings_group_box(fb, group_x, 544, group_w, row_h * 2, 7);
        settings_draw_selection(fb, app, 4, 544, row_h);
        settings_draw_item(fb, 544, row_h, SETTINGS_ICON_LEAF, "电池节能模式", "", app->power_saving_enabled ? 1 : 0);
        settings_divider(fb, 544 + row_h);
        settings_draw_selection(fb, app, 5, 544 + row_h, row_h);
        settings_draw_item(fb, 544 + row_h, row_h, SETTINGS_ICON_STORAGE, "存储空间", "已使用 12.6GB / 32GB", -1);

        settings_draw_dynamic_value(fb, 184,
                                    app->wifi_connected ? "Connected" : "Configure");
        settings_draw_dynamic_value(fb, 240,
                                    app->bluetooth_enabled ? "On" : "Off");
        settings_draw_dynamic_value(fb, 420,
                                    app->time_sync_requested ? "Starting..." : "Sync now");
        settings_draw_dynamic_value(fb, 600, "Open SD files");
    } else {
        const int page_offset = 540;

        draw_section_header(fb, section_x, 690 - page_offset, "内容与服务");
        draw_settings_group_box(fb, group_x, 724 - page_offset, group_w, row_h, 7);
        settings_draw_selection(fb, app, 6, 724 - page_offset, row_h);
        settings_draw_item(fb, 724 - page_offset, row_h, SETTINGS_ICON_DICT, "字典管理", "已安装 3 个字典", -1);

        draw_section_header(fb, section_x, 820 - page_offset, "关于与更新");
        draw_settings_group_box(fb, group_x, 854 - page_offset, group_w, row_h * 2, 7);
        settings_draw_selection(fb, app, 7, 854 - page_offset, row_h);
        settings_draw_item(fb, 854 - page_offset, row_h, SETTINGS_ICON_INFO, "关于设备", "型号 Reader X", -1);
        settings_divider(fb, 854 + row_h - page_offset);
        settings_draw_selection(fb, app, 8, 854 + row_h - page_offset, row_h);
        settings_draw_item(fb, 854 + row_h - page_offset, row_h, SETTINGS_ICON_UPDATE, "软件更新", "Web OTA", -1);

        draw_settings_group_box(fb, group_x, 966 - page_offset, group_w, row_h * 2, 7);
        settings_draw_selection(fb, app, 9, 966 - page_offset, row_h);
        settings_draw_item(fb, 966 - page_offset, row_h, SETTINGS_ICON_DICT,
                           "系统字体", system_font_name, -1);
        settings_divider(fb, 966 + row_h - page_offset);
        settings_draw_selection(fb, app, 10, 966 + row_h - page_offset, row_h);
        settings_draw_item(fb, 966 + row_h - page_offset, row_h, SETTINGS_ICON_STORAGE,
                           "书架布局", app->bookshelf_layout == 0 ? "网格" : "列表", -1);

        settings_draw_dynamic_value(fb, 724 - page_offset,
                                    app->dictionary_enabled ? "Enabled" : "Disabled");
        settings_draw_dynamic_value(fb, 910 - page_offset,
                                    app->ota_code ? "OTA" : "Web OTA");
    }

    const char *savers[] = {"保持页面", "时钟", "书籍封面", "自定义图片"};
    char tip[120] = "";
    if (app->settings_selection == 4) {
        snprintf(tip, sizeof(tip), "电源键切换长按休眠方式    %s",
                 app->deep_sleep ? "深睡 30 分钟" : "按键唤醒");
        if (app->deep_sleep)
            font_draw_text_builtin(16, fb, 42, 735, "深睡期间仅可复位或等待定时唤醒", GFX_BLACK);
    } else if (app->settings_selection == 10) {
        snprintf(tip, sizeof(tip), "电源键切换屏保    %s", savers[app->screensaver]);
    } else if (app->settings_selection == 8 && app->ota_code) {
        snprintf(tip, sizeof(tip), "升级码 %06d    两分钟内有效", app->ota_code);
    }
    font_draw_text_builtin(16, fb, 42, 690, tip, GFX_BLACK);
    ui_draw_status_bar(fb, app, font);
}

void ui_page_system_font_picker(gfx_framebuffer_t *fb, const app_state_t *app,
                                      const font_t *font) {
    const int row_top = 126;
    const int row_height = 62;
    const int visible_rows = 9;
    int count = font_manager_family_count();
    int selection = app->system_font_selection;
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
                                   "选择系统字体", FONT_ALIGN_CENTER, GFX_BLACK);
    font_draw_text_aligned_builtin(14, fb, 20, 94, 440,
                                   "选择后按 HOME 应用", FONT_ALIGN_CENTER, GFX_BLACK);

    for (int row = 0; row < visible_rows && first + row < count; row++) {
        int index = first + row;
        int y = row_top + row * row_height;
        char name[64];
        char detail[24] = "";
        gfx_color_t color = GFX_BLACK;
        ui_copy_short_text(name, sizeof(name), font_manager_family_name(index), 48);
        if (index == app->system_font_index) snprintf(detail, sizeof(detail), "当前");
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
                                   "UP/DOWN 选择   HOME 应用   BACK 取消",
                                   FONT_ALIGN_CENTER, GFX_BLACK);
}
