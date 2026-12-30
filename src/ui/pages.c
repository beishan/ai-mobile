#include "ui/page_internal.h"
#include "ui/page_simple.h"

void ui_render_page(gfx_framebuffer_t *fb, const app_state_t *app, const font_t *font) {
    if (fb == NULL || app == NULL || font == NULL) {
        return;
    }

    /* Reader text is rendered with its own family. Every surrounding page must
     * explicitly restore the configured system family so a reader render can
     * never leak its font context into the bookshelf or other UI pages. */
    font_manager_set_system_family(app->system_font_index);
    gfx_clear(fb, GFX_WHITE);
    switch (app->page) {
        case APP_PAGE_HOME:
            ui_page_home(fb, app, font);
            break;
        case APP_PAGE_BOOKSHELF:
            ui_page_bookshelf(fb, app, font);
            break;
        case APP_PAGE_FILE_BROWSER:
            ui_page_file_browser(fb, app, font);
            break;
        case APP_PAGE_READER:
            if (app->tool) ui_page_tools(fb, app);
            else ui_page_reader(fb, app, font);
            break;
        case APP_PAGE_READER_CATALOG:
            ui_page_reader_catalog(fb, app, font);
            break;
        case APP_PAGE_READER_SETTINGS:
            ui_page_reader_settings(fb, app, font);
            break;
        case APP_PAGE_READER_FONT:
            ui_page_reader_font_picker(fb, app, font);
            break;
        case APP_PAGE_WEATHER:
            ui_page_weather(fb, app, font);
            break;
        case APP_PAGE_CALENDAR:
            ui_page_calendar(fb, app, font);
            break;
        case APP_PAGE_ENGLISH:
            ui_render_english_page(fb, app, font);
            break;
        case APP_PAGE_SETTINGS:
            ui_page_settings(fb, app, font);
            break;
        case APP_PAGE_SYSTEM_FONT:
            ui_page_system_font_picker(fb, app, font);
            break;
        case APP_PAGE_WIFI_SETUP:
            ui_page_wifi_setup(fb, app, font);
            break;
        case APP_PAGE_ABOUT:
        default:
            ui_render_about_page(fb, app, font);
            break;
    }
}
