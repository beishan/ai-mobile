#include "ui/page_internal.h"
#include "ui/icons.h"
#include "app/shelf.h"
#include "app/reader_library.h"
#include <time.h>

#include <stdio.h>

/* Weather and clock share the home screen card. */
static void home_info_card(gfx_framebuffer_t *fb, const app_state_t *app, int x, int y, int w, int h) {
    const font_face_t *small = font_get_face(FONT_SIZE_14);
    const font_face_t *city_font = font_get_face(FONT_SIZE_16);
    const font_face_t *temp_font = font_get_face(FONT_SIZE_22);
    const font_face_t *clock_font = font_get_face(FONT_SIZE_24);

    const char *cities[] = {"北京", "上海", "广州"};
    const char *conditions[] = {"晴", "多云", "雨", "雪"};
    const int temps[] = {26, 22, 29};
    int city = app->weather_city_index;
    if (city < 0 || city > 2) {
        city = 0;
    }

    gfx_draw_rounded_rect_thick(fb, x, y, w, h, 12, 3, GFX_BLACK);

    int divider_x = x + w * 3 / 5;
    gfx_fill_rect(fb, divider_x, y + 8, 1, h - 16, GFX_BLACK);

    ui_icon_kind_t weather_icon;
    switch (app->weather_type) {
        case 0:
            weather_icon = UI_ICON_SUNNY;
            break;
        case 1:
            weather_icon = UI_ICON_CLOUDY;
            break;
        case 2:
            weather_icon = UI_ICON_RAINY;
            break;
        case 3:
            weather_icon = UI_ICON_SNOWY;
            break;
        default:
            weather_icon = UI_ICON_SUNNY;
            break;
    }

    int icon_size = 64;
    int icon_x = x + 16;
    int icon_y = y + (h - icon_size) / 2;
    ui_draw_icon(fb, weather_icon, icon_x, icon_y, 0);

    int text_x = icon_x + icon_size + 8;
    char temp_str[48];
    snprintf(temp_str, sizeof(temp_str), "%d C %s",
             app->weather_valid ? app->weather_temperature : temps[city],
             app->weather_valid ? app->weather_text : conditions[app->weather_type]);
    font_draw_text(temp_font, fb, text_x, y + h / 2 - temp_font->size / 2 - 6, temp_str, GFX_BLACK);
    font_draw_text(city_font, fb, text_x, y + h / 2 + 6,
                   app->weather_valid ? "实时天气" : cities[city], GFX_BLACK);

    char clock_text[8];
    char date_text[64];
    struct tm now_tm;
    ui_now(&now_tm);
    if (app->time_synchronized) {
        snprintf(clock_text, sizeof(clock_text), "%02d:%02d", now_tm.tm_hour, now_tm.tm_min);
        snprintf(date_text, sizeof(date_text), "%d年%d月%d日", now_tm.tm_year + 1900,
                 now_tm.tm_mon + 1, now_tm.tm_mday);
    } else {
        snprintf(clock_text, sizeof(clock_text), "--:--");
        snprintf(date_text, sizeof(date_text), "等待网络校时");
    }
    font_draw_text_aligned(clock_font, fb, divider_x, y + h / 2 - clock_font->size / 2 - 8,
                            w - (divider_x - x), clock_text, FONT_ALIGN_CENTER, GFX_BLACK);
    font_draw_text_aligned(small, fb, divider_x, y + h / 2 + small->size / 2 + 2,
                            w - (divider_x - x), date_text, FONT_ALIGN_CENTER, GFX_BLACK);
}

static void app_tile(gfx_framebuffer_t *fb, const font_t *font, ui_icon_kind_t icon, int x, int y, int w, int h, const char *label, int selected) {
    const font_face_t *label_font = font_get_face(FONT_SIZE_18);
    int icon_bbox_size = 52;
    int label_height = label_font->size;
    int total_content_height = icon_bbox_size + 8 + label_height;
    int content_start_y = y + (h - total_content_height) / 2;
    int icon_x = x + (w - icon_bbox_size) / 2;
    int icon_y = content_start_y;

    (void)font;
    if (selected) {
        gfx_draw_rounded_rect_thick(fb, x, y, w, h, 12, 3, GFX_BLACK);
    }
    ui_draw_icon(fb, icon, icon_x, icon_y, 0);

    int text_y = icon_y + icon_bbox_size + 8;
    font_draw_text_aligned(label_font, fb, x, text_y, w, label, FONT_ALIGN_CENTER, GFX_BLACK);
}

int ui_render_header(gfx_framebuffer_t *fb, const app_state_t *app, const font_t *font) {
    if (!fb || !app || !font) return 0;
    const int card_top = BODY_TOP + 8;
    const int card_height = 120;
    int height = app->page == APP_PAGE_HOME ? card_top + card_height + 1 : STATUS_BAR_HEIGHT;
    font_manager_set_system_family(app->system_font_index);
    gfx_fill_rect(fb, 0, 0, GFX_WIDTH, height, GFX_WHITE);
    ui_draw_status_bar(fb, app, font);
    if (app->page == APP_PAGE_HOME) {
        home_info_card(fb, app, PAGE_MARGIN_X, card_top, CONTENT_WIDTH, card_height);
    }
    return height;
}

void ui_page_home(gfx_framebuffer_t *fb, const app_state_t *app, const font_t *font) {
    const char *items[] = {"阅读", "文件", "天气", "日历", "英语", "设置"};
    const ui_icon_kind_t icons[] = {
        UI_ICON_READER,
        UI_ICON_FILES,
        UI_ICON_WEATHER,
        UI_ICON_CALENDAR,
        UI_ICON_ENGLISH,
        UI_ICON_SETTINGS
    };

    ui_render_header(fb, app, font);

    if (!app->reader_library_loading) {
        int book = shelf_latest();
        const reader_book_t *recent = reader_library_book(book);
        if (recent) {
            char title[80], detail[112], when[24] = "";
            ui_copy_short_text(title, sizeof(title), recent->title, 30);
            time_t last = (time_t)shelf_last_time(book);
            struct tm *tm = localtime(&last);
            if (tm && last > 0) strftime(when, sizeof(when), "%m-%d %H:%M", tm);
            int chapter = app->reading.id == reader_library_book_id(book) ? app->reading.chapter : -1;
            if (chapter >= 0)
                snprintf(detail, sizeof(detail), "第 %d 章    %d%%    %s", chapter + 1, shelf_percent(book), when);
            else snprintf(detail, sizeof(detail), "%d%%    %s", shelf_percent(book), when);
            gfx_draw_rounded_rect_thick(fb, 28, 200, 424, 120, 10, 2, GFX_BLACK);
            font_draw_text_builtin(16, fb, 46, 214, "最近阅读", GFX_BLACK);
            font_draw_text_aligned_builtin(16, fb, 200, 214, 230, "电源键  继续阅读", FONT_ALIGN_RIGHT, GFX_BLACK);
            font_draw_text_builtin(20, fb, 46, 249, title, GFX_BLACK);
            font_draw_text_builtin(14, fb, 46, 287, detail, GFX_BLACK);
        }
    }

    /* Six entries in a centered 3-column by 2-row grid. */
    for (int i = 0; i < 6; i++) {
        int x;
        int y;
        int width;
        int height;
        if (ui_home_tile_bounds(i, &x, &y, &width, &height) == 0) {
            app_tile(fb, font, icons[i], x, y, width, height,
                     items[i], app->home_selection == i);
        }
    }
}
