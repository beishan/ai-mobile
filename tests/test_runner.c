#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "app/app_state.h"
#include "app/epub_reader.h"
#include "ui/reader_image.h"
#include "app/app_persistence.h"
#include "app/runtime_policy.h"
#include "app/power_policy.h"
#include "app/file_browser.h"
#include "app/reader_library.h"
#include "font/font.h"
#include "gfx/gfx.h"
#include "platform/epd_frame.h"
#include "platform/input_debounce.h"
#include "platform/sdl_display.h"
#include "platform/sim_display.h"
#include "platform/ssd1677.h"
#include "ui/icons.h"
#include "ui/pages.h"

#define ASSERT_TRUE(expr) do { if (!(expr)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); exit(1); } } while (0)
#define ASSERT_EQ_INT(expected, actual) ASSERT_TRUE((expected) == (actual))
#define TEST_STATUS_BAR_HEIGHT 32

static int count_color(const gfx_framebuffer_t *fb, gfx_color_t color) {
    int count = 0;
    for (int y = 0; y < gfx_height(fb); y++) {
        for (int x = 0; x < gfx_width(fb); x++) {
            if (gfx_get_pixel(fb, x, y) == color) {
                count++;
            }
        }
    }
    return count;
}

static int count_color_in_region(const gfx_framebuffer_t *fb, gfx_color_t color, int x, int y, int w, int h) {
    int count = 0;
    for (int py = y; py < y + h; py++) {
        for (int px = x; px < x + w; px++) {
            if (gfx_get_pixel(fb, px, py) == color) {
                count++;
            }
        }
    }
    return count;
}

static int framebuffers_equal(const gfx_framebuffer_t *a, const gfx_framebuffer_t *b) {
    for (int y = 0; y < gfx_height(a); y++) {
        for (int x = 0; x < gfx_width(a); x++) {
            if (gfx_get_pixel(a, x, y) != gfx_get_pixel(b, x, y)) {
                return 0;
            }
        }
    }
    return 1;
}

static int has_solid_black_block(const gfx_framebuffer_t *fb, int x, int y, int w, int h, int block_size) {
    for (int py = y; py <= y + h - block_size; py++) {
        for (int px = x; px <= x + w - block_size; px++) {
            if (count_color_in_region(fb, GFX_BLACK, px, py, block_size, block_size) == block_size * block_size) {
                return 1;
            }
        }
    }
    return 0;
}

static int file_contains(const char *path, const char *needle) {
    FILE *file = fopen(path, "rb");
    char buffer[4096];
    size_t needle_len = strlen(needle);
    size_t carry = 0;
    if (file == NULL) {
        return 0;
    }
    while (!feof(file)) {
        size_t read = fread(buffer + carry, 1, sizeof(buffer) - 1 - carry, file);
        size_t total = carry + read;
        buffer[total] = '\0';
        if (strstr(buffer, needle) != NULL) {
            fclose(file);
            return 1;
        }
        if (needle_len > 1 && total >= needle_len - 1) {
            carry = needle_len - 1;
            memmove(buffer, buffer + total - carry, carry);
        } else {
            carry = total;
        }
    }
    fclose(file);
    return 0;
}

static void local_now_for_test(struct tm *out) {
    time_t now = time(NULL);
    ASSERT_TRUE(out != NULL);
    ASSERT_TRUE(localtime_r(&now, out) != NULL);
}

static void test_framebuffer_has_ssd1677_size(void) {
    gfx_framebuffer_t fb;
    gfx_init(&fb);
    ASSERT_EQ_INT(480, gfx_width(&fb));
    ASSERT_EQ_INT(800, gfx_height(&fb));
}

static void test_set_pixel_clips_out_of_bounds(void) {
    gfx_framebuffer_t fb;
    gfx_init(&fb);
    gfx_clear(&fb, GFX_WHITE);
    gfx_set_pixel(&fb, -1, -1, GFX_BLACK);
    gfx_set_pixel(&fb, 480, 800, GFX_BLACK);
    gfx_set_pixel(&fb, 20, 30, GFX_BLACK);
    ASSERT_EQ_INT(GFX_WHITE, gfx_get_pixel(&fb, 0, 0));
    ASSERT_EQ_INT(GFX_BLACK, gfx_get_pixel(&fb, 20, 30));
}

static void test_rectangles_clip_and_place_black_pixels(void) {
    gfx_framebuffer_t fb;
    gfx_init(&fb);
    gfx_clear(&fb, GFX_WHITE);
    gfx_fill_rect(&fb, 478, 798, 10, 10, GFX_BLACK);
    ASSERT_EQ_INT(GFX_BLACK, gfx_get_pixel(&fb, 479, 799));
    ASSERT_EQ_INT(GFX_WHITE, gfx_get_pixel(&fb, 477, 797));
}

static void test_display_commit_writes_480x800_ppm(void) {
    gfx_framebuffer_t fb;
    sim_display_t display;
    char header[32] = {0};
    FILE *file;

    gfx_init(&fb);
    gfx_set_pixel(&fb, 0, 0, GFX_BLACK);
    sim_display_init(&display, "out/test_frame.ppm");
    ASSERT_EQ_INT(0, sim_display_commit(&display, &fb));
    ASSERT_EQ_INT(1, sim_display_refresh_count(&display));

    file = fopen("out/test_frame.ppm", "rb");
    ASSERT_TRUE(file != NULL);
    ASSERT_TRUE(fread(header, 1, 15, file) > 0);
    fclose(file);
    ASSERT_TRUE(strncmp(header, "P6\n480 800\n255\n", 15) == 0);
}

static void test_epd_frame_pack_is_single_bw_plane(void) {
    gfx_framebuffer_t fb;
    epd_frame_t frame;

    gfx_init(&fb);
    gfx_clear(&fb, GFX_WHITE);
    /* Portrait pixels use the 180-degree SSD1677 native RAM mapping. */
    gfx_set_pixel(&fb, 479, 0, GFX_BLACK);
    gfx_set_pixel(&fb, 479, 7, GFX_BLACK);
    gfx_set_pixel(&fb, 479, 8, GFX_BLACK);

    ASSERT_EQ_INT(0, epd_frame_pack(&fb, &frame));
    ASSERT_EQ_INT(48000, (int)sizeof(frame.bw));
    ASSERT_EQ_INT(0x7e, frame.bw[0]);
    ASSERT_EQ_INT(0x7f, frame.bw[1]);
}

static void test_epd_frame_partial_pack_only_updates_requested_window(void) {
    gfx_framebuffer_t fb;
    epd_frame_t frame;

    gfx_init(&fb);
    gfx_clear(&fb, GFX_WHITE);
    memset(frame.bw, 0xaa, sizeof(frame.bw));
    gfx_set_pixel(&fb, 479, 0, GFX_BLACK);
    gfx_set_pixel(&fb, 479, 7, GFX_BLACK);
    gfx_set_pixel(&fb, 479, 8, GFX_BLACK);

    ASSERT_EQ_INT(0, epd_frame_pack_partial(&fb, &frame, 0, 0, 8, 1));
    ASSERT_EQ_INT(0x7e, frame.bw[0]);
    ASSERT_EQ_INT(0xaa, frame.bw[1]);
    ASSERT_EQ_INT(-1, epd_frame_pack_partial(&fb, &frame, 1, 0, 8, 1));
}

static void test_epd_frame_diff_bounds_merges_changed_bytes(void) {
    epd_frame_t previous;
    epd_frame_t current;
    int x;
    int y;
    int width;
    int height;
    size_t changed_bytes;

    memset(&previous, 0xff, sizeof(previous));
    memset(&current, 0xff, sizeof(current));
    ASSERT_EQ_INT(0, epd_frame_diff_bounds(&previous, &current,
                                          &x, &y, &width, &height,
                                          &changed_bytes));
    ASSERT_EQ_INT(0, (int)changed_bytes);

    current.bw[10 * (SSD1677_PANEL_WIDTH / 8) + 3] = 0x7f;
    current.bw[12 * (SSD1677_PANEL_WIDTH / 8) + 5] = 0xfe;
    ASSERT_EQ_INT(1, epd_frame_diff_bounds(&previous, &current,
                                          &x, &y, &width, &height,
                                          &changed_bytes));
    ASSERT_EQ_INT(24, x);
    ASSERT_EQ_INT(10, y);
    ASSERT_EQ_INT(24, width);
    ASSERT_EQ_INT(3, height);
    ASSERT_EQ_INT(2, (int)changed_bytes);
}

#define SSD1677_TEST_MAX_EVENTS 64

typedef struct {
    char event_type[SSD1677_TEST_MAX_EVENTS];
    uint8_t command[SSD1677_TEST_MAX_EVENTS];
    size_t data_length[SSD1677_TEST_MAX_EVENTS];
    uint8_t first_data[SSD1677_TEST_MAX_EVENTS];
    int event_count;
    int wait_count;
    int delay_count;
} ssd1677_test_io_t;

static int ssd1677_test_command(void *context, uint8_t command) {
    ssd1677_test_io_t *io = (ssd1677_test_io_t *)context;
    ASSERT_TRUE(io->event_count < SSD1677_TEST_MAX_EVENTS);
    io->event_type[io->event_count] = 'C';
    io->command[io->event_count] = command;
    io->event_count++;
    return 0;
}

static int ssd1677_test_data(void *context, const uint8_t *data, size_t length) {
    ssd1677_test_io_t *io = (ssd1677_test_io_t *)context;
    ASSERT_TRUE(io->event_count < SSD1677_TEST_MAX_EVENTS);
    io->event_type[io->event_count] = 'D';
    io->data_length[io->event_count] = length;
    io->first_data[io->event_count] = length > 0 ? data[0] : 0;
    io->event_count++;
    return 0;
}

static int ssd1677_test_wait(void *context, int timeout_ms) {
    ssd1677_test_io_t *io = (ssd1677_test_io_t *)context;
    ASSERT_TRUE(timeout_ms >= 10000);
    io->wait_count++;
    return 0;
}

static void ssd1677_test_delay(void *context, int delay_ms) {
    ssd1677_test_io_t *io = (ssd1677_test_io_t *)context;
    ASSERT_TRUE(delay_ms > 0);
    io->delay_count++;
}

static int ssd1677_test_count_command(const ssd1677_test_io_t *io, uint8_t command) {
    int count = 0;
    for (int i = 0; i < io->event_count; i++) {
        if (io->event_type[i] == 'C' && io->command[i] == command) {
            count++;
        }
    }
    return count;
}

static int ssd1677_test_count_frame_writes(const ssd1677_test_io_t *io) {
    int count = 0;
    for (int i = 0; i < io->event_count; i++) {
        if (io->event_type[i] == 'D' && io->data_length[i] == SSD1677_FRAME_BYTES) {
            count++;
        }
    }
    return count;
}

static int ssd1677_test_count_data_byte(const ssd1677_test_io_t *io, uint8_t value) {
    int count = 0;
    for (int i = 0; i < io->event_count; i++) {
        if (io->event_type[i] == 'D' && io->data_length[i] == 1 &&
            io->first_data[i] == value) {
            count++;
        }
    }
    return count;
}

static void test_ssd1677_full_refresh_and_sleep_sequence(void) {
    ssd1677_test_io_t recorder = {0};
    ssd1677_t controller;
    uint8_t frame[SSD1677_FRAME_BYTES] = {0xff};
    ssd1677_io_t io = {
        .context = &recorder,
        .write_command = ssd1677_test_command,
        .write_data = ssd1677_test_data,
        .wait_busy = ssd1677_test_wait,
        .delay_ms = ssd1677_test_delay
    };

    ASSERT_EQ_INT(0, ssd1677_init(&controller, &io));
    ASSERT_EQ_INT(1, controller.initialized);
    ASSERT_EQ_INT(1, ssd1677_test_count_command(&recorder, 0x12));
    ASSERT_EQ_INT(2, recorder.delay_count);

    ASSERT_EQ_INT(0, ssd1677_present(&controller, frame, sizeof(frame)));
    ASSERT_EQ_INT(1, ssd1677_test_count_command(&recorder, 0x26));
    ASSERT_EQ_INT(1, ssd1677_test_count_command(&recorder, 0x24));
    ASSERT_EQ_INT(2, ssd1677_test_count_frame_writes(&recorder));
    ASSERT_EQ_INT(1, ssd1677_test_count_command(&recorder, 0x20));

    ASSERT_EQ_INT(0, ssd1677_sleep(&controller));
    ASSERT_EQ_INT(1, controller.sleeping);
    ASSERT_EQ_INT(0, controller.initialized);
    ASSERT_EQ_INT(1, ssd1677_test_count_command(&recorder, 0x10));
    ASSERT_EQ_INT(2, ssd1677_test_count_command(&recorder, 0x20));
    ASSERT_EQ_INT(3, recorder.wait_count);
}

static void test_ssd1677_partial_refresh_updates_only_window(void) {
    ssd1677_test_io_t recorder = {0};
    ssd1677_t controller;
    uint8_t frame[SSD1677_FRAME_BYTES] = {0xff};
    ssd1677_io_t io = {
        .context = &recorder,
        .write_command = ssd1677_test_command,
        .write_data = ssd1677_test_data,
        .wait_busy = ssd1677_test_wait,
        .delay_ms = ssd1677_test_delay
    };

    ASSERT_EQ_INT(0, ssd1677_init(&controller, &io));
    recorder.event_count = 0;
    recorder.wait_count = 0;

    ASSERT_EQ_INT(0, ssd1677_present_partial(&controller, frame, sizeof(frame),
                                             16, 20, 16, 2));
    ASSERT_EQ_INT(2, ssd1677_test_count_command(&recorder, 0x24));
    ASSERT_EQ_INT(1, ssd1677_test_count_command(&recorder, 0x26));
    ASSERT_EQ_INT(1, ssd1677_test_count_command(&recorder, 0x20));
    ASSERT_EQ_INT(1, ssd1677_test_count_data_byte(&recorder, 0xfc));
    ASSERT_EQ_INT(0, ssd1677_test_count_frame_writes(&recorder));
    ASSERT_EQ_INT(1, recorder.wait_count);
}

static void test_target_documents_reference_ssd1677_and_no_game_module(void) {
    ASSERT_TRUE(file_contains("requires01.md", "4.26"));
    ASSERT_TRUE(file_contains("requires01.md", "480×800"));
    ASSERT_TRUE(file_contains("requires01.md", "SSD1677"));
    ASSERT_TRUE(file_contains("requires01.md", "黑白显示规范"));
    ASSERT_TRUE(!file_contains("requires01.md", "游戏模块"));
    ASSERT_TRUE(!file_contains("requires01.md", "贪吃蛇"));
    ASSERT_TRUE(file_contains("README.md", "480"));
    ASSERT_TRUE(file_contains("README.md", "800"));
    ASSERT_TRUE(file_contains("README.md", "SSD1677"));
}

static void test_esp_project_targets_ssd1677_bw_panel(void) {
    ASSERT_TRUE(file_contains("platformio.ini", "esp32-n16r8"));
    ASSERT_TRUE(file_contains("platformio.ini", "board = esp32-s3-devkitc-1"));
    ASSERT_TRUE(file_contains("sdkconfig.defaults", "CONFIG_SPIRAM_MODE_OCT=y"));
    ASSERT_TRUE(file_contains("src/platform/esp_board_config.h", "SSD1677"));
    ASSERT_TRUE(file_contains("src/platform/esp_board_config.h", "ESP_EPD_PIN_BUSY 4"));
    ASSERT_TRUE(file_contains("src/platform/esp_board_config.h", "ESP_BATTERY_ADC_GPIO 1"));
    ASSERT_TRUE(file_contains("src/platform/esp_board_config.h", "ESP_EPD_PIN_RST 16"));
    ASSERT_TRUE(file_contains("src/platform/esp_board_config.h", "ESP_EPD_PIN_DC 15"));
    ASSERT_TRUE(file_contains("src/platform/ssd1677.c", "0x24"));
    ASSERT_TRUE(file_contains("src/platform/ssd1677.c", "0x20"));
    ASSERT_TRUE(file_contains("src/platform/ssd1677.c", "0x10"));
    ASSERT_TRUE(file_contains("src/main_esp.c", "MALLOC_CAP_SPIRAM"));
    ASSERT_TRUE(!file_contains("src/main_esp.c", "gfx_framebuffer_t fb;"));
    ASSERT_TRUE(file_contains("src/platform/epd_frame.h", "bw"));
    ASSERT_TRUE(!file_contains("src/platform/epd_frame.h", "red"));
}

static void test_home_has_six_entries_without_about_or_game(void) {
    app_page_t expected[] = {
        APP_PAGE_BOOKSHELF,
        APP_PAGE_FILE_BROWSER,
        APP_PAGE_WEATHER,
        APP_PAGE_CALENDAR,
        APP_PAGE_ENGLISH,
        APP_PAGE_SETTINGS
    };
    for (int i = 0; i < 6; i++) {
        app_state_t app;
        app_init(&app);
        app.home_selection = i;
        app_handle_button(&app, APP_BUTTON_HOME);
        ASSERT_EQ_INT(expected[i], app.page);
    }
    {
        app_state_t app;
        int x;
        int y;
        int width;
        int height;
        app_init(&app);
        app_handle_button(&app, APP_BUTTON_UP);
        ASSERT_EQ_INT(5, app.home_selection);
        ASSERT_EQ_INT(0, ui_home_tile_bounds(5, &x, &y, &width, &height));
        ASSERT_EQ_INT(-1, ui_home_tile_bounds(6, &x, &y, &width, &height));
    }
    ASSERT_TRUE(strcmp("unknown", app_page_name((app_page_t)99)) == 0);
}

static void test_settings_page_selects_items_with_up_down_buttons(void) {
    app_state_t app;
    app_init(&app);
    app.page = APP_PAGE_SETTINGS;

    app_handle_button(&app, APP_BUTTON_DOWN);
    ASSERT_EQ_INT(1, app.settings_selection);
    app_handle_button(&app, APP_BUTTON_UP);
    ASSERT_EQ_INT(0, app.settings_selection);
    app_handle_button(&app, APP_BUTTON_UP);
    ASSERT_EQ_INT(10, app.settings_selection);
    app_handle_button(&app, APP_BUTTON_DOWN);
    ASSERT_EQ_INT(0, app.settings_selection);
    app.settings_selection = APP_SETTINGS_ITEMS_PER_PAGE - 1;
    app_handle_button(&app, APP_BUTTON_DOWN);
    ASSERT_EQ_INT(APP_SETTINGS_ITEMS_PER_PAGE, app.settings_selection);
}

static void test_weather_page_scrolls_while_changing_city(void) {
    app_state_t app;
    app_init(&app);
    app.page = APP_PAGE_WEATHER;

    ASSERT_EQ_INT(0, app.weather_city_index);
    ASSERT_EQ_INT(0, app.weather_scroll);
    app_handle_button(&app, APP_BUTTON_DOWN);
    ASSERT_EQ_INT(1, app.weather_city_index);
    ASSERT_TRUE(app.weather_scroll > 0);
    app_handle_button(&app, APP_BUTTON_UP);
    ASSERT_EQ_INT(0, app.weather_city_index);
    ASSERT_EQ_INT(0, app.weather_scroll);
    app_handle_button(&app, APP_BUTTON_UP);
    ASSERT_EQ_INT(2, app.weather_city_index);
    ASSERT_EQ_INT(0, app.weather_scroll);
}

static void test_home_selection_uses_outline_frame_and_larger_icon(void) {
    gfx_framebuffer_t fb;
    app_state_t app;
    font_t font;

    ASSERT_EQ_INT(1, font_load_default(&font));
    gfx_init(&fb);
    app_init(&app);
    app.page = APP_PAGE_HOME;
    app.home_selection = 0;
    ui_render_page(&fb, &app, &font);

    /* tile 0 sits at (PAGE_MARGIN_X=24, BODY_TOP=40); rounded outline frame
     * around it with a large icon centered inside. */
    ASSERT_EQ_INT(GFX_WHITE, gfx_get_pixel(&fb, 16, 40));   /* outside left of frame */
    ASSERT_EQ_INT(GFX_BLACK, gfx_get_pixel(&fb, 24, 80));   /* left edge of frame */
    ASSERT_EQ_INT(GFX_WHITE, gfx_get_pixel(&fb, 120, 52));  /* inside frame, above icon */
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 80, 64, 72, 72) > 220);
    font_free(&font);
}

static void test_home_icons_use_modern_line_style_without_large_solid_blocks(void) {
    ui_icon_kind_t icons[] = {
        UI_ICON_READER,
        UI_ICON_WEATHER,
        UI_ICON_CALENDAR,
        UI_ICON_ENGLISH,
        UI_ICON_SETTINGS,
        UI_ICON_ABOUT
    };
    for (size_t i = 0; i < sizeof(icons) / sizeof(icons[0]); i++) {
        gfx_framebuffer_t fb;
        gfx_init(&fb);
        ui_draw_icon(&fb, icons[i], 10, 10, 0);
        ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 10, 10, 64, 64) > 120);
        ASSERT_TRUE(!has_solid_black_block(&fb, 10, 10, 64, 64, 14));
    }
}

static void test_home_status_bar_content_is_vertically_centered(void) {
    gfx_framebuffer_t fb;
    app_state_t app;
    font_t font;

    ASSERT_EQ_INT(1, font_load_default(&font));
    gfx_init(&fb);
    app_init(&app);
    app.page = APP_PAGE_HOME;
    ui_render_page(&fb, &app, &font);

    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 8, 6, 180, 1) == 0);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 8, 21, 180, 1) > 0);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 0, 1, GFX_WIDTH, 2) == 0);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 0, 29, GFX_WIDTH, 2) == 0);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 8, 8, 180, 16) > 28);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, GFX_WIDTH - 92, 8, 84, 16) > 28);
    font_free(&font);
}

static void assert_uses_home_status_bar(gfx_framebuffer_t *fb) {
    ASSERT_TRUE(count_color_in_region(fb, GFX_BLACK, 0, 0, GFX_WIDTH, TEST_STATUS_BAR_HEIGHT) < 2500);
    ASSERT_TRUE(count_color_in_region(fb, GFX_BLACK, 8, 6, 180, 20) > 28);
    ASSERT_TRUE(count_color_in_region(fb, GFX_BLACK, GFX_WIDTH - 92, 6, 84, 20) > 28);
}

static void assert_uses_bookshelf_status_bar(gfx_framebuffer_t *fb) {
    ASSERT_TRUE(count_color_in_region(fb, GFX_BLACK, 0, 0, GFX_WIDTH, TEST_STATUS_BAR_HEIGHT) < 1500);
    ASSERT_TRUE(count_color_in_region(fb, GFX_BLACK, 18, 10, 60, 20) > 25);
    ASSERT_TRUE(count_color_in_region(fb, GFX_BLACK, GFX_WIDTH - 94, 8, 86, 20) > 45);
}

static void test_non_reader_pages_use_home_status_bar_style(void) {
    app_page_t pages[] = {
        APP_PAGE_HOME,
        APP_PAGE_BOOKSHELF,
        APP_PAGE_FILE_BROWSER,
        APP_PAGE_READER,
        APP_PAGE_READER_CATALOG,
        APP_PAGE_READER_SETTINGS,
        APP_PAGE_WEATHER,
        APP_PAGE_CALENDAR,
        APP_PAGE_ENGLISH,
        APP_PAGE_SETTINGS,
        APP_PAGE_ABOUT
    };
    font_t font;

    ASSERT_EQ_INT(1, font_load_default(&font));
    for (size_t i = 0; i < sizeof(pages) / sizeof(pages[0]); i++) {
        gfx_framebuffer_t fb;
        app_state_t app;
        gfx_init(&fb);
        app_init(&app);
        app.page = pages[i];
        if (pages[i] == APP_PAGE_READER_CATALOG || pages[i] == APP_PAGE_READER_SETTINGS) {
            app.current_book = 0;
        }
        ui_render_page(&fb, &app, &font);
        assert_uses_home_status_bar(&fb);
    }
    font_free(&font);
}

static void test_header_matches_full_render_without_touching_body(void) {
    static gfx_framebuffer_t incremental, reference;
    app_page_t pages[] = {APP_PAGE_HOME, APP_PAGE_READER, APP_PAGE_BOOKSHELF, APP_PAGE_SETTINGS};
    font_t font;
    ASSERT_EQ_INT(1, font_load_default(&font));
    for (size_t i = 0; i < sizeof(pages) / sizeof(pages[0]); ++i) {
        app_state_t app;
        app_init(&app);
        app.page = pages[i];
        ui_render_page(&incremental, &app, &font);
        app.battery_valid = app.weather_valid = 1;
        app.battery_percent = 89;
        app.weather_temperature = 23;
        strcpy(app.weather_text, "晴");
        int height = ui_render_header(&incremental, &app, &font);
        ASSERT_EQ_INT(app.page == APP_PAGE_HOME ? 169 : 32, height);
        ui_render_page(&reference, &app, &font);
        ASSERT_TRUE(framebuffers_equal(&reference, &incremental));
        gfx_fill_rect(&incremental, 0, height, GFX_WIDTH, GFX_HEIGHT - height, GFX_BLACK);
        app.battery_valid = app.weather_valid = 0;
        ui_render_header(&incremental, &app, &font);
        ui_render_page(&reference, &app, &font);
        ASSERT_EQ_INT(0, memcmp(reference.pixels, incremental.pixels, height * GFX_WIDTH));
        ASSERT_EQ_INT((GFX_HEIGHT - height) * GFX_WIDTH,
                      count_color_in_region(&incremental, GFX_BLACK, 0, height,
                                            GFX_WIDTH, GFX_HEIGHT - height));
    }
    font_free(&font);
}

static void test_reader_uses_unified_status_bar_style(void) {
    gfx_framebuffer_t fb;
    app_state_t app;
    font_t font;

    ASSERT_EQ_INT(1, font_load_default(&font));
    gfx_init(&fb);
    app_init(&app);
    app.page = APP_PAGE_READER;
    ui_render_page(&fb, &app, &font);

    assert_uses_home_status_bar(&fb);
    font_free(&font);
}

static void test_bookshelf_and_reader_keep_progress(void) {
    app_state_t app;
    ASSERT_EQ_INT(0, reader_library_load_book_file(1, "assets/books/auto_page.txt"));
    app_init(&app);
    app.page = APP_PAGE_BOOKSHELF;
    app.bookshelf_selection = 1;
    app_handle_button(&app, APP_BUTTON_HOME);
    ASSERT_EQ_INT(APP_PAGE_READER, app.page);
    ASSERT_EQ_INT(1, app.current_book);
    app_handle_button(&app, APP_BUTTON_DOWN);
    ASSERT_EQ_INT(1, app.book_current_pages[1]);
    app_handle_button(&app, APP_BUTTON_BACK);
    ASSERT_EQ_INT(APP_PAGE_BOOKSHELF, app.page);
    app_handle_button(&app, APP_BUTTON_HOME);
    ASSERT_EQ_INT(1, app.reader_page);
}

static void test_reader_menu_opens_reader_settings_and_applies(void) {
    app_state_t app;
    app_init(&app);
    app.page = APP_PAGE_READER;

    app_handle_button(&app, APP_BUTTON_HOME);
    app_handle_button(&app, APP_BUTTON_DOWN);
    app_handle_button(&app, APP_BUTTON_DOWN);
    app_handle_button(&app, APP_BUTTON_HOME);
    ASSERT_EQ_INT(APP_PAGE_READER_SETTINGS, app.page);
    ASSERT_EQ_INT(0, app.reader_menu_open);

    app_handle_button(&app, APP_BUTTON_BACK);
    ASSERT_EQ_INT(APP_PAGE_READER, app.page);
}

static void test_reader_menu_opens_full_catalog_page_and_selects_chapter(void) {
    app_state_t app;
    app_init(&app);
    app.page = APP_PAGE_READER;

    app_handle_button(&app, APP_BUTTON_HOME);
    app_handle_button(&app, APP_BUTTON_HOME);
    ASSERT_EQ_INT(APP_PAGE_READER_CATALOG, app.page);
    ASSERT_EQ_INT(0, app.reader_menu_open);
    ASSERT_EQ_INT(0, app.reader_catalog_open);

    app_handle_button(&app, APP_BUTTON_DOWN);
    app_handle_button(&app, APP_BUTTON_HOME);
    ASSERT_EQ_INT(APP_PAGE_READER, app.page);
    ASSERT_EQ_INT(reader_library_chapter_page(app.current_book, 1), app.reader_page);
}

static void test_reader_settings_font_row_cycles_external_font_choice(void) {
    app_state_t app;
    font_manager_free_all();
    ASSERT_TRUE(font_manager_load_dir("assets/fonts/external") >= 3);
    app_init(&app);
    app.page = APP_PAGE_READER_SETTINGS;
    app.reader_settings_selection = 1;

    ASSERT_EQ_INT(0, app.reader_font_index);
    app_handle_button(&app, APP_BUTTON_HOME);
    ASSERT_EQ_INT(APP_PAGE_READER_FONT, app.page);
    app_handle_button(&app, APP_BUTTON_DOWN);
    app_handle_button(&app, APP_BUTTON_HOME);
    ASSERT_EQ_INT(1, app.reader_font_index);
    app_handle_button(&app, APP_BUTTON_HOME);
    app_handle_button(&app, APP_BUTTON_DOWN);
    app_handle_button(&app, APP_BUTTON_HOME);
    ASSERT_EQ_INT(2, app.reader_font_index);
    font_manager_free_all();
}

static void test_bookshelf_matches_design2_grid_skeleton(void) {
    gfx_framebuffer_t fb;
    app_state_t app;
    font_t font;

    for (int i = 0; i < APP_BOOK_COUNT; i++) {
        ASSERT_EQ_INT(0, reader_library_load_book_file(i, "assets/books/auto_page.txt"));
    }
    ASSERT_EQ_INT(1, font_load_default(&font));
    gfx_init(&fb);
    app_init(&app);
    app.page = APP_PAGE_BOOKSHELF;
    app.bookshelf_selection = -1;
    ui_render_page(&fb, &app, &font);

    assert_uses_bookshelf_status_bar(&fb);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 20, 42, 440, 12) < 120);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 150, 91, 28, 1) < 3);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 306, 91, 28, 1) < 3);

    /* Three cover columns and three rows move up after removing the toolbar. */
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 24, 58, 124, 170) > 350);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 180, 58, 124, 170) > 350);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 336, 58, 124, 170) > 350);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 24, 282, 124, 170) > 350);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 180, 282, 124, 170) > 350);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 336, 282, 124, 170) > 350);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 24, 505, 124, 160) > 350);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 180, 505, 124, 160) > 350);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 336, 505, 124, 160) > 350);

    /* Bottom pagination/sort strip is fixed like the design. */
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 0, 768, GFX_WIDTH, 1) > 430);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 18, 779, 96, 16) > 40);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 370, 779, 90, 16) > 45);
    font_free(&font);
}

static void test_reader_settings_matches_design2_skeleton(void) {
    gfx_framebuffer_t fb;
    app_state_t app;
    font_t font;

    ASSERT_EQ_INT(1, font_load_default(&font));
    gfx_init(&fb);
    app_init(&app);
    app.page = APP_PAGE_READER_SETTINGS;
    app.reader_margin_index = 1;
    app.reader_indent_enabled = 1;
    app.reader_bold_enabled = 0;
    app.reader_refresh_mode = 0;
    ui_render_page(&fb, &app, &font);

    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 18, 10, 60, 20) > 25);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 190, 50, 120, 42) > 100);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 18, 48, 26, 38) < 10);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 22, 89, 436, 640) > 1200);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 38, 103, 28, 30) > 35);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 132, 172, 246, 2) > 180);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 262, 164, 18, 18) > 120);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 132, 222, 312, 30) > 140);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 210, 362, 64, 92) > 130);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 390, 490, 44, 24) > 500);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 392, 558, 44, 24) > 120);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 392, 558, 18, 18) > 30);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 32, 744, 194, 40) > 180);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 254, 744, 194, 40) > 120);
    font_free(&font);
}

static void test_reader_catalog_matches_design2_skeleton(void) {
    gfx_framebuffer_t fb;
    app_state_t app;
    font_t font;

    ASSERT_EQ_INT(0, reader_library_load_book_file(0, "tests/fixtures/catalog.txt"));
    ASSERT_EQ_INT(1, font_load_default(&font));
    gfx_init(&fb);
    app_init(&app);
    app.page = APP_PAGE_READER_CATALOG;
    app.reader_catalog_selection = 1;
    app.reader_page = reader_library_chapter_page(app.current_book, 1);
    ui_render_page(&fb, &app, &font);

    assert_uses_home_status_bar(&fb);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 40, 34, 360, 260) > 500);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 14, 86, 452, 50) > 220);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 22, 735, 436, 65) > 100);
    font_free(&font);
}

static void test_bookshelf_selection_uses_rounded_outline_frame(void) {
    gfx_framebuffer_t fb;
    app_state_t app;
    font_t font;

    ASSERT_EQ_INT(1, font_load_default(&font));
    gfx_init(&fb);
    app_init(&app);
    app.page = APP_PAGE_BOOKSHELF;
    app.bookshelf_selection = 1;  /* Select second book (card 1) */
    ui_render_page(&fb, &app, &font);

    /* Card 1 is at col=1, row=0 (x=180, y=58, w=124, h=170 cover). */
    /* Outside rounded corner is white */
    ASSERT_EQ_INT(GFX_WHITE, gfx_get_pixel(&fb, 176, 54));  /* outside top-left corner */
    ASSERT_EQ_INT(GFX_WHITE, gfx_get_pixel(&fb, 308, 54));  /* outside top-right corner */
    /* Top border is black (straight part of top edge) */
    ASSERT_EQ_INT(GFX_BLACK, gfx_get_pixel(&fb, 220, 56));  /* inside top border */
    /* Cover area has decorative content (large character) */
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 180, 58, 124, 170) > 350);  /* cover has content */
    /* Card 0 has no selection frame */
    ASSERT_EQ_INT(GFX_WHITE, gfx_get_pixel(&fb, 20, 54));   /* outside card 0 */
    ASSERT_EQ_INT(GFX_WHITE, gfx_get_pixel(&fb, 152, 54));  /* outside card 0 */
    font_free(&font);
}

static void test_reader_library_exposes_books_and_pages(void) {
    char page0_copy[4096];
    ASSERT_EQ_INT(0, reader_library_load_book_file(0, "assets/books/santi.txt"));
    const reader_book_t *book = reader_library_book(0);
    const char *page0 = reader_library_page_text(0, 0);
    snprintf(page0_copy, sizeof(page0_copy), "%s", page0);
    const char *page1 = reader_library_page_text(0, 1);
    const char *missing_book = reader_library_page_text(99, 0);
    const char *missing_page = reader_library_page_text(0, 99);

    ASSERT_EQ_INT(APP_BOOK_COUNT, reader_library_book_count());
    ASSERT_TRUE(book != NULL);
    ASSERT_TRUE(strcmp("santi", book->title) == 0);
    ASSERT_TRUE(strcmp("SD 卡文件", book->author) == 0);
    ASSERT_TRUE(strcmp("TXT", book->file_type) == 0);
    ASSERT_TRUE(reader_library_page_count(0) >= 3);
    ASSERT_TRUE(page0 != NULL);
    ASSERT_TRUE(page1 != NULL);
    ASSERT_TRUE(strstr(page0_copy, "第三章") != NULL);
    ASSERT_TRUE(strcmp(page0_copy, page1) != 0);
    ASSERT_TRUE(missing_book != NULL);
    ASSERT_TRUE(missing_page != NULL);
    ASSERT_TRUE(strcmp("", missing_book) == 0);
    ASSERT_TRUE(strcmp("", missing_page) == 0);
}

static void test_app_init_uses_reader_library_page_counts(void) {
    app_state_t app;
    app_init(&app);
    for (int i = 0; i < APP_BOOK_COUNT; i++) {
        ASSERT_EQ_INT(reader_library_page_count(i), app.book_pages[i]);
    }
}

static void test_reader_library_builds_pages_from_source_text(void) {
    ASSERT_TRUE(reader_library_source_text(0) != NULL);
    ASSERT_TRUE(strstr(reader_library_source_text(0), "assets/books/santi.txt") != NULL);
    ASSERT_EQ_INT(3, reader_library_page_count(0));
    ASSERT_TRUE(strstr(reader_library_page_text(0, 0), "\f") == NULL);
    ASSERT_TRUE(strstr(reader_library_page_text(0, 1), "第二页") != NULL);
    ASSERT_TRUE(strstr(reader_library_page_text(0, 2), "第三页") != NULL);
}

static void test_reader_library_loads_source_text_from_file(void) {
    app_state_t app;
    ASSERT_EQ_INT(0, reader_library_load_book_file(0, "assets/books/santi.txt"));
    ASSERT_EQ_INT(3, reader_library_page_count(0));
    ASSERT_TRUE(strstr(reader_library_source_text(0), "assets/books/santi.txt") != NULL);
    ASSERT_TRUE(strstr(reader_library_page_text(0, 0), "来自文件的第一页") != NULL);
    ASSERT_TRUE(strstr(reader_library_page_text(0, 1), "第二页来自") != NULL);
    ASSERT_TRUE(strstr(reader_library_page_text(0, 2), "第三页用于验证") != NULL);
    app_init(&app);
    ASSERT_EQ_INT(3, app.book_pages[0]);
    ASSERT_EQ_INT(-1, reader_library_load_book_file(0, "assets/books/missing.txt"));
}

static void test_reader_library_auto_paginates_plain_text_file(void) {
    char page0_copy[4096];
    ASSERT_EQ_INT(0, reader_library_load_book_file(1, "assets/books/auto_page.txt"));
    ASSERT_TRUE(strstr(reader_library_source_text(1), "\f") == NULL);
    ASSERT_TRUE(reader_library_page_count(1) > 1);
    snprintf(page0_copy, sizeof(page0_copy), "%s", reader_library_page_text(1, 0));
    ASSERT_TRUE(strlen(page0_copy) < sizeof(page0_copy));
    ASSERT_TRUE(strlen(reader_library_page_text(1, 1)) < 4096);
    ASSERT_TRUE(strstr(page0_copy, "自动分页第一页开始") != NULL);
    ASSERT_TRUE(strlen(reader_library_page_text(1, 1)) > 0);
    ASSERT_TRUE(strcmp(page0_copy, reader_library_page_text(1, 1)) != 0);
    ASSERT_TRUE((reader_library_page_text(1, 1)[0] & 0xc0) != 0x80);
}

static void test_reader_library_loads_epub_metadata_and_text(void) {
    const char *path =
        "assets/books/realbook/我在北京送快递 (胡安焉) (Z-Library).epub";
    const reader_book_t *book;
    ASSERT_EQ_INT(0, reader_library_load_book_file(0, path));
    book = reader_library_book(0);
    ASSERT_TRUE(book != NULL);
    ASSERT_TRUE(strcmp("EPUB", book->file_type) == 0);
    ASSERT_TRUE(strcmp("我在北京送快递", book->title) == 0);
    ASSERT_TRUE(strcmp("胡安焉", book->author) == 0);
    ASSERT_TRUE(reader_library_page_count(0) > 1);
    ASSERT_TRUE(strstr(reader_library_page_text(0, 0), "Cover") != NULL);
    ASSERT_TRUE(reader_library_chapter_count(0) > 2);
    ASSERT_TRUE(epub_images(path, 0, NULL, NULL) > 0);
    unsigned char *data = NULL;
    size_t length = 0;
    ASSERT_TRUE(epub_images(path, 0, &data, &length) > 0 && data && length > 4);
    static gfx_framebuffer_t picture;
    ASSERT_TRUE(!reader_draw_jpeg(&picture, data, 2, 0, GFX_HEIGHT));
#ifdef USE_TURBOJPEG
    ASSERT_TRUE(reader_draw_jpeg(&picture, data, length, 0, GFX_HEIGHT));
    ASSERT_TRUE(memchr(picture.pixels, GFX_BLACK, sizeof(picture.pixels)) != NULL);
#endif
    free(data);
}

static void test_reader_library_loads_external_real_books(void) {
    app_state_t app;
    int txt_index = -1;
    int epub_index = -1;

    ASSERT_TRUE(reader_library_load_external_books() >= 2);
    for (int i = 0; i < reader_library_book_count(); i++) {
        const reader_book_t *book = reader_library_book(i);
        if (book != NULL && strcmp(book->file_type, "TXT") == 0 &&
            strstr(book->title, "全民转职") != NULL) txt_index = i;
        if (book != NULL && strcmp(book->file_type, "EPUB") == 0) epub_index = i;
    }
    ASSERT_TRUE(txt_index >= 0);
    ASSERT_TRUE(epub_index >= 0);
    ASSERT_TRUE(strstr(reader_library_source_text(txt_index), "全民转职") != NULL);
    ASSERT_TRUE(strstr(reader_library_page_text(txt_index, 0), "笔趣阁789提供下载") != NULL);
    ASSERT_TRUE(reader_library_page_count(txt_index) >= 2);
    ASSERT_TRUE(reader_library_page_count(epub_index) >= 2);

    app_init(&app);
    ASSERT_EQ_INT(reader_library_page_count(0), app.book_pages[0]);
    ASSERT_EQ_INT(reader_library_page_count(1), app.book_pages[1]);
    ASSERT_EQ_INT(reader_library_page_count(2), app.book_pages[2]);
}

static void test_file_browser_lists_and_opens_supported_books(void) {
    app_state_t app;
    int txt_index = -1;
    ASSERT_TRUE(file_browser_open("assets/books") > 0);
    ASSERT_TRUE(file_browser_entry(0) != NULL);
    ASSERT_TRUE(file_browser_entry(0)->is_directory);

    app_init(&app);
    ASSERT_TRUE(file_browser_open("assets/books") > 0);
    for (int i = 0; i < file_browser_count(); i++) {
        const file_browser_entry_t *entry = file_browser_entry(i);
        if (entry != NULL && entry->is_text) {
            txt_index = i;
            break;
        }
    }
    ASSERT_TRUE(txt_index >= 0);
    app.page = APP_PAGE_FILE_BROWSER;
    app.file_browser_selection = txt_index;
    app_handle_button(&app, APP_BUTTON_HOME);
    ASSERT_EQ_INT(APP_PAGE_READER, app.page);
    ASSERT_TRUE(reader_library_page_count(0) >= 1);

    ASSERT_TRUE(file_browser_open("assets/books/realbook") > 0);
    {
        int epub_index = -1;
        for (int i = 0; i < file_browser_count(); i++) {
            const file_browser_entry_t *entry = file_browser_entry(i);
            if (entry != NULL && entry->is_epub) { epub_index = i; break; }
        }
        ASSERT_TRUE(epub_index >= 0);
    }
}

static void test_reader_library_loads_supported_book_directory(void) {
    ASSERT_TRUE(reader_library_load_directory("assets/books/realbook") >= 2);
    ASSERT_TRUE(reader_library_page_count(0) >= 1);
    ASSERT_TRUE(reader_library_book(0)->file_type != NULL);
}

static void test_reader_remembers_turn_at_initial_pagination_boundary(void) {
    app_state_t app;
    ASSERT_TRUE(reader_library_load_directory("assets/books/realbook") >= 1);
    app_init(&app);
    app.page = APP_PAGE_READER;
    app.current_book = 0;
    app.reader_page = app.book_pages[0] - 1;
    app.book_current_pages[0] = app.reader_page;
    ASSERT_TRUE(!reader_library_book_layout_complete(0));

    app_handle_button(&app, APP_BUTTON_DOWN);

    ASSERT_EQ_INT(1, app.reader_page_turn_pending);
    ASSERT_EQ_INT(app.book_pages[0] - 1, app.reader_page);
}

static void test_bookshelf_reflects_loaded_realbook_metadata(void) {
    gfx_framebuffer_t before_fb;
    gfx_framebuffer_t after_fb;
    app_state_t app;
    font_t font;

    ASSERT_EQ_INT(1, font_load_default(&font));
    gfx_init(&before_fb);
    app_init(&app);
    app.page = APP_PAGE_BOOKSHELF;
    ui_render_page(&before_fb, &app, &font);

    ASSERT_TRUE(reader_library_load_external_books() >= 2);
    gfx_init(&after_fb);
    app_init(&app);
    app.page = APP_PAGE_BOOKSHELF;
    ui_render_page(&after_fb, &app, &font);

    ASSERT_TRUE(!framebuffers_equal(&before_fb, &after_fb));
    ASSERT_TRUE(count_color_in_region(&after_fb, GFX_BLACK, 24, 230, 124, 28) > 40);
    ASSERT_TRUE(count_color_in_region(&after_fb, GFX_BLACK, 180, 230, 124, 28) > 40);
    font_free(&font);
}

static void test_entrypoints_load_external_books_on_startup(void) {
    ASSERT_TRUE(file_contains("src/main.c", "reader_library_load_external_books"));
    ASSERT_TRUE(file_contains("src/main_sdl.c", "reader_library_load_external_books"));
}

static void test_weather_timeout_releases_sleep_and_defers_retry(void) {
    const int64_t deadline = 20000000;
    weather_wait_t wait = {.deadline_us = deadline};
    ASSERT_TRUE(!weather_wait_expire(&wait, deadline - 1));
    ASSERT_TRUE(!weather_can_schedule(&wait, deadline - 1));
    ASSERT_TRUE(weather_wait_expire(&wait, deadline));
    ASSERT_TRUE(!wait.deadline_us);
    ASSERT_TRUE(!weather_wait_expire(&wait, deadline + 1));
    ASSERT_TRUE(!weather_can_schedule(&wait, deadline + WEATHER_RETRY_US - 1));
    ASSERT_TRUE(weather_can_schedule(&wait, deadline + WEATHER_RETRY_US));
}

static void test_sleep_flush_supersedes_pending_and_failed_saves(void) {
    app_save_queue_t queue = {0};
    app_persisted_state_t state = {0};
    app_persisted_state_t writing;
    int backup;
    state.book_current_pages[0] = 12;
    app_save_submit(&queue, &state, 0);
    state.book_current_pages[0] = 13;
    app_save_submit(&queue, &state, 1);
    ASSERT_TRUE(app_save_take(&queue, &writing, &backup));
    ASSERT_EQ_INT(13, writing.book_current_pages[0]);
    ASSERT_TRUE(backup);
    ASSERT_TRUE(!app_save_take(&queue, &writing, &backup));

    /* A newer page arrives while the previous SD backup is in flight. */
    state.book_current_pages[0] = 14;
    app_save_submit(&queue, &state, 0);
    app_save_retry(&queue, backup);
    ASSERT_TRUE(app_save_take(&queue, &writing, &backup));
    ASSERT_EQ_INT(14, writing.book_current_pages[0]);
    ASSERT_TRUE(backup);
    ASSERT_TRUE(!app_save_take(&queue, &writing, &backup));
}

static void test_index_completion_preserves_live_settings(void) {
    app_state_t app;
    app_persisted_state_t before = {0};
    app_init(&app);
    app.current_book = app.recent_book = 1;
    app.book_current_pages[1] = app.book_bookmark_pages[1] = 1;
    app_persistence_capture(&app, &before);
    app_persisted_state_t during = before;
    app.book_current_pages[1] = 0;
    app.book_bookmark_pages[1] = -1;
    app.power_saving_enabled = !before.power_saving_enabled;
    app.weather_city_index = (before.weather_city_index + 1) % 3;
    app.wifi_connected = !before.wifi_connected;
    app_persistence_capture_settings(&app, &during);
    ASSERT_EQ_INT(1, during.book_current_pages[1]);
    ASSERT_EQ_INT(1, during.book_bookmark_pages[1]);
    ASSERT_EQ_INT(app.power_saving_enabled, during.power_saving_enabled);
    /* The book now at slot 1 was previously saved at slot 0. */
    ASSERT_TRUE(before.book_ids[1] != 0 && before.book_ids[1] != before.book_ids[0]);
    before.book_ids[0] = before.book_ids[1];
    before.book_ids[1] = 0;
    before.current_book = before.recent_book = 0;
    before.book_current_pages[0] = before.book_bookmark_pages[0] = 1;
    before.book_current_pages[1] = 0;
    before.book_bookmark_pages[1] = -1;
    ASSERT_EQ_INT(0, app_persistence_apply_progress(&app, &before));
    ASSERT_EQ_INT(1, app.current_book);
    ASSERT_EQ_INT(1, app.recent_book);
    ASSERT_EQ_INT(1, app.reader_page);
    ASSERT_EQ_INT(1, app.book_bookmark_pages[1]);
    ASSERT_EQ_INT(during.power_saving_enabled, app.power_saving_enabled);
    ASSERT_EQ_INT(during.weather_city_index, app.weather_city_index);
    ASSERT_EQ_INT(during.wifi_connected, app.wifi_connected);
}

static void test_app_persistence_round_trips_reader_progress_and_settings(void) {
    app_state_t app;
    app_state_t restored;
    app_persisted_state_t snapshot;
    app_persisted_state_t decoded;
    char encoded[APP_PERSISTENCE_TEXT_MAX];

    app_init(&app);
    app.current_book = 1;
    app.recent_book = 1;
    app.book_current_pages[0] = 1;
    app.book_current_pages[1] = 1;
    app.book_current_pages[2] = 1;
    app.book_bookmark_pages[0] = -1;
    app.book_bookmark_pages[1] = 1;
    app.book_bookmark_pages[2] = 1;
    app.reader_page = 1;
    app.font_size_index = 4;
    app.line_spacing_index = 3;
    app.wifi_connected = 0;
    app.weather_city_index = 2;
    app.power_saving_enabled = 0;

    app_persistence_capture(&app, &snapshot);
    ASSERT_EQ_INT(0, app_persistence_encode(&snapshot, encoded, sizeof(encoded)));
    ASSERT_EQ_INT(0, app_persistence_decode(encoded, &decoded));

    app_init(&restored);
    app_persistence_apply(&restored, &decoded);

    ASSERT_EQ_INT(1, restored.current_book);
    ASSERT_EQ_INT(1, restored.recent_book);
    ASSERT_EQ_INT(1, restored.book_current_pages[0]);
    ASSERT_EQ_INT(1, restored.book_current_pages[1]);
    ASSERT_EQ_INT(1, restored.book_current_pages[2]);
    ASSERT_EQ_INT(-1, restored.book_bookmark_pages[0]);
    ASSERT_EQ_INT(1, restored.book_bookmark_pages[1]);
    ASSERT_EQ_INT(1, restored.book_bookmark_pages[2]);
    ASSERT_EQ_INT(1, restored.reader_page);
    ASSERT_EQ_INT(4, restored.font_size_index);
    ASSERT_EQ_INT(3, restored.line_spacing_index);
    ASSERT_EQ_INT(0, restored.wifi_connected);
    ASSERT_EQ_INT(2, restored.weather_city_index);
    ASSERT_EQ_INT(0, restored.power_saving_enabled);
}

static void test_app_persistence_clamps_restored_values_to_current_limits(void) {
    app_state_t app;
    app_persisted_state_t snapshot = {
        .version = APP_PERSISTENCE_VERSION,
        .current_book = 99,
        .recent_book = 99,
        .book_current_pages = {99, -5, 99},
        .book_bookmark_pages = {99, -5, 99},
        .font_size_index = 99,
        .line_spacing_index = -5,
        .wifi_connected = 7,
        .weather_city_index = -5,
        .power_saving_enabled = -2
    };

    app_init(&app);
    app_persistence_apply(&app, &snapshot);

    ASSERT_EQ_INT(0, app.current_book);
    ASSERT_EQ_INT(-1, app.recent_book);
    ASSERT_EQ_INT(app.book_pages[0] - 1, app.book_current_pages[0]);
    ASSERT_EQ_INT(0, app.book_current_pages[1]);
    ASSERT_EQ_INT(app.book_pages[2] - 1, app.book_current_pages[2]);
    ASSERT_EQ_INT(app.book_pages[0] - 1, app.book_bookmark_pages[0]);
    ASSERT_EQ_INT(-1, app.book_bookmark_pages[1]);
    ASSERT_EQ_INT(app.book_pages[2] - 1, app.book_bookmark_pages[2]);
    ASSERT_EQ_INT(app.book_current_pages[0], app.reader_page);
    ASSERT_EQ_INT(4, app.font_size_index);
    ASSERT_EQ_INT(0, app.line_spacing_index);
    ASSERT_EQ_INT(1, app.wifi_connected);
    ASSERT_EQ_INT(0, app.weather_city_index);
    ASSERT_EQ_INT(0, app.power_saving_enabled);
}

static void test_app_persistence_rejects_malformed_payloads(void) {
    app_persisted_state_t decoded;
    ASSERT_EQ_INT(-1, app_persistence_decode("not a persisted app state", &decoded));
    ASSERT_EQ_INT(-1, app_persistence_decode("AIPERSIST 99\n", &decoded));
}

static void test_app_persistence_saves_and_loads_text_file(void) {
    app_persisted_state_t snapshot = {
        .version = APP_PERSISTENCE_VERSION,
        .current_book = 2,
        .recent_book = 2,
        .book_current_pages = {1, 0, 2},
        .book_bookmark_pages = {-1, 0, 2},
        .font_size_index = 3,
        .line_spacing_index = 1,
        .wifi_connected = 1,
        .weather_city_index = 2,
        .power_saving_enabled = 0
    };
    app_persisted_state_t loaded;

    ASSERT_EQ_INT(0, app_persistence_save_file("out/test_app_state.txt", &snapshot));
    ASSERT_EQ_INT(0, app_persistence_load_file("out/test_app_state.txt", &loaded));
    ASSERT_EQ_INT(2, loaded.current_book);
    ASSERT_EQ_INT(2, loaded.recent_book);
    ASSERT_EQ_INT(1, loaded.book_current_pages[0]);
    ASSERT_EQ_INT(2, loaded.book_current_pages[2]);
    ASSERT_EQ_INT(-1, loaded.book_bookmark_pages[0]);
    ASSERT_EQ_INT(2, loaded.book_bookmark_pages[2]);
    ASSERT_EQ_INT(3, loaded.font_size_index);
    ASSERT_EQ_INT(1, loaded.line_spacing_index);
    ASSERT_EQ_INT(1, loaded.wifi_connected);
    ASSERT_EQ_INT(2, loaded.weather_city_index);
    ASSERT_EQ_INT(0, loaded.power_saving_enabled);
    ASSERT_EQ_INT(-1, app_persistence_load_file("out/missing_app_state.txt", &loaded));
}

static void test_app_persistence_saves_and_loads_app_state_file(void) {
    app_state_t app;
    app_state_t restored;

    app_init(&app);
    app.current_book = 1;
    app.recent_book = 1;
    app.book_current_pages[1] = 1;
    app.book_bookmark_pages[1] = 1;
    app.reader_page = 1;
    app.font_size_index = 4;
    app.line_spacing_index = 3;
    app.wifi_connected = 0;
    app.weather_city_index = 2;
    app.power_saving_enabled = 0;

    ASSERT_EQ_INT(0, app_persistence_save_app_file("out/test_live_app_state.txt", &app));

    app_init(&restored);
    ASSERT_EQ_INT(0, app_persistence_load_app_file("out/test_live_app_state.txt", &restored));
    ASSERT_EQ_INT(1, restored.current_book);
    ASSERT_EQ_INT(1, restored.recent_book);
    ASSERT_EQ_INT(1, restored.book_current_pages[1]);
    ASSERT_EQ_INT(1, restored.book_bookmark_pages[1]);
    ASSERT_EQ_INT(1, restored.reader_page);
    ASSERT_EQ_INT(4, restored.font_size_index);
    ASSERT_EQ_INT(3, restored.line_spacing_index);
    ASSERT_EQ_INT(0, restored.wifi_connected);
    ASSERT_EQ_INT(2, restored.weather_city_index);
    ASSERT_EQ_INT(0, restored.power_saving_enabled);
}

static void test_app_persistence_nvs_backend_is_stubbed_on_host(void) {
    app_persisted_state_t snapshot = {0};
    ASSERT_EQ_INT(-1, app_persistence_save_nvs("reader", "app_state", &snapshot));
    ASSERT_EQ_INT(-1, app_persistence_load_nvs("reader", "app_state", &snapshot));
}

static void test_esp_firmware_wires_app_persistence_to_nvs(void) {
    ASSERT_TRUE(file_contains("src/main_esp.c", "nvs_flash_init"));
    ASSERT_TRUE(file_contains("src/platform/esp_state_store.c", "app_persistence_load_nvs"));
    ASSERT_TRUE(file_contains("src/platform/esp_state_store.c", "app_persistence_save_nvs"));
    ASSERT_TRUE(file_contains("src/CMakeLists.txt", "nvs_flash"));
}

static void test_esp_input_wires_button_debounce(void) {
    ASSERT_TRUE(file_contains("src/platform/esp_board_config.h", "ESP_BUTTON_DEBOUNCE_MS 40"));
    ASSERT_TRUE(file_contains("src/platform/esp_board_config.h", "ESP_BUTTON_LONG_PRESS_MS 1200"));
    ASSERT_TRUE(file_contains("src/platform/esp_input.c", "input_debounce_update"));
    ASSERT_TRUE(file_contains("src/platform/esp_input.c", "event=LONG_PRESS"));
    ASSERT_TRUE(file_contains("src/platform/esp_input.c", "PRESSED"));
    ASSERT_TRUE(file_contains("src/platform/esp_input.c", "RELEASED"));
    ASSERT_TRUE(file_contains("src/platform/esp_input.c", "APP_BUTTON_POWER_LONG"));
    ASSERT_TRUE(file_contains("src/platform/esp_input.c", "APP_BUTTON_BACK"));
    ASSERT_TRUE(file_contains("src/platform/esp_input.c", "xQueueSend"));
    ASSERT_TRUE(file_contains("src/platform/esp_input.c", "xTaskCreate"));
    ASSERT_TRUE(file_contains("src/platform/esp_board_config.h", "ESP_BUTTON_PIN_BACK 42"));
    ASSERT_TRUE(file_contains("src/main_esp.c", "esp_display_sleep"));
    ASSERT_TRUE(file_contains("src/CMakeLists.txt", "platform/input_debounce.c"));
}

static void test_esp_power_saving_controls_runtime_services(void) {
    ASSERT_TRUE(file_contains("sdkconfig.defaults", "CONFIG_PM_ENABLE=y"));
    ASSERT_TRUE(file_contains("sdkconfig.defaults", "CONFIG_FREERTOS_USE_TICKLESS_IDLE=y"));
    ASSERT_TRUE(file_contains("src/platform/esp_power.c", "esp_pm_configure"));
    ASSERT_TRUE(file_contains("src/platform/esp_power.c", "esp_light_sleep_start"));
    ASSERT_TRUE(file_contains("src/platform/esp_power.c", "gpio_wakeup_enable"));
    ASSERT_TRUE(file_contains("src/platform/esp_time_sync.c", "esp_time_sync_stop"));
    ASSERT_TRUE(file_contains("src/platform/esp_time_sync.c", "esp_wifi_stop"));
    ASSERT_TRUE(file_contains("src/platform/esp_web_admin.c", "esp_web_admin_stop"));
    app_state_t app = {.page = APP_PAGE_READER, .power_saving_enabled = 1,
                       .battery_valid = 1, .battery_percent = 16};
    ASSERT_EQ_INT(30000, POWER_IDLE_SLEEP_MS);
    ASSERT_EQ_INT(1, app_display_energy_level(&app));
    ASSERT_TRUE(!clock_refresh_due(&app, 9) && clock_refresh_due(&app, 10));
    app.battery_percent = 15;
    ASSERT_EQ_INT(2, app_display_energy_level(&app));
    ASSERT_TRUE(!clock_refresh_due(&app, 10) && clock_refresh_due(&app, 30));
    app.page = APP_PAGE_HOME;
    ASSERT_TRUE(clock_refresh_due(&app, 1));
    app.page = APP_PAGE_READER;
    app.power_saving_enabled = 0;
    ASSERT_EQ_INT(0, app_display_energy_level(&app));
    ASSERT_TRUE(clock_refresh_due(&app, 1) && !clock_refresh_due(&app, -1));
}

static void test_web_book_upload_refreshes_supported_library(void) {
    ASSERT_TRUE(file_contains("src/web/admin.html", ".txt,.epub"));
    ASSERT_TRUE(file_contains("src/web/admin.html", "new TextEncoder()"));
    ASSERT_TRUE(file_contains("src/platform/esp_web_admin.c", "safe_filename(name, \".epub\")"));
    ASSERT_TRUE(file_contains("src/platform/esp_web_admin.c", "STORAGE_IO_FOREGROUND"));
    ASSERT_TRUE(file_contains("src/platform/esp_web_admin.c", "mark_books_changed"));
    ASSERT_TRUE(file_contains("src/main_esp.c", "esp_web_admin_take_books_changed"));
    ASSERT_TRUE(file_contains("src/main_esp.c", "esp_reader_index(&app)"));
    ASSERT_TRUE(file_contains("src/platform/esp_web_admin.c",
                              "HTTP_UPLOAD_BUFFER_SIZE (16 * 1024)"));
    ASSERT_TRUE(file_contains("src/platform/esp_web_admin.c",
                              "malloc(HTTP_UPLOAD_BUFFER_SIZE)"));
    ASSERT_TRUE(file_contains("src/platform/esp_board_config.h",
                              "ESP_SD_SPI_HZ_KHZ 20000"));
}

static void test_sdl_key_mapping_for_core_buttons(void) {
    ASSERT_EQ_INT(APP_BUTTON_UP, sdl_display_button_from_key(SDLK_UP));
    ASSERT_EQ_INT(APP_BUTTON_DOWN, sdl_display_button_from_key(SDLK_s));
    ASSERT_EQ_INT(APP_BUTTON_HOME, sdl_display_button_from_key(SDLK_RETURN));
    ASSERT_EQ_INT(APP_BUTTON_POWER, sdl_display_button_from_key(SDLK_BACKSPACE));
    ASSERT_EQ_INT(APP_BUTTON_BACK, sdl_display_button_from_key(SDLK_ESCAPE));
}

static void test_back_button_returns_to_parent_page(void) {
    app_state_t app;
    app_init(&app);

    app.page = APP_PAGE_READER;
    app.reader_menu_open = 1;
    app_handle_button(&app, APP_BUTTON_BACK);
    ASSERT_EQ_INT(APP_PAGE_READER, app.page);
    ASSERT_EQ_INT(0, app.reader_menu_open);

    app_handle_button(&app, APP_BUTTON_BACK);
    ASSERT_EQ_INT(APP_PAGE_BOOKSHELF, app.page);
    app_handle_button(&app, APP_BUTTON_BACK);
    ASSERT_EQ_INT(APP_PAGE_HOME, app.page);

    app.page = APP_PAGE_READER_CATALOG;
    app_handle_button(&app, APP_BUTTON_BACK);
    ASSERT_EQ_INT(APP_PAGE_READER, app.page);
}

static void test_input_debounce_emits_once_after_stable_press(void) {
    input_debounce_t debounce;
    input_debounce_init(&debounce, 3);

    ASSERT_EQ_INT(0, input_debounce_update(&debounce, 1));
    ASSERT_EQ_INT(0, input_debounce_update(&debounce, 0));
    ASSERT_EQ_INT(0, input_debounce_update(&debounce, 1));
    ASSERT_EQ_INT(0, input_debounce_update(&debounce, 1));
    ASSERT_EQ_INT(1, input_debounce_update(&debounce, 1));
    ASSERT_EQ_INT(0, input_debounce_update(&debounce, 1));
    ASSERT_EQ_INT(0, input_debounce_update(&debounce, 1));
}

static void test_input_debounce_rearms_after_stable_release(void) {
    input_debounce_t debounce;
    input_debounce_init(&debounce, 2);

    ASSERT_EQ_INT(0, input_debounce_update(&debounce, 1));
    ASSERT_EQ_INT(1, input_debounce_update(&debounce, 1));
    ASSERT_EQ_INT(0, input_debounce_update(&debounce, 0));
    ASSERT_EQ_INT(0, input_debounce_update(&debounce, 1));
    ASSERT_EQ_INT(0, input_debounce_update(&debounce, 1));
    ASSERT_EQ_INT(0, input_debounce_update(&debounce, 0));
    ASSERT_EQ_INT(0, input_debounce_update(&debounce, 0));
    ASSERT_EQ_INT(0, input_debounce_update(&debounce, 1));
    ASSERT_EQ_INT(1, input_debounce_update(&debounce, 1));
}

static void test_input_debounce_short_press_emits_on_release(void) {
    input_debounce_t debounce;
    input_debounce_init(&debounce, 2);

    ASSERT_EQ_INT(INPUT_DEBOUNCE_NONE, input_debounce_update_hold(&debounce, 1, 5));
    ASSERT_EQ_INT(INPUT_DEBOUNCE_NONE, input_debounce_update_hold(&debounce, 1, 5));
    ASSERT_EQ_INT(INPUT_DEBOUNCE_NONE, input_debounce_update_hold(&debounce, 0, 5));
    ASSERT_EQ_INT(INPUT_DEBOUNCE_SHORT_PRESS, input_debounce_update_hold(&debounce, 0, 5));
}

static void test_input_debounce_long_press_emits_once_while_held(void) {
    input_debounce_t debounce;
    input_debounce_init(&debounce, 2);

    ASSERT_EQ_INT(INPUT_DEBOUNCE_NONE, input_debounce_update_hold(&debounce, 1, 3));
    ASSERT_EQ_INT(INPUT_DEBOUNCE_NONE, input_debounce_update_hold(&debounce, 1, 3));
    ASSERT_EQ_INT(INPUT_DEBOUNCE_LONG_PRESS, input_debounce_update_hold(&debounce, 1, 3));
    ASSERT_EQ_INT(INPUT_DEBOUNCE_NONE, input_debounce_update_hold(&debounce, 1, 3));
    ASSERT_EQ_INT(INPUT_DEBOUNCE_NONE, input_debounce_update_hold(&debounce, 0, 3));
    ASSERT_EQ_INT(INPUT_DEBOUNCE_NONE, input_debounce_update_hold(&debounce, 0, 3));
}

static void test_icons_draw_black_pixels_only(void) {
    gfx_framebuffer_t fb;
    gfx_init(&fb);
    ui_draw_icon(&fb, UI_ICON_READER, 10, 10, 0);
    ui_draw_icon(&fb, UI_ICON_WEATHER, 70, 10, 0);
    ui_draw_icon(&fb, UI_ICON_CALENDAR, 130, 10, 0);
    ASSERT_TRUE(count_color(&fb, GFX_BLACK) > 100);
}

static void test_primary_pages_render_nonblank(void) {
    gfx_framebuffer_t fb;
    app_state_t app;
    font_t font;
    app_page_t pages[] = {
        APP_PAGE_HOME,
        APP_PAGE_BOOKSHELF,
        APP_PAGE_FILE_BROWSER,
        APP_PAGE_READER,
        APP_PAGE_READER_CATALOG,
        APP_PAGE_WEATHER,
        APP_PAGE_CALENDAR,
        APP_PAGE_ENGLISH,
        APP_PAGE_SETTINGS,
        APP_PAGE_ABOUT
    };
    ASSERT_EQ_INT(1, font_load_default(&font));
    app_init(&app);
    for (size_t i = 0; i < sizeof(pages) / sizeof(pages[0]); i++) {
        gfx_init(&fb);
        app.page = pages[i];
        ui_render_page(&fb, &app, &font);
        ASSERT_TRUE(count_color(&fb, GFX_BLACK) > 50);
    }
    font_free(&font);
}

static void test_reader_body_renders_text_in_content_area(void) {
    gfx_framebuffer_t fb;
    app_state_t app;
    font_t font;

    ASSERT_EQ_INT(1, font_load_default(&font));
    gfx_init(&fb);
    app_init(&app);
    app.page = APP_PAGE_READER;
    app.reader_page = 0;
    ui_render_page(&fb, &app, &font);

    /* The reader renders body text in the expanded content area (24, 48, 432, 696). */
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 40, 60, 400, 600) > 0);
    font_free(&font);
}

static void test_reader_main_matches_design_skeleton(void) {
    gfx_framebuffer_t fb;
    app_state_t app;
    font_t font;

    ASSERT_EQ_INT(1, font_load_default(&font));
    gfx_init(&fb);
    app_init(&app);
    app.page = APP_PAGE_READER;
    app.current_book = 0;
    app.reader_page = 0;
    ui_render_page(&fb, &app, &font);

    /* Reader uses the unified white status bar. */
    assert_uses_home_status_bar(&fb);

    /* Reader chrome keeps only status bar and body content; no duplicate book/chapter headings. */
    ASSERT_TRUE(!file_contains("src/ui/page_reader.c", "breadcrumb"));
    ASSERT_TRUE(!file_contains("src/ui/page_reader.c", "font_draw_text_builtin(36, fb, 28, 132"));

    /* Body text starts near the top of the reading area. */
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 58, 70, 360, 130) > 160);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 0, 120, 24, 620) < 20);

    /* Bottom progress rule plus left and right footer text. */
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 20, 770, 440, 1) > 400);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 28, 781, 58, 14) > 40);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 28, 774, 58, 6) < 8);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 285, 781, 170, 14) > 55);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 28, 796, 72, 3) < 8);
    ASSERT_TRUE(!file_contains("src/ui/page_reader.c", "font_draw_text_builtin(20, fb, 28, 779"));
    font_free(&font);
}

static void test_settings_page_matches_design_skeleton(void) {
    gfx_framebuffer_t fb;
    app_state_t app;
    font_t font;

    ASSERT_EQ_INT(1, font_load_default(&font));
    gfx_init(&fb);
    app_init(&app);
    app.page = APP_PAGE_SETTINGS;
    app.wifi_connected = 1;
    app.weather_city_index = 2;
    app.power_saving_enabled = 1;
    ui_render_page(&fb, &app, &font);

    assert_uses_home_status_bar(&fb);

    /* Large title starts near x=30,y=80 and leaves the right side open. */
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 30, 78, 190, 48) > 180);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 300, 78, 140, 48) < 40);

    /* First group box uses looser row height and spacing. */
    ASSERT_EQ_INT(GFX_BLACK, gfx_get_pixel(&fb, 34, 184));
    ASSERT_EQ_INT(GFX_BLACK, gfx_get_pixel(&fb, 447, 184));
    ASSERT_EQ_INT(GFX_BLACK, gfx_get_pixel(&fb, 34, 295));
    ASSERT_EQ_INT(GFX_BLACK, gfx_get_pixel(&fb, 447, 295));
    ASSERT_EQ_INT(GFX_BLACK, gfx_get_pixel(&fb, 34, 240));
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 42, 195, 46, 40) > 45);

    /* Power-saving row has a filled pill switch with a white knob, like the design. */
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 370, 560, 46, 24) > 500);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_WHITE, 394, 562, 20, 20) > 160);

    /* The next group belongs only on the second settings page. */
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 27, 724, 428, 56) == 0);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 30, 790, 180, 10) < 40);
    font_free(&font);
}

static void test_settings_render_uses_fixed_pages_below_status_bar(void) {
    gfx_framebuffer_t top_fb;
    gfx_framebuffer_t second_page_fb;
    app_state_t app;
    font_t font;

    ASSERT_EQ_INT(1, font_load_default(&font));
    gfx_init(&top_fb);
    gfx_init(&second_page_fb);
    app_init(&app);
    app.page = APP_PAGE_SETTINGS;
    ui_render_page(&top_fb, &app, &font);

    app.settings_selection = APP_SETTINGS_ITEMS_PER_PAGE;
    ui_render_page(&second_page_fb, &app, &font);

    assert_uses_home_status_bar(&second_page_fb);
    ASSERT_TRUE(!framebuffers_equal(&top_fb, &second_page_fb));
    ASSERT_TRUE(count_color_in_region(&top_fb, GFX_BLACK, 30, 78, 190, 48) > 120);
    ASSERT_TRUE(count_color_in_region(&second_page_fb, GFX_BLACK, 30, 150, 190, 80) > 120);
    font_free(&font);
}

static void assert_font_contains_text(const font_face_t *face, const char *text) {
    const unsigned char *cursor = (const unsigned char *)text;
    while (cursor != NULL && *cursor != '\0') {
        uint32_t cp;
        ASSERT_TRUE(font_decode_utf8(&cursor, &cp));
        ASSERT_TRUE(font_find_glyph(face, cp) != NULL);
    }
}

static void test_settings_builtin_font_contains_all_labels(void) {
    const char *labels[] = {
        "09:41  晴 26C86%",
        "系统设置",
        "网络与连接",
        "Wi-Fi",
        "已连接 Reader_5G",
        "未连接",
        "蓝牙",
        "已关闭",
        "系统与时间",
        "天气城市",
        "杭州市",
        "时间同步",
        "已同步 09:41",
        "电源与性能",
        "电池节能模式",
        "存储空间",
        "已使用 12.6GB / 32GB",
        "内容与服务",
        "字典管理",
        "已安装 3 个字典",
        "关于与更新",
        "关于设备",
        "型号 Reader X",
        "软件更新",
        "当前版本 1.2.0",
        "20%"
    };
    const font_face_t *faces[] = {
        font_get_face(FONT_SIZE_14),
        font_get_face(FONT_SIZE_18),
        font_get_face(FONT_SIZE_20),
        font_get_face(FONT_SIZE_24)
    };

    for (size_t f = 0; f < sizeof(faces) / sizeof(faces[0]); f++) {
        for (size_t i = 0; i < sizeof(labels) / sizeof(labels[0]); i++) {
            assert_font_contains_text(faces[f], labels[i]);
        }
    }
}

static void test_reader_settings_builtin_font_contains_all_labels(void) {
    const char *labels[] = {
        "阅读设置",
        "排版设置",
        "字号",
        "大黑正圆更纱唐美",
        "行距",
        "紧凑适中宽松",
        "页边距",
        "窄适中宽自定义",
        "段首缩进",
        "每段首行自动缩进两个字符",
        "加粗",
        "启用后正文将以加粗字体显示",
        "翻页动画",
        "仿真",
        "刷新模式",
        "普通快速极速",
        "恢复默认",
        "应用"
    };
    const font_face_t *faces[] = {
        font_get_face(FONT_SIZE_14),
        font_get_face(FONT_SIZE_16),
        font_get_face(FONT_SIZE_18),
        font_get_face(FONT_SIZE_20),
        font_get_face(FONT_SIZE_24)
    };

    for (size_t f = 0; f < sizeof(faces) / sizeof(faces[0]); f++) {
        for (size_t i = 0; i < sizeof(labels) / sizeof(labels[0]); i++) {
            assert_font_contains_text(faces[f], labels[i]);
        }
    }
}

static void test_reader_catalog_builtin_font_contains_all_labels(void) {
    const char *labels[] = {
        "目录",
        "共3部",
        "本章进度  16%",
        "全民转职：修仙者废？看我一剑开仙门！"
    };
    const font_face_t *faces[] = {
        font_get_face(FONT_SIZE_16),
        font_get_face(FONT_SIZE_18),
        font_get_face(FONT_SIZE_20),
        font_get_face(FONT_SIZE_24)
    };

    for (size_t f = 0; f < sizeof(faces) / sizeof(faces[0]); f++) {
        for (size_t i = 0; i < sizeof(labels) / sizeof(labels[0]); i++) {
            assert_font_contains_text(faces[f], labels[i]);
        }
    }
}

static void test_bookshelf_builtin_font_contains_realbook_labels(void) {
    const char *labels[] = {
        "全民转职：修仙者废？",
        "混沌天帝诀",
        "本地书籍"
    };
    const font_face_t *faces[] = {
        font_get_face(FONT_SIZE_14),
        font_get_face(FONT_SIZE_18),
        font_get_face(FONT_SIZE_20),
        font_get_face(FONT_SIZE_24)
    };

    for (size_t f = 0; f < sizeof(faces) / sizeof(faces[0]); f++) {
        for (size_t i = 0; i < sizeof(labels) / sizeof(labels[0]); i++) {
            assert_font_contains_text(faces[f], labels[i]);
        }
    }
}

static void test_weather_builtin_font_contains_all_labels(void) {
    const char *labels[] = {
        "北京市上海市广州市",
        "晴多云小雨",
        "更新于 10:30",
        "空气质量",
        "良",
        "湿度 32%   |   北风 2级",
        "东风南风",
        "5日预报",
        "05/20",
        "今天明天周四周五周六",
        "26C / 14C",
        "今日建议",
        "穿衣出行紫外线",
        "薄外套适宜中等",
        "早晚微凉 建议",
        "搭配薄外套",
        "天气良好 适宜",
        "外出请做好防晒",
        "措施",
        "— 1 / 1 —"
    };
    const font_face_t *faces[] = {
        font_get_face(FONT_SIZE_14),
        font_get_face(FONT_SIZE_18),
        font_get_face(FONT_SIZE_20),
        font_get_face(FONT_SIZE_24)
    };

    for (size_t f = 0; f < sizeof(faces) / sizeof(faces[0]); f++) {
        for (size_t i = 0; i < sizeof(labels) / sizeof(labels[0]); i++) {
            assert_font_contains_text(faces[f], labels[i]);
        }
    }
}

static void test_calendar_builtin_font_contains_all_labels(void) {
    const char *labels[] = {
        "日历",
        "2026年5月",
        "一二三四五六日",
        "劳动节青年节立夏小满儿童节芒种",
        "初十十一十二十三十四十五十六十七十八十九二十廿一廿二廿三廿四廿五廿六廿七廿八廿九三十",
        "阳历 2026年5月21日 星期四",
        "农历 四月初四 丙午年 癸巳月 乙卯日",
        "宜读书学习写作订计划旅行散步",
        "忌搬家动土嫁娶安葬诉讼争吵",
        "今日事件",
        "09:00–10:30 读书计划：《时间简史》第三章",
        "19:30–20:30 英语复习：Unit 5 词汇与语法",
        "左右滑动切换月份"
    };
    const font_face_t *faces[] = {
        font_get_face(FONT_SIZE_12),
        font_get_face(FONT_SIZE_14),
        font_get_face(FONT_SIZE_16),
        font_get_face(FONT_SIZE_18),
        font_get_face(FONT_SIZE_20),
        font_get_face(FONT_SIZE_24)
    };

    for (size_t f = 0; f < sizeof(faces) / sizeof(faces[0]); f++) {
        for (size_t i = 0; i < sizeof(labels) / sizeof(labels[0]); i++) {
            assert_font_contains_text(faces[f], labels[i]);
        }
    }
}

static void test_calendar_page_matches_design2_skeleton(void) {
    gfx_framebuffer_t fb;
    app_state_t app;
    font_t font;

    ASSERT_EQ_INT(1, font_load_default(&font));
    gfx_init(&fb);
    app_init(&app);
    app.page = APP_PAGE_CALENDAR;
    app.calendar_month_offset = 0;
    app.calendar_selected_day = 21;
    ui_render_page(&fb, &app, &font);

    /* Calendar keeps a white status bar and removes the old title/navigation row. */
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 0, 0, GFX_WIDTH, TEST_STATUS_BAR_HEIGHT) < 1500);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 24, 48, 14, 28) < 8);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 426, 70, 24, 8) < 5);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 0, 84, GFX_WIDTH, 1) < 40);

    /* Month selector, weekday labels, and full 6-row grid. */
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 190, 47, 120, 26) > 120);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 20, 92, 430, 18) > 180);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 12, 112, 456, 1) > 430);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 12, 406, 456, 1) > 430);

    /* Date detail card, almanac rows, and event list extend to the bottom. */
    ASSERT_EQ_INT(GFX_BLACK, gfx_get_pixel(&fb, 24, 424));
    ASSERT_EQ_INT(GFX_BLACK, gfx_get_pixel(&fb, 455, 424));
    ASSERT_EQ_INT(GFX_BLACK, gfx_get_pixel(&fb, 24, 755));
    ASSERT_EQ_INT(GFX_BLACK, gfx_get_pixel(&fb, 455, 755));
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 28, 444, 420, 88) > 600);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 28, 548, 420, 42) > 260);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 28, 604, 420, 70) > 500);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 150, 716, 210, 20) < 80);
    font_free(&font);
}

static void test_system_time_labels_are_not_hardcoded(void) {
    const char *pages[] = {"src/ui/page_common.c", "src/ui/page_home.c",
                           "src/ui/page_weather.c", "src/ui/page_settings.c",
                           "src/ui/page_calendar.c"};
    for (size_t i = 0; i < sizeof(pages) / sizeof(pages[0]); ++i) {
        ASSERT_TRUE(!file_contains(pages[i], "\"14:35"));
        ASSERT_TRUE(!file_contains(pages[i], "\"09:41"));
        ASSERT_TRUE(!file_contains(pages[i], "\"更新于 10:30\""));
        ASSERT_TRUE(!file_contains(pages[i], "\"10:30\""));
        ASSERT_TRUE(!file_contains(pages[i], "\"2026年5月21日 星期四\""));
    }
}

static void test_calendar_page_selects_current_system_date(void) {
    gfx_framebuffer_t fb;
    app_state_t app;
    font_t font;
    struct tm now_tm;
    struct tm first_tm;
    int first_weekday;
    int day_index;
    int selected_x;
    int selected_y;

    local_now_for_test(&now_tm);
    first_tm = now_tm;
    first_tm.tm_mday = 1;
    first_tm.tm_hour = 12;
    first_tm.tm_min = 0;
    first_tm.tm_sec = 0;
    first_tm.tm_isdst = -1;
    ASSERT_TRUE(mktime(&first_tm) != (time_t)-1);
    first_weekday = (first_tm.tm_wday + 6) % 7;
    day_index = first_weekday + now_tm.tm_mday - 1;
    selected_x = 12 + (day_index % 7) * 65;
    selected_y = 112 + (day_index / 7) * 49;

    ASSERT_EQ_INT(1, font_load_default(&font));
    gfx_init(&fb);
    app_init(&app);
    app.page = APP_PAGE_CALENDAR;
    app.calendar_month_offset = 0;
    app.calendar_selected_day = 21;
    ui_render_page(&fb, &app, &font);

    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, selected_x, selected_y, 65, 49) > 2500);
    font_free(&font);
}

static void test_weather_page_matches_design2_skeleton(void) {
    gfx_framebuffer_t fb;
    app_state_t app;
    font_t font;

    ASSERT_EQ_INT(1, font_load_default(&font));
    gfx_init(&fb);
    app_init(&app);
    app.page = APP_PAGE_WEATHER;
    app.weather_city_index = 0;
    app.weather_type = 0;
    ui_render_page(&fb, &app, &font);

    assert_uses_home_status_bar(&fb);
    ASSERT_EQ_INT(GFX_WHITE, gfx_get_pixel(&fb, 0, TEST_STATUS_BAR_HEIGHT + 2));
    ASSERT_EQ_INT(GFX_WHITE, gfx_get_pixel(&fb, GFX_WIDTH - 1, TEST_STATUS_BAR_HEIGHT + 2));

    /* Hero area: city and weather copy on the left, large icon/temperature on the right. */
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 36, 78, 150, 120) > 120);
    ASSERT_TRUE(count_color_in_region(&fb, GFX_BLACK, 300, 80, 120, 170) > 220);

    font_free(&font);
}

static void test_weather_render_uses_fixed_pages_below_status_bar(void) {
    gfx_framebuffer_t top_fb;
    gfx_framebuffer_t scrolled_fb;
    app_state_t app;
    font_t font;

    ASSERT_EQ_INT(1, font_load_default(&font));
    gfx_init(&top_fb);
    gfx_init(&scrolled_fb);
    app_init(&app);
    app.page = APP_PAGE_WEATHER;
    app.weather_scroll = 0;
    ui_render_page(&top_fb, &app, &font);

    app.weather_scroll = 120;
    ui_render_page(&scrolled_fb, &app, &font);

    assert_uses_home_status_bar(&scrolled_fb);
    ASSERT_TRUE(count_color_in_region(&top_fb, GFX_BLACK, 36, 78, 150, 120) > 120);
    ASSERT_TRUE(count_color_in_region(&scrolled_fb, GFX_BLACK, 36, 78, 150, 120) > 120);
    font_free(&font);
}

static void test_system_pages_render_with_external_glyph_fallback(void) {
    app_page_t pages[] = {
        APP_PAGE_HOME,
        APP_PAGE_WEATHER,
        APP_PAGE_CALENDAR,
        APP_PAGE_ENGLISH,
        APP_PAGE_SETTINGS,
        APP_PAGE_ABOUT
    };

    for (size_t i = 0; i < sizeof(pages) / sizeof(pages[0]); i++) {
        gfx_framebuffer_t builtin_fb;
        gfx_framebuffer_t external_fb;
        app_state_t app;
        font_t font;

        font_manager_free_all();
        ASSERT_EQ_INT(1, font_load_default(&font));
        gfx_init(&builtin_fb);
        app_init(&app);
        app.page = pages[i];
        app.wifi_connected = 1;
        app.weather_city_index = 2;
        app.power_saving_enabled = 1;
        ui_render_page(&builtin_fb, &app, &font);

        ASSERT_TRUE(font_manager_load_dir("assets/fonts/external") > 0);
        gfx_init(&external_fb);
        ui_render_page(&external_fb, &app, &font);

        ASSERT_TRUE(count_color_in_region(&external_fb, GFX_BLACK, 0, 0,
                                          GFX_WIDTH, GFX_HEIGHT) > 100);
        font_free(&font);
    }
    font_manager_free_all();
}

static void test_reader_body_uses_loaded_external_fonts(void) {
    gfx_framebuffer_t builtin_fb;
    gfx_framebuffer_t external_fb;
    app_state_t app;
    font_t font;

    font_manager_free_all();
    ASSERT_EQ_INT(1, font_load_default(&font));
    gfx_init(&builtin_fb);
    app_init(&app);
    app.page = APP_PAGE_READER;
    app.reader_page = 0;
    ui_render_page(&builtin_fb, &app, &font);

    ASSERT_TRUE(font_manager_load_dir("assets/fonts/external") > 0);
    gfx_init(&external_fb);
    ui_render_page(&external_fb, &app, &font);

    ASSERT_TRUE(count_color_in_region(&external_fb, GFX_BLACK, 58, 205, 360, 260) > 0);
    font_free(&font);
    font_manager_free_all();
}

static void test_reader_body_changes_when_external_font_choice_changes(void) {
    gfx_framebuffer_t font0_fb;
    gfx_framebuffer_t font1_fb;
    app_state_t app;
    font_t font;

    font_manager_free_all();
    ASSERT_EQ_INT(1, font_load_default(&font));
    ASSERT_TRUE(font_manager_load_dir("assets/fonts/external") > 0);

    app_init(&app);
    app.page = APP_PAGE_READER;
    app.reader_page = 0;
    app.reader_font_index = 0;
    gfx_init(&font0_fb);
    ui_render_page(&font0_fb, &app, &font);

    app.reader_font_index = 1;
    gfx_init(&font1_fb);
    ui_render_page(&font1_fb, &app, &font);

    ASSERT_TRUE(!framebuffers_equal(&font0_fb, &font1_fb));
    font_free(&font);
    font_manager_free_all();
}

int main(void) {
    test_framebuffer_has_ssd1677_size();
    test_set_pixel_clips_out_of_bounds();
    test_rectangles_clip_and_place_black_pixels();
    test_display_commit_writes_480x800_ppm();
    test_epd_frame_pack_is_single_bw_plane();
    test_epd_frame_partial_pack_only_updates_requested_window();
    test_epd_frame_diff_bounds_merges_changed_bytes();
    test_ssd1677_full_refresh_and_sleep_sequence();
    test_ssd1677_partial_refresh_updates_only_window();
    test_target_documents_reference_ssd1677_and_no_game_module();
    test_esp_project_targets_ssd1677_bw_panel();
    test_home_has_six_entries_without_about_or_game();
    test_file_browser_lists_and_opens_supported_books();
    test_settings_page_selects_items_with_up_down_buttons();
    test_weather_page_scrolls_while_changing_city();
    test_home_selection_uses_outline_frame_and_larger_icon();
    test_home_icons_use_modern_line_style_without_large_solid_blocks();
    test_home_status_bar_content_is_vertically_centered();
    test_non_reader_pages_use_home_status_bar_style();
    test_reader_uses_unified_status_bar_style();
    test_header_matches_full_render_without_touching_body();
    test_bookshelf_and_reader_keep_progress();
    test_reader_menu_opens_reader_settings_and_applies();
    test_reader_menu_opens_full_catalog_page_and_selects_chapter();
    test_reader_settings_font_row_cycles_external_font_choice();
    test_bookshelf_matches_design2_grid_skeleton();
    test_reader_settings_matches_design2_skeleton();
    test_reader_catalog_matches_design2_skeleton();
    test_bookshelf_selection_uses_rounded_outline_frame();
    test_reader_library_exposes_books_and_pages();
    test_app_init_uses_reader_library_page_counts();
    test_reader_library_builds_pages_from_source_text();
    test_reader_library_loads_source_text_from_file();
    test_reader_library_auto_paginates_plain_text_file();
    test_reader_library_loads_epub_metadata_and_text();
    test_bookshelf_reflects_loaded_realbook_metadata();
    test_reader_library_loads_external_real_books();
    test_reader_library_loads_supported_book_directory();
    test_reader_remembers_turn_at_initial_pagination_boundary();
    test_entrypoints_load_external_books_on_startup();
    test_weather_timeout_releases_sleep_and_defers_retry();
    test_sleep_flush_supersedes_pending_and_failed_saves();
    test_index_completion_preserves_live_settings();
    test_app_persistence_round_trips_reader_progress_and_settings();
    test_app_persistence_clamps_restored_values_to_current_limits();
    test_app_persistence_rejects_malformed_payloads();
    test_app_persistence_saves_and_loads_text_file();
    test_app_persistence_saves_and_loads_app_state_file();
    test_app_persistence_nvs_backend_is_stubbed_on_host();
    test_esp_firmware_wires_app_persistence_to_nvs();
    test_esp_input_wires_button_debounce();
    test_esp_power_saving_controls_runtime_services();
    test_web_book_upload_refreshes_supported_library();
    test_sdl_key_mapping_for_core_buttons();
    test_back_button_returns_to_parent_page();
    test_input_debounce_emits_once_after_stable_press();
    test_input_debounce_rearms_after_stable_release();
    test_input_debounce_short_press_emits_on_release();
    test_input_debounce_long_press_emits_once_while_held();
    test_icons_draw_black_pixels_only();
    test_primary_pages_render_nonblank();
    test_reader_body_renders_text_in_content_area();
    test_reader_main_matches_design_skeleton();
    test_settings_page_matches_design_skeleton();
    test_settings_render_uses_fixed_pages_below_status_bar();
    test_settings_builtin_font_contains_all_labels();
    test_reader_settings_builtin_font_contains_all_labels();
    test_reader_catalog_builtin_font_contains_all_labels();
    test_bookshelf_builtin_font_contains_realbook_labels();
    test_weather_builtin_font_contains_all_labels();
    test_calendar_builtin_font_contains_all_labels();
    test_weather_page_matches_design2_skeleton();
    test_calendar_page_matches_design2_skeleton();
    test_system_time_labels_are_not_hardcoded();
    test_calendar_page_selects_current_system_date();
    test_weather_render_uses_fixed_pages_below_status_bar();
    test_system_pages_render_with_external_glyph_fallback();
    test_reader_body_uses_loaded_external_fonts();
    test_reader_body_changes_when_external_font_choice_changes();
    puts("tests passed");
    return 0;
}
