#include "ui/page_internal.h"

#include <stdio.h>
#ifdef ESP_PLATFORM
#include "platform/esp_web_admin.h"
#endif
#include <string.h>

static void render_wifi_networks(gfx_framebuffer_t *fb, const app_state_t *app) {
    char line[80];
    int saved_first = 0;
    int scan_first = 0;
    const int saved_visible = 2;
    const int scan_visible = 5;

    font_draw_text_builtin(29, fb, 22, 54, "Wi-Fi", GFX_BLACK);

#ifdef ESP_PLATFORM
    snprintf(line,sizeof(line),"Web  %s",esp_web_admin_password());
    font_draw_text_aligned_builtin(16,fb,130,58,320,line,FONT_ALIGN_RIGHT,GFX_BLACK);
#endif
    /* Current connection card is informational and is not part of the selection list. */
    gfx_draw_rounded_rect_thick(fb, 18, 91, 444, 96, 10, 2, GFX_BLACK);
    font_draw_text_builtin(14, fb, 34, 103, "当前连接", GFX_BLACK);
    font_draw_text_builtin(21, fb, 34, 126,
                           app->wifi_connected && app->wifi_ssid[0] ? app->wifi_ssid : "未连接",
                           GFX_BLACK);
    font_draw_text_aligned_builtin(14, fb, 316, 107, 126,
                                   app->wifi_connected ? "已连接" : "未连接",
                                   FONT_ALIGN_RIGHT, GFX_BLACK);
    snprintf(line, sizeof(line), "局域网 IP：%s",
             app->wifi_connected && app->wifi_ip[0] ? app->wifi_ip : "--");
    font_draw_text_builtin(14, fb, 34, 158, line, GFX_BLACK);

    font_draw_text_builtin(17, fb, 22, 204, "已保存的 Wi-Fi", GFX_BLACK);
    if (app->wifi_saved_count <= 0) {
        font_draw_text_builtin(14, fb, 34, 239, "暂无其他已保存网络", GFX_BLACK);
    } else {
        if (app->wifi_network_selection < app->wifi_saved_count &&
            app->wifi_network_selection >= saved_visible) {
            saved_first = app->wifi_network_selection - saved_visible + 1;
        }
        for (int row = 0; row < saved_visible && saved_first + row < app->wifi_saved_count; row++) {
            int index = saved_first + row;
            int y = 229 + row * 50;
            gfx_color_t color = GFX_BLACK;
            if (index == app->wifi_network_selection) {
                gfx_fill_rounded_rect(fb, 18, y, 444, 44, 7, GFX_BLACK);
                color = GFX_WHITE;
            } else {
                gfx_draw_rounded_rect_thick(fb, 18, y, 444, 44, 7, 1, GFX_BLACK);
            }
            font_draw_text_builtin(17, fb, 32, y + 11, app->wifi_saved_ssids[index], color);
            font_draw_text_aligned_builtin(13, fb, 350, y + 14, 92,
                                           "已保存", FONT_ALIGN_RIGHT, color);
        }
    }

    font_draw_text_builtin(17, fb, 22, 337, "附近的 Wi-Fi", GFX_BLACK);
    if (app->wifi_scan_in_progress) {
        font_draw_text_aligned_builtin(17, fb, 0, 390, GFX_WIDTH,
                                       "正在扫描...", FONT_ALIGN_CENTER, GFX_BLACK);
    } else if (app->wifi_network_count <= 0) {
        font_draw_text_aligned_builtin(16, fb, 0, 390, GFX_WIDTH,
                                       "未发现新的 Wi-Fi 网络", FONT_ALIGN_CENTER, GFX_BLACK);
    } else {
        int selected_scan = app->wifi_network_selection - app->wifi_saved_count;
        if (selected_scan >= scan_visible) scan_first = selected_scan - scan_visible + 1;
        for (int row = 0; row < scan_visible && scan_first + row < app->wifi_network_count; row++) {
            int scan_index = scan_first + row;
            int selection_index = app->wifi_saved_count + scan_index;
            int y = 365 + row * 68;
            gfx_color_t color = GFX_BLACK;
            snprintf(line, sizeof(line), "%ddBm  %s",
                     app->wifi_network_rssi[scan_index],
                     app->wifi_network_secure[scan_index] ? "加密" : "开放");
            if (selection_index == app->wifi_network_selection) {
                gfx_fill_rounded_rect(fb, 18, y, 444, 58, 8, GFX_BLACK);
                color = GFX_WHITE;
            } else {
                gfx_draw_rounded_rect_thick(fb, 18, y, 444, 58, 8, 1, GFX_BLACK);
            }
            font_draw_text_builtin(17, fb, 32, y + 8,
                                   app->wifi_network_ssids[scan_index], color);
            font_draw_text_aligned_builtin(13, fb, 290, y + 34, 152,
                                           line, FONT_ALIGN_RIGHT, color);
        }
    }
    font_draw_text_aligned_builtin(13, fb, 8, 744, 464,
                                   "上下选择  HOME 连接  POWER 扫描  BACK 返回",
                                   FONT_ALIGN_CENTER, GFX_BLACK);
}

void ui_page_wifi_setup(gfx_framebuffer_t *fb, const app_state_t *app, const font_t *font) {
    char password_mask[33];
    int password_length = (int)strlen(app->wifi_password);
    static const char keyboard[] =
        " ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_.@!#";

    if (password_length > 30) password_length = 30;
    memset(password_mask, '*', (size_t)password_length);
    password_mask[password_length] = '\0';
    ui_draw_status_bar(fb, app, font);

    if (app->wifi_setup_stage == APP_WIFI_STAGE_NETWORKS) {
        render_wifi_networks(fb, app);
        return;
        int first = 0;
        const int visible_rows = 8;
        font_draw_text_builtin(30, fb, 24, 66, "选择 Wi-Fi", GFX_BLACK);
        if (app->wifi_connected && app->wifi_ssid[0] != '\0') {
            char connected_text[64];
            snprintf(connected_text, sizeof(connected_text), "当前已连接：%.32s", app->wifi_ssid);
            font_draw_text_builtin(14, fb, 26, 104, connected_text, GFX_BLACK);
        } else {
            font_draw_text_builtin(14, fb, 26, 104, "未连接 · 扫描附近的无线网络", GFX_BLACK);
        }
        if (app->wifi_scan_in_progress) {
            font_draw_text_aligned_builtin(24, fb, 0, 350, GFX_WIDTH,
                                           "正在扫描 Wi-Fi...", FONT_ALIGN_CENTER, GFX_BLACK);
        } else if (app->wifi_network_count <= 0) {
            font_draw_text_aligned_builtin(22, fb, 0, 330, GFX_WIDTH,
                                           "未发现 Wi-Fi 网络", FONT_ALIGN_CENTER, GFX_BLACK);
            font_draw_text_aligned_builtin(16, fb, 0, 375, GFX_WIDTH,
                                           "按 POWER 重新扫描", FONT_ALIGN_CENTER, GFX_BLACK);
        } else {
            if (app->wifi_network_selection >= visible_rows) {
                first = app->wifi_network_selection - visible_rows + 1;
            }
            for (int row = 0; row < visible_rows && first + row < app->wifi_network_count; row++) {
                int index = first + row;
                int y = 132 + row * 68;
                char detail[48];
                gfx_color_t color = GFX_BLACK;
                if (app->wifi_connected &&
                    strcmp(app->wifi_network_ssids[index], app->wifi_ssid) == 0) {
                    snprintf(detail, sizeof(detail), "已连接  %ddBm",
                             app->wifi_network_rssi[index]);
                } else {
                    snprintf(detail, sizeof(detail), "%ddBm  %s",
                             app->wifi_network_rssi[index],
                             app->wifi_network_secure[index] ? "加密" : "开放");
                }
                if (index == app->wifi_network_selection) {
                    gfx_fill_rounded_rect(fb, 18, y, 444, 58, 8, GFX_BLACK);
                    color = GFX_WHITE;
                } else {
                    gfx_draw_rounded_rect_thick(fb, 18, y, 444, 58, 8, 1, GFX_BLACK);
                }
                font_draw_text_builtin(18, fb, 34, y + 10,
                                       app->wifi_network_ssids[index], color);
                font_draw_text_aligned_builtin(13, fb, 290, y + 34, 152,
                                               detail, FONT_ALIGN_RIGHT, color);
            }
        }
        font_draw_text_aligned_builtin(13, fb, 12, 744, 456,
                                       "UP/DOWN 选择  HOME 确认  POWER 扫描  BACK 返回",
                                       FONT_ALIGN_CENTER, GFX_BLACK);
        return;
    }

    font_draw_text_builtin(27, fb, 24, 64, "输入 Wi-Fi 密码", GFX_BLACK);
    font_draw_text_builtin(15, fb, 26, 102,
                           app->wifi_ssid[0] ? app->wifi_ssid : "未选择网络", GFX_BLACK);
    gfx_draw_rounded_rect_thick(fb, 20, 132, 440, 54, 8, 1, GFX_BLACK);
    font_draw_text_builtin(18, fb, 34, 148,
                           password_length > 0 ? password_mask : "密码为空", GFX_BLACK);

    if (app->wifi_setup_stage == APP_WIFI_STAGE_KEYBOARD) {
        int character_count = (int)strlen(keyboard);
        for (int i = 0; i < character_count; i++) {
            int column = i % 10;
            int row = i / 10;
            int x = 17 + column * 45;
            int y = 216 + row * 58;
            char key[3] = {keyboard[i], '\0', '\0'};
            gfx_color_t color = GFX_BLACK;
            if (keyboard[i] == ' ') {
                key[0] = 'S';
                key[1] = 'P';
            }
            if (i == app->wifi_edit_char_index) {
                gfx_fill_rounded_rect(fb, x, y, 40, 46, 6, GFX_BLACK);
                color = GFX_WHITE;
            } else {
                gfx_draw_rounded_rect_thick(fb, x, y, 40, 46, 6, 1, GFX_BLACK);
            }
            font_draw_text_aligned_builtin(17, fb, x, y + 13, 40,
                                           key, FONT_ALIGN_CENTER, color);
        }
        font_draw_text_aligned_builtin(13, fb, 8, 744, 464,
                                       "UP/DOWN 选字符  HOME 输入  POWER 删除  BACK 完成",
                                       FONT_ALIGN_CENTER, GFX_BLACK);
    } else {
        const char *actions[] = {"重新编辑密码", "保存并连接"};
        for (int i = 0; i < 2; i++) {
            int y = 270 + i * 92;
            gfx_color_t color = GFX_BLACK;
            if (app->wifi_setup_selection == i) {
                gfx_fill_rounded_rect(fb, 40, y, 400, 68, 10, GFX_BLACK);
                color = GFX_WHITE;
            } else {
                gfx_draw_rounded_rect_thick(fb, 40, y, 400, 68, 10, 1, GFX_BLACK);
            }
            font_draw_text_aligned_builtin(20, fb, 40, y + 22, 400,
                                           actions[i], FONT_ALIGN_CENTER, color);
        }
        font_draw_text_aligned_builtin(14, fb, 18, 510, 444,
                                       "保存后设备将重启并自动连接该网络", FONT_ALIGN_CENTER, GFX_BLACK);
        font_draw_text_aligned_builtin(13, fb, 8, 744, 464,
                                       "UP/DOWN 选择  HOME 确认  BACK 返回网络列表",
                                       FONT_ALIGN_CENTER, GFX_BLACK);
    }
}
