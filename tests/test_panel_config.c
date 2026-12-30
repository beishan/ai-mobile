#include "platform/esp_board_config.h"
#include "platform/epd_frame.h"

#ifdef TEST_HINK
_Static_assert(EPD_PANEL_MODEL == EPD_PANEL_HINK_E037A03_A1, "expected HINK panel");
_Static_assert(ESP_EPD_BUSY_ACTIVE_LEVEL == 0, "HINK BUSY is active low");
_Static_assert(sizeof(epd_frame_t) == 240 * 416 / 8, "HINK frame size");
#else
_Static_assert(EPD_PANEL_MODEL == EPD_PANEL_OSPTEK_426, "default panel must be 4.26 inch");
_Static_assert(ESP_EPD_BUSY_ACTIVE_LEVEL == 1, "SSD1677 BUSY is active high");
_Static_assert(sizeof(epd_frame_t) == 480 * 800 / 8, "SSD1677 frame size");
#endif

#include "platform/epd_controller.h"

#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

static gfx_framebuffer_t canvas;
static epd_frame_t full, partial;

static void test_window_mapping(void) {
    epd_rect_t native, ui;
    assert(epd_canvas_to_native((epd_rect_t){0, 0, 0, 1}, &native) == -1);
    assert(epd_canvas_to_native((epd_rect_t){INT_MAX, 1, INT_MAX, 1}, &native) == -1);
    assert(epd_canvas_to_native((epd_rect_t){-10, -10, 10, 10}, &native) == -1);
    assert(epd_canvas_to_native((epd_rect_t){-8, -8, INT_MAX, INT_MAX}, &native) == 0);
    assert(native.x == 0 && native.y == 0);
    assert(native.width == EPD_NATIVE_WIDTH && native.height == EPD_NATIVE_HEIGHT);

    /* Every logical pixel must lie in the byte-aligned window sent for it. */
    for (int y = 0; y < GFX_HEIGHT; ++y) {
        for (int x = 0; x < GFX_WIDTH; ++x) {
            assert(epd_canvas_to_native((epd_rect_t){x, y, 1, 1}, &native) == 0);
            assert(native.width == 8 && native.height == 1 && (native.x & 7) == 0);
            assert(epd_native_to_canvas(native, &ui) == 0);
            assert(x >= ui.x && x < ui.x + ui.width && y >= ui.y && y < ui.y + ui.height);
        }
    }
}

static void test_partial_matches_full(void) {
    const epd_rect_t edits[] = {
        {-2, -2, 6, 7}, {9, 29, 21, 8}, {472, 793, 12, 11},
        {0, 0, GFX_WIDTH, 32}, {13, 17, 111, 369}, {0, 32, GFX_WIDTH, 768}
    };
    gfx_init(&canvas);
    assert(epd_frame_pack(&canvas, &partial) == 0);
    for (size_t i = 0; i < sizeof(edits) / sizeof(edits[0]); ++i) {
        epd_rect_t r = edits[i], n, diff;
        size_t changed;
        gfx_fill_rect(&canvas, r.x, r.y, r.width, r.height, i == 3 || i == 5 ? GFX_WHITE : GFX_BLACK);
        assert(epd_canvas_to_native(r, &n) == 0);
        assert(epd_frame_pack(&canvas, &full) == 0);
        assert(epd_frame_diff_bounds(&partial, &full, &diff.x, &diff.y,
                                     &diff.width, &diff.height, &changed) == 1);
        assert(changed && diff.x >= n.x && diff.y >= n.y);
        assert(diff.x + diff.width <= n.x + n.width && diff.y + diff.height <= n.y + n.height);
        assert(epd_frame_pack_partial(&canvas, &partial, n.x, n.y, n.width, n.height) == 0);
        assert(memcmp(&partial, &full, sizeof(full)) == 0);
        assert(epd_frame_diff_bounds(&partial, &full, &diff.x, &diff.y,
                                     &diff.width, &diff.height, &changed) == 0);
        assert(changed == 0);
    }
}

typedef struct {
    int commands, frames, rows, fail_busy;
    uint8_t command;
} bus_t;

static int command(void *ctx, uint8_t value) {
    bus_t *bus = ctx;
    ++bus->commands;
    bus->command = value;
    return 0;
}

static int data(void *ctx, const uint8_t *bytes, size_t length) {
    bus_t *bus = ctx;
    if (length == sizeof(full.bw)) {
        assert(bytes == full.bw);
        ++bus->frames;
    }
#ifdef TEST_HINK
    int ram = bus->command == 0x13;
#else
    int ram = bus->command == 0x24 || bus->command == 0x26;
#endif
    if (ram && length != sizeof(full.bw)) {
        assert(length == 2);
        assert(bytes == full.bw + (3 + bus->rows % 4) * (EPD_NATIVE_WIDTH / 8) + 1);
        ++bus->rows;
    }
    return 0;
}

static int busy(void *ctx, int timeout) {
    assert(timeout > 0);
    return ((bus_t *)ctx)->fail_busy ? -1 : 0;
}

static void delay(void *ctx, int ms) {
    (void)ctx;
    assert(ms >= 0);
}

static void test_controller(void) {
    epd_controller_t panel = {0};
    bus_t bus = {0};
    epd_controller_io_t io = {&bus, command, data, busy, delay};
    assert(epd_controller_init(&panel, &io) == 0);
    assert(epd_controller_present(&panel, full.bw, sizeof(full.bw)) == 0);
    assert(bus.frames == 2);
    int commands = bus.commands;
    assert(epd_controller_present_partial(&panel, full.bw, sizeof(full.bw), 7, 3, 16, 4) == -1);
    assert(epd_controller_present_partial(&panel, full.bw, sizeof(full.bw), 8, INT_MAX, 16, 4) == -1);
    assert(bus.commands == commands);
    assert(epd_controller_present_partial(&panel, full.bw, sizeof(full.bw), 8, 3, 16, 4) == 0);
#ifdef TEST_HINK
    assert(bus.rows == 4);
#else
    assert(bus.rows == 12);
#endif
    bus.fail_busy = 1;
    assert(epd_controller_present(&panel, full.bw, sizeof(full.bw)) == -1);
    bus.fail_busy = 0;
    assert(epd_controller_sleep(&panel) == 0);
    assert(epd_controller_present(&panel, full.bw, sizeof(full.bw)) == -1);
    assert(epd_controller_init(&panel, &io) == 0);
    assert(epd_controller_present(&panel, full.bw, sizeof(full.bw)) == 0);
}

int main(void) {
    test_window_mapping();
    test_partial_matches_full();
    test_controller();
    puts(EPD_PANEL_NAME " controller and frame tests passed");
    return 0;
}
