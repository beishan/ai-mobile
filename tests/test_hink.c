#include "app/reader_library.h"
#include "app/reader_metrics.h"
#include "platform/epd_frame.h"
#include "ui/pages.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static gfx_framebuffer_t canvas, reference;
static epd_frame_t packed, partial;

static int ink(int x, int y) {
    return !(packed.bw[y * EPD_NATIVE_WIDTH / 8 + x / 8] & (0x80u >> (x % 8)));
}

static void test_strokes_and_partial_windows(void) {
    gfx_init(&canvas);
    gfx_fill_rect(&canvas, 17, 0, 1, GFX_HEIGHT, GFX_BLACK);
    gfx_fill_rect(&canvas, 0, 1, GFX_WIDTH, 1, GFX_BLACK);
    gfx_fill_rect(&canvas, 0, GFX_HEIGHT - 1, GFX_WIDTH, 1, GFX_BLACK);
    assert(epd_frame_pack(&canvas, &packed) == 0);
    for (int y = 0; y < EPD_NATIVE_HEIGHT; ++y) {
        for (int x = 0; x < EPD_NATIVE_WIDTH; ++x) {
            assert(ink(x, y) == (x == 8 || y == 0 || y == EPD_NATIVE_HEIGHT - 1));
        }
    }
    memset(&partial, 0x55, sizeof(partial));
    assert(epd_frame_pack_partial(&canvas, &partial, 8, 1, 8, 20) == 0);
    for (int i = 0; i < EPD_FRAME_BYTES; ++i) {
        int row = i / (EPD_NATIVE_WIDTH / 8);
        int inside = i % (EPD_NATIVE_WIDTH / 8) == 1 && row >= 1 && row <= 20;
        assert(partial.bw[i] == (inside ? packed.bw[i] : 0x55));
    }
}

static void test_native_chinese_text(void) {
    app_state_t app;
    font_t font;
    assert(font_load_default(&font));
    app_init(&app);
    app.page = APP_PAGE_READER;
    app.reader_indent_enabled = 0;
    app.reader_font_index = 0;
    assert(reader_library_open_book_file(0, "tests/fixtures/catalog.txt") == 0);
    /* Exercise all built-in sizes and a real SD bitmap family. */
    for (int i = 0; i <= 5; ++i) {
        if (i == 5) {
            assert(font_manager_load_dir("assets/fonts/external") > 0);
            app.reader_font_index = 1;
        }
        app.font_size_index = i == 5 ? 2 : i;
        app_sync_reader_library(&app);
        reader_metrics_t m = reader_metrics(&app);
        assert(m.size == 12 + 2 * app.font_size_index);
        if (app.reader_font_index) {
            const external_font_t *face = font_manager_get_family(app.reader_font_index, m.size);
            assert(face && m.line_height >= face->height);
        }
        assert(m.width + 2 * m.margin == EPD_NATIVE_WIDTH);
        ui_render_page(&canvas, &app, &font);
        assert(epd_frame_pack(&canvas, &packed) == 0);
        gfx_init(&reference);
        font_draw_text_box_spaced_family(m.size, app.reader_font_index, &reference, m.margin, m.top,
                                         m.width, m.height, reader_library_page_text(0, 0),
                                         m.line_height, GFX_BLACK);
        int black = 0;
        for (int y = m.top; y < m.top + m.height; ++y) {
            for (int x = 0; x < EPD_NATIVE_WIDTH; ++x) {
                assert(ink(x, y) == reference.pixels[y][x]);
                black += ink(x, y);
            }
        }
        assert(black > 100);
    }
    font_manager_free_all();
    font_free(&font);
}

int main(void) {
    test_strokes_and_partial_windows();
    test_native_chinese_text();
    puts("HINK tests passed");
    return 0;
}
