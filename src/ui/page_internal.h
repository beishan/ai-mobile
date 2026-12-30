#ifndef UI_PAGE_INTERNAL_H
#define UI_PAGE_INTERNAL_H

#include "ui/pages.h"
#include <time.h>
#include <stddef.h>

#define STATUS_BAR_HEIGHT 32
/* Shared 480x800 portrait layout constants.
 * Content area sits below the status bar and stays inside the side margins. */
#define PAGE_MARGIN_X 24
#define CONTENT_WIDTH (GFX_WIDTH - 2 * PAGE_MARGIN_X)
#define BODY_TOP 40
#define BODY_BOTTOM (GFX_HEIGHT - 40)
#define BODY_HEIGHT (BODY_BOTTOM - BODY_TOP)

typedef enum {
    SETTINGS_ICON_WIFI = 0,
    SETTINGS_ICON_BLUETOOTH,
    SETTINGS_ICON_WEATHER,
    SETTINGS_ICON_CLOCK,
    SETTINGS_ICON_LEAF,
    SETTINGS_ICON_STORAGE,
    SETTINGS_ICON_DICT,
    SETTINGS_ICON_INFO,
    SETTINGS_ICON_UPDATE
} settings_icon_t;

void ui_format_time(char *buffer, size_t size);
void ui_now(struct tm *out);
void ui_draw_status_bar(gfx_framebuffer_t *fb, const app_state_t *app, const font_t *font);
void ui_copy_short_text(char *dest, size_t dest_size, const char *text, size_t max_bytes);
void ui_fill_circle(gfx_framebuffer_t *fb, int cx, int cy, int r, gfx_color_t color);
void ui_draw_circle(gfx_framebuffer_t *fb, int cx, int cy, int r, int thickness, gfx_color_t color);
void ui_draw_line(gfx_framebuffer_t *fb, int x0, int y0, int x1, int y1, int thickness, gfx_color_t color);
void ui_draw_arc(gfx_framebuffer_t *fb, int cx, int cy, int r, int q1, int q2, int q3, int q4);
void ui_draw_settings_icon(gfx_framebuffer_t *fb, settings_icon_t icon, int x, int y);
void ui_draw_arrow(gfx_framebuffer_t *fb, int x, int y);
void ui_page_home(gfx_framebuffer_t *fb, const app_state_t *app, const font_t *font);
void ui_page_file_browser(gfx_framebuffer_t *fb, const app_state_t *app, const font_t *font);
void ui_page_bookshelf(gfx_framebuffer_t *fb, const app_state_t *app, const font_t *font);
void ui_page_reader_settings(gfx_framebuffer_t *fb, const app_state_t *app, const font_t *font);
void ui_page_reader_catalog(gfx_framebuffer_t *fb, const app_state_t *app, const font_t *font);
void ui_page_tools(gfx_framebuffer_t *fb, const app_state_t *app);
void ui_page_reader(gfx_framebuffer_t *fb, const app_state_t *app, const font_t *font);
void ui_page_reader_font_picker(gfx_framebuffer_t *fb, const app_state_t *app, const font_t *font);
void ui_page_weather(gfx_framebuffer_t *fb, const app_state_t *app, const font_t *font);
void ui_page_calendar(gfx_framebuffer_t *fb, const app_state_t *app, const font_t *font);
void ui_page_settings(gfx_framebuffer_t *fb, const app_state_t *app, const font_t *font);
void ui_page_system_font_picker(gfx_framebuffer_t *fb, const app_state_t *app, const font_t *font);
void ui_page_wifi_setup(gfx_framebuffer_t *fb, const app_state_t *app, const font_t *font);

#endif
