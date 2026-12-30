#include "ui/page_internal.h"

#include <stdio.h>
#include <string.h>

void ui_now(struct tm *out) {
    time_t now = time(NULL);
    if (out == NULL) {
        return;
    }
    if (localtime_r(&now, out) == NULL) {
        memset(out, 0, sizeof(*out));
        out->tm_year = 126;
        out->tm_mon = 0;
        out->tm_mday = 1;
    }
}

void ui_format_time(char *buffer, size_t size) {
    struct tm now_tm;
    ui_now(&now_tm);
    snprintf(buffer, size, "%02d:%02d", now_tm.tm_hour, now_tm.tm_min);
}

static void draw_wifi_icon(gfx_framebuffer_t *fb, int x, int y, gfx_color_t color) {
    gfx_fill_rect(fb, x, y + 10, 3, 4, color);
    gfx_fill_rect(fb, x + 5, y + 7, 3, 7, color);
    gfx_fill_rect(fb, x + 10, y + 4, 3, 10, color);
}

static void draw_battery_icon(gfx_framebuffer_t *fb, int x, int y, int percent, gfx_color_t color) {
    int fill = percent * 20 / 100;
    gfx_draw_rect(fb, x, y + 3, 24, 12, color);
    gfx_fill_rect(fb, x + 24, y + 7, 2, 4, color);
    gfx_fill_rect(fb, x + 2, y + 5, fill, 8, color);
}

void ui_draw_status_bar(gfx_framebuffer_t *fb, const app_state_t *app, const font_t *font) {
    const font_face_t *small = font_get_face(FONT_SIZE_14);
    int text_y = (STATUS_BAR_HEIGHT - small->size) / 2;
    int wifi_y = (STATUS_BAR_HEIGHT - 18) / 2;
    int battery_y = (STATUS_BAR_HEIGHT - 18) / 2;
    char time_text[32];
    char status_text[64];
    (void)font;
    if (app != NULL && app->time_synchronized) {
        ui_format_time(time_text, sizeof(time_text));
    } else {
        snprintf(time_text, sizeof(time_text), "--:--");
    }
    if (app != NULL && app->weather_valid) {
        snprintf(status_text, sizeof(status_text), "%s  %s %dC", time_text,
                 app->weather_text,
                 app->weather_temperature);
    } else {
        snprintf(status_text, sizeof(status_text), "%s  天气 --", time_text);
    }
    font_draw_text(small, fb, 8, text_y, status_text, GFX_BLACK);
    if (app != NULL && app->wifi_connected) {
        draw_wifi_icon(fb, GFX_WIDTH - 90, wifi_y, GFX_BLACK);
    }
    draw_battery_icon(fb, GFX_WIDTH - 66, battery_y,
                      app != NULL && app->battery_valid
                          ? app->battery_percent : 0,
                      GFX_BLACK);
    if (app != NULL && app->battery_valid) {
        char battery_text[8];
        snprintf(battery_text, sizeof(battery_text), "%d%%",
                 app->battery_percent);
        font_draw_text(small, fb, GFX_WIDTH - 36, text_y, battery_text, GFX_BLACK);
    } else {
        font_draw_text(small, fb, GFX_WIDTH - 34, text_y, "--", GFX_BLACK);
    }
}

static size_t utf8_clip_bytes(const char *text, size_t max_bytes) {
    size_t len;
    if (text == NULL) {
        return 0;
    }
    len = strlen(text);
    if (len <= max_bytes) {
        return len;
    }
    len = max_bytes;
    while (len > 0 && (((unsigned char)text[len]) & 0xc0u) == 0x80u) {
        len--;
    }
    return len > 0 ? len : max_bytes;
}

void ui_copy_short_text(char *dest, size_t dest_size, const char *text, size_t max_bytes) {
    size_t len;
    if (dest == NULL || dest_size == 0) {
        return;
    }
    len = utf8_clip_bytes(text, max_bytes);
    if (len >= dest_size) {
        len = dest_size - 1;
    }
    memcpy(dest, text != NULL ? text : "", len);
    dest[len] = '\0';
}

void ui_fill_circle(gfx_framebuffer_t *fb, int cx, int cy, int r, gfx_color_t color) {
    for (int dy = -r; dy <= r; dy++) {
        for (int dx = -r; dx <= r; dx++) {
            if (dx * dx + dy * dy <= r * r) {
                gfx_set_pixel(fb, cx + dx, cy + dy, color);
            }
        }
    }
}

void ui_draw_circle(gfx_framebuffer_t *fb, int cx, int cy, int r, int thickness, gfx_color_t color) {
    int outer = r * r;
    int inner_r = r - thickness;
    int inner = inner_r > 0 ? inner_r * inner_r : 0;
    for (int dy = -r; dy <= r; dy++) {
        for (int dx = -r; dx <= r; dx++) {
            int d = dx * dx + dy * dy;
            if (d <= outer && d >= inner) {
                gfx_set_pixel(fb, cx + dx, cy + dy, color);
            }
        }
    }
}

void ui_draw_line(gfx_framebuffer_t *fb, int x0, int y0, int x1, int y1, int thickness, gfx_color_t color) {
    int dx = x1 > x0 ? x1 - x0 : x0 - x1;
    int sx = x0 < x1 ? 1 : -1;
    int dy = y1 > y0 ? y0 - y1 : y1 - y0;
    int sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    int radius = thickness / 2;

    for (;;) {
        gfx_fill_rect(fb, x0 - radius, y0 - radius, thickness, thickness, color);
        if (x0 == x1 && y0 == y1) {
            break;
        }
        int e2 = 2 * err;
        if (e2 >= dy) {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y0 += sy;
        }
    }
}

void ui_draw_arc(gfx_framebuffer_t *fb, int cx, int cy, int r, int q1, int q2, int q3, int q4) {
    int rr = r * r;
    int inner = (r - 2) * (r - 2);
    for (int dy = -r; dy <= r; dy++) {
        for (int dx = -r; dx <= r; dx++) {
            int d = dx * dx + dy * dy;
            int quadrant = (dx >= 0 && dy < 0 && q1) ||
                           (dx < 0 && dy < 0 && q2) ||
                           (dx < 0 && dy >= 0 && q3) ||
                           (dx >= 0 && dy >= 0 && q4);
            if (quadrant && d <= rr && d >= inner) {
                gfx_set_pixel(fb, cx + dx, cy + dy, GFX_BLACK);
            }
        }
    }
}

void ui_draw_settings_icon(gfx_framebuffer_t *fb, settings_icon_t icon, int x, int y) {
    switch (icon) {
        case SETTINGS_ICON_WIFI:
            ui_draw_arc(fb, x + 17, y + 25, 20, 1, 1, 0, 0);
            ui_draw_arc(fb, x + 17, y + 25, 13, 1, 1, 0, 0);
            ui_draw_arc(fb, x + 17, y + 25, 7, 1, 1, 0, 0);
            ui_fill_circle(fb, x + 17, y + 25, 2, GFX_BLACK);
            break;
        case SETTINGS_ICON_BLUETOOTH:
            ui_draw_line(fb, x + 16, y + 3, x + 16, y + 31, 3, GFX_BLACK);
            ui_draw_line(fb, x + 16, y + 3, x + 28, y + 14, 3, GFX_BLACK);
            ui_draw_line(fb, x + 28, y + 14, x + 10, y + 25, 3, GFX_BLACK);
            ui_draw_line(fb, x + 16, y + 31, x + 28, y + 20, 3, GFX_BLACK);
            ui_draw_line(fb, x + 28, y + 20, x + 10, y + 9, 3, GFX_BLACK);
            break;
        case SETTINGS_ICON_WEATHER:
            ui_draw_circle(fb, x + 23, y + 12, 6, 2, GFX_BLACK);
            gfx_fill_rect(fb, x + 22, y + 1, 2, 7, GFX_BLACK);
            gfx_fill_rect(fb, x + 29, y + 5, 5, 2, GFX_BLACK);
            ui_draw_circle(fb, x + 10, y + 23, 8, 2, GFX_BLACK);
            ui_draw_circle(fb, x + 20, y + 20, 10, 2, GFX_BLACK);
            gfx_fill_rect(fb, x + 5, y + 22, 26, 10, GFX_WHITE);
            ui_draw_arc(fb, x + 10, y + 23, 8, 1, 1, 1, 0);
            ui_draw_arc(fb, x + 20, y + 20, 10, 1, 1, 0, 0);
            gfx_fill_rect(fb, x + 7, y + 30, 25, 2, GFX_BLACK);
            break;
        case SETTINGS_ICON_CLOCK:
            ui_draw_circle(fb, x + 17, y + 17, 14, 2, GFX_BLACK);
            ui_draw_line(fb, x + 17, y + 8, x + 17, y + 18, 2, GFX_BLACK);
            ui_draw_line(fb, x + 17, y + 18, x + 25, y + 24, 2, GFX_BLACK);
            break;
        case SETTINGS_ICON_LEAF:
            ui_draw_arc(fb, x + 19, y + 16, 18, 0, 1, 1, 0);
            ui_draw_arc(fb, x + 19, y + 16, 17, 1, 0, 0, 1);
            ui_draw_line(fb, x + 6, y + 31, x + 30, y + 7, 2, GFX_BLACK);
            ui_draw_line(fb, x + 12, y + 23, x + 23, y + 23, 2, GFX_BLACK);
            break;
        case SETTINGS_ICON_STORAGE:
            gfx_draw_rect(fb, x + 3, y + 9, 28, 17, GFX_BLACK);
            gfx_draw_rect(fb, x + 5, y + 11, 24, 13, GFX_BLACK);
            gfx_fill_rect(fb, x + 31, y + 14, 3, 7, GFX_BLACK);
            break;
        case SETTINGS_ICON_DICT:
            gfx_draw_rect(fb, x + 8, y + 4, 22, 27, GFX_BLACK);
            font_draw_text(font_get_face(FONT_SIZE_12), fb, x + 11, y + 12, "Aa", GFX_BLACK);
            break;
        case SETTINGS_ICON_INFO:
            ui_draw_circle(fb, x + 17, y + 17, 14, 2, GFX_BLACK);
            ui_fill_circle(fb, x + 17, y + 9, 2, GFX_BLACK);
            gfx_fill_rect(fb, x + 16, y + 15, 3, 12, GFX_BLACK);
            break;
        case SETTINGS_ICON_UPDATE:
            ui_draw_circle(fb, x + 17, y + 17, 14, 2, GFX_BLACK);
            ui_draw_line(fb, x + 17, y + 27, x + 17, y + 7, 2, GFX_BLACK);
            ui_draw_line(fb, x + 17, y + 7, x + 9, y + 15, 2, GFX_BLACK);
            ui_draw_line(fb, x + 17, y + 7, x + 25, y + 15, 2, GFX_BLACK);
            break;
    }
}

void ui_draw_arrow(gfx_framebuffer_t *fb, int x, int y) {
    ui_draw_line(fb, x, y, x + 7, y + 9, 2, GFX_BLACK);
    ui_draw_line(fb, x + 7, y + 9, x, y + 18, 2, GFX_BLACK);
}
