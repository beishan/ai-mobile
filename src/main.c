#include "app/reading_stats.h"
#include "app/reading_position.h"
#include "app/shelf.h"
#include <stdio.h>
#include <string.h>

#include "app/app_persistence.h"
#include "app/app_state.h"
#include "app/reader_library.h"
#include "font/font.h"
#include "gfx/gfx.h"
#include "platform/sim_display.h"
#include "ui/pages.h"

#define APP_STATE_PATH "out/app_state.txt"

static int parse_button(const char *line, app_button_t *button) {
    if (line == NULL || button == NULL) {
        return 0;
    }

    if (line[0] == '\n' || line[0] == 'h') {
        *button = APP_BUTTON_HOME;
        return 1;
    }
    if (line[0] == 'W' || line[0] == 'S') {
        *button = line[0] == 'W' ? APP_BUTTON_UP_HOLD : APP_BUTTON_DOWN_HOLD;
        return 1;
    }
    if (line[0] == 'w') {
        *button = APP_BUTTON_UP;
        return 1;
    }
    if (line[0] == 's') {
        *button = APP_BUTTON_DOWN;
        return 1;
    }
    if (line[0] == 'p') {
        *button = APP_BUTTON_POWER;
        return 1;
    }
    if (line[0] == 'b') {
        *button = APP_BUTTON_BACK;
        return 1;
    }

    return 0;
}

static int render_and_commit(gfx_framebuffer_t *fb, sim_display_t *display, const app_state_t *app, const font_t *font) {
    ui_render_page(fb, app, font);
    if (sim_display_commit(display, fb) != 0) {
        fputs("failed to write out/frame.ppm\n", stderr);
        return 1;
    }

    printf("page=%s refresh=%d frame=out/frame.ppm\n",
           app_page_name(app->page),
           sim_display_refresh_count(display));
    return 0;
}

int main(void) {
    app_state_t app;
    gfx_framebuffer_t fb;
    sim_display_t display;
    font_t font;
    char line[32];

    gfx_init(&fb);
    if (!font_load_default(&font)) {
        fputs("failed to load default font\n", stderr);
        return 1;
    }
    /* Load external bin fonts from assets/fonts/external directory */
    font_manager_load_dir("assets/fonts/external");
    reading_history_init("out");
    (void)reader_library_load_external_books();
    app_init(&app);
    (void)app_persistence_load_app_file(APP_STATE_PATH, &app);
    app_sync_reader_library(&app);
    if (shelf_auto_resume()) app_continue_reading(&app);
    reading_complete_simulator_work(&app);
    sim_display_init(&display, "out/frame.ppm");

    puts("reader_sim controls: w=up s=down h/enter=home p=power q=quit");
    if (render_and_commit(&fb, &display, &app, &font) != 0) {
        font_free(&font);
        return 1;
    }

    while (fgets(line, sizeof(line), stdin) != NULL) {
        app_button_t button;
        if (line[0] == 'q') {
            reading_stats_tick(time(NULL), 0, 0, 0);
            (void)app_persistence_save_app_file(APP_STATE_PATH, &app);
            puts("bye");
            font_manager_free_all();
            font_free(&font);
            return 0;
        }

        if (!parse_button(line, &button)) {
            puts("ignored input");
            continue;
        }

        app_handle_button(&app, button);
        while (app.tool == TOOL_SCAN) (void)app_tool_poll(&app);
        reading_complete_simulator_work(&app);
        (void)app_persistence_save_app_file(APP_STATE_PATH, &app);
        if (render_and_commit(&fb, &display, &app, &font) != 0) {
            font_manager_free_all();
            font_free(&font);
            return 1;
        }
    }

    reading_stats_tick(time(NULL), 0, 0, 0);
    (void)app_persistence_save_app_file(APP_STATE_PATH, &app);
    font_manager_free_all();
    font_free(&font);
    return 0;
}
