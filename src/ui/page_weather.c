#include "ui/page_internal.h"

#include <stdio.h>

static void draw_weather_digit(gfx_framebuffer_t *fb, int x, int y, char digit) {
    static const uint8_t segments[10] = {
        0x3f, 0x06, 0x5b, 0x4f, 0x66, 0x6d, 0x7d, 0x07, 0x7f, 0x6f
    };
    int value = digit - '0';
    int mask;
    if (value < 0 || value > 9) {
        return;
    }
    mask = segments[value];
    if ((mask & 0x01) != 0) gfx_fill_rect(fb, x + 8, y, 34, 7, GFX_BLACK);
    if ((mask & 0x02) != 0) gfx_fill_rect(fb, x + 42, y + 8, 7, 28, GFX_BLACK);
    if ((mask & 0x04) != 0) gfx_fill_rect(fb, x + 42, y + 43, 7, 28, GFX_BLACK);
    if ((mask & 0x08) != 0) gfx_fill_rect(fb, x + 8, y + 72, 34, 7, GFX_BLACK);
    if ((mask & 0x10) != 0) gfx_fill_rect(fb, x, y + 43, 7, 28, GFX_BLACK);
    if ((mask & 0x20) != 0) gfx_fill_rect(fb, x, y + 8, 7, 28, GFX_BLACK);
    if ((mask & 0x40) != 0) gfx_fill_rect(fb, x + 8, y + 36, 34, 7, GFX_BLACK);
}

static void draw_weather_big_number(gfx_framebuffer_t *fb, int x, int y, const char *text) {
    int draw_x = x;
    if (text == NULL) {
        return;
    }
    while (*text != '\0') {
        draw_weather_digit(fb, draw_x, y, *text);
        draw_x += 58;
        text++;
    }
}

void ui_page_weather(gfx_framebuffer_t *fb, const app_state_t *app, const font_t *font) {
    int scroll = app->weather_scroll;
    if (!app->weather_valid) {
        font_draw_text_aligned_builtin(28, fb, 0, 180, GFX_WIDTH,
                                       "暂无实时天气", FONT_ALIGN_CENTER, GFX_BLACK);
        font_draw_text_aligned_builtin(16, fb, 24, 235, 432,
                                       !app->wifi_connected
                                           ? "连接 Wi-Fi 后将自动更新"
                                           : (app->weather_error[0]
                                                  ? app->weather_error
                                                  : "正在请求和风天气，请稍候"),
                                       FONT_ALIGN_CENTER, GFX_BLACK);
        ui_draw_status_bar(fb, app, font);
        return;
    }
    gfx_fill_rect(fb, 0, 48 - scroll, GFX_WIDTH, 1, GFX_BLACK);

    ui_draw_circle(fb, 46, 96 - scroll, 9, 2, GFX_BLACK);
    ui_fill_circle(fb, 46, 96 - scroll, 3, GFX_BLACK);
    ui_draw_line(fb, 46, 109 - scroll, 40, 99 - scroll, 2, GFX_BLACK);
    font_draw_text_builtin(24, fb, 64, 86 - scroll, "实时天气", GFX_BLACK);
    ui_draw_arrow(fb, 138, 90 - scroll);
    {
        char updated[32];
        char time_text[8];
        ui_format_time(time_text, sizeof(time_text));
        snprintf(updated, sizeof(updated), "更新于 %s", time_text);
        font_draw_text_builtin(14, fb, 38, 126 - scroll, updated, GFX_BLACK);
    }

    font_draw_text_builtin(36, fb, 38, 178 - scroll, app->weather_text, GFX_BLACK);
    font_draw_text_builtin(18, fb, 38, 236 - scroll, "空气质量", GFX_BLACK);
    gfx_draw_rounded_rect_thick(fb, 116, 233 - scroll, 20, 20, 3, 1, GFX_BLACK);
    font_draw_text_builtin(14, fb, 120, 236 - scroll, "良", GFX_BLACK);
    font_draw_text_builtin(18, fb, 148, 236 - scroll, "58", GFX_BLACK);
    {
        char detail[48];
        snprintf(detail, sizeof(detail), "湿度 %d%%   |   %s",
                 app->weather_humidity, app->weather_wind);
        font_draw_text_builtin(18, fb, 38, 282 - scroll, detail, GFX_BLACK);
    }

    ui_draw_circle(fb, 358, 150 - scroll, 29, 4, GFX_BLACK);
    gfx_fill_rect(fb, 356, 96 - scroll, 4, 18, GFX_BLACK);
    gfx_fill_rect(fb, 356, 187 - scroll, 4, 18, GFX_BLACK);
    gfx_fill_rect(fb, 304, 149 - scroll, 18, 4, GFX_BLACK);
    gfx_fill_rect(fb, 394, 149 - scroll, 18, 4, GFX_BLACK);
    ui_draw_line(fb, 321, 113 - scroll, 334, 126 - scroll, 4, GFX_BLACK);
    ui_draw_line(fb, 396, 113 - scroll, 383, 126 - scroll, 4, GFX_BLACK);
    ui_draw_line(fb, 321, 189 - scroll, 334, 176 - scroll, 4, GFX_BLACK);
    ui_draw_line(fb, 396, 189 - scroll, 383, 176 - scroll, 4, GFX_BLACK);
    {
        char temp_text[8];
        snprintf(temp_text, sizeof(temp_text), "%d", app->weather_temperature);
        draw_weather_big_number(fb, 302, 232 - scroll, temp_text);
        ui_draw_circle(fb, 412, 274 - scroll, 4, 1, GFX_BLACK);
        font_draw_text_builtin(24, fb, 423, 266 - scroll, "C", GFX_BLACK);
    }

    gfx_fill_rect(fb, 15, 350 - scroll, 450, 1, GFX_BLACK);
    font_draw_text_aligned_builtin(18, fb, 20, 390 - scroll, 440,
                                   "当前显示和风天气实时观测数据",
                                   FONT_ALIGN_CENTER, GFX_BLACK);
    font_draw_text_aligned_builtin(14, fb, 20, 430 - scroll, 440,
                                   "逐日预报尚未请求", FONT_ALIGN_CENTER, GFX_BLACK);
    ui_draw_status_bar(fb, app, font);
}
