#include "platform/epd_frame.h"
#include "platform/epd_io.h"

#if EPD_NATIVE_PORTRAIT
_Static_assert(GFX_WIDTH == 2 * EPD_NATIVE_WIDTH && GFX_HEIGHT >= EPD_NATIVE_HEIGHT &&
               GFX_HEIGHT <= 2 * EPD_NATIVE_HEIGHT, "unsupported portrait sampling ratio");
static inline int epd_canvas_row(int native_row) {
    return (native_row * GFX_HEIGHT + EPD_NATIVE_HEIGHT - 1) / EPD_NATIVE_HEIGHT;
}
#endif

int epd_canvas_to_native(epd_rect_t r, epd_rect_t *native) {
    if (!native || r.width <= 0 || r.height <= 0) return -1;
    int64_t right = (int64_t)r.x + r.width;
    int64_t bottom = (int64_t)r.y + r.height;
    int x0 = r.x < 0 ? 0 : r.x;
    int y0 = r.y < 0 ? 0 : r.y;
    int x1 = right > GFX_WIDTH ? GFX_WIDTH : (int)right;
    int y1 = bottom > GFX_HEIGHT ? GFX_HEIGHT : (int)bottom;
    if (x0 >= x1 || y0 >= y1) return -1;

#if EPD_NATIVE_PORTRAIT
    /* Match the cell boundaries used by the half-coverage sampler. */
    int start = x0 * EPD_NATIVE_WIDTH / GFX_WIDTH;
    int end = (x1 - 1) * EPD_NATIVE_WIDTH / GFX_WIDTH + 1;
    int top = y0 * EPD_NATIVE_HEIGHT / GFX_HEIGHT;
    int rows = (y1 - 1) * EPD_NATIVE_HEIGHT / GFX_HEIGHT + 1 - top;
#else
    /* SSD1677 rotates the UI into landscape RAM. */
    int start = y0;
    int end = y1;
    int top = EPD_NATIVE_HEIGHT - x1;
    int rows = x1 - x0;
#endif
    start &= ~7;
    end = (end + 7) & ~7;
    *native = (epd_rect_t){start, top, end - start, rows};
    return 0;
}

int epd_native_to_canvas(epd_rect_t r, epd_rect_t *canvas) {
    if (!canvas || r.x < 0 || r.y < 0 || r.width <= 0 || r.height <= 0 ||
        r.x > EPD_NATIVE_WIDTH - r.width || r.y > EPD_NATIVE_HEIGHT - r.height) return -1;
#if EPD_NATIVE_PORTRAIT
    int top = epd_canvas_row(r.y);
    *canvas = (epd_rect_t){2 * r.x, top, 2 * r.width, epd_canvas_row(r.y + r.height) - top};
#else
    *canvas = (epd_rect_t){EPD_NATIVE_HEIGHT - r.y - r.height, r.x, r.height, r.width};
#endif
    return 0;
}

void epd_expand_reader_rows(gfx_framebuffer_t *fb, int top, int height) {
#if EPD_NATIVE_PORTRAIT
    if (!fb || top < 0 || height <= 0 || top > EPD_NATIVE_HEIGHT - height) return;
    /* Expand native glyph cells in place, backwards to preserve unread rows.
     * Packing the shared UI canvas then reproduces each glyph bit exactly. */
    int first = epd_canvas_row(top);
    for (int y = epd_canvas_row(top + height) - 1; y >= first; --y) {
        const uint8_t *src = fb->pixels[y * EPD_NATIVE_HEIGHT / GFX_HEIGHT];
        uint8_t *dst = fb->pixels[y];
        for (int x = 0; x < EPD_NATIVE_WIDTH; ++x) {
            dst[2 * x] = dst[2 * x + 1] = src[x];
        }
    }
    gfx_fill_rect(fb, 0, top, EPD_NATIVE_WIDTH, first - top, GFX_WHITE);
#else
    (void)fb;
    (void)top;
    (void)height;
#endif
}

int epd_frame_pack(const gfx_framebuffer_t *fb, epd_frame_t *frame) {
    return epd_frame_pack_partial(fb, frame, 0, 0, EPD_NATIVE_WIDTH, EPD_NATIVE_HEIGHT);
}

int epd_frame_pack_partial(const gfx_framebuffer_t *fb, epd_frame_t *frame,
                           int native_x, int native_y,
                           int native_width, int native_height) {
    if (fb == NULL || frame == NULL ||
        !epd_window_valid(native_x, native_y, native_width, native_height,
                          EPD_NATIVE_WIDTH, EPD_NATIVE_HEIGHT)) {
        return -1;
    }

#if EPD_NATIVE_PORTRAIT
    for (int physical_y = native_y;
         physical_y < native_y + native_height;
         physical_y++) {
        int top = epd_canvas_row(physical_y);
        int rows = epd_canvas_row(physical_y + 1) - top;
        int row_byte_offset = physical_y * EPD_NATIVE_WIDTH / 8;
        for (int physical_x = native_x; physical_x < native_x + native_width; physical_x += 8) {
            unsigned char packed = 0xff;
            for (int bit = 0; bit < 8; bit++) {
                int x = 2 * (physical_x + bit);
                /* Half coverage keeps single-pixel horizontal and vertical strokes
                 * regardless of their phase relative to the sampling grid. */
                int ink = fb->pixels[top][x] + fb->pixels[top][x + 1];
                if (rows == 2) ink += fb->pixels[top + 1][x] + fb->pixels[top + 1][x + 1];
                if (ink >= rows) packed &= (unsigned char)~(0x80u >> bit);
            }
            frame->bw[row_byte_offset + physical_x / 8] = packed;
        }
    }
#else
    for (int physical_y = native_y;
         physical_y < native_y + native_height;
         physical_y++) {
        int logical_x = EPD_NATIVE_HEIGHT - 1 - physical_y;
        int row_byte_offset = physical_y * EPD_NATIVE_WIDTH / 8;
        for (int physical_x = native_x;
             physical_x < native_x + native_width;
             physical_x += 8) {
            unsigned char packed = 0xff;
            for (int bit = 0; bit < 8; bit++) {
                if ((gfx_color_t)fb->pixels[physical_x + bit][logical_x] == GFX_BLACK) {
                    packed &= (unsigned char)~(0x80u >> bit);
                }
            }
            frame->bw[row_byte_offset + physical_x / 8] = packed;
        }
    }
#endif
    return 0;
}

int epd_frame_diff_bounds(const epd_frame_t *previous, const epd_frame_t *current,
                          int *native_x, int *native_y,
                          int *native_width, int *native_height,
                          size_t *changed_bytes) {
    const int row_bytes = EPD_NATIVE_WIDTH / 8;
    int min_byte_x = row_bytes;
    int max_byte_x = -1;
    int min_y = EPD_NATIVE_HEIGHT;
    int max_y = -1;
    size_t changed = 0;

    if (previous == NULL || current == NULL ||
        native_x == NULL || native_y == NULL ||
        native_width == NULL || native_height == NULL) {
        return -1;
    }

    for (int y = 0; y < EPD_NATIVE_HEIGHT; y++) {
        int row_offset = y * row_bytes;
        for (int byte_x = 0; byte_x < row_bytes; byte_x++) {
            int offset = row_offset + byte_x;
            if (previous->bw[offset] == current->bw[offset]) {
                continue;
            }
            changed++;
            if (byte_x < min_byte_x) min_byte_x = byte_x;
            if (byte_x > max_byte_x) max_byte_x = byte_x;
            if (y < min_y) min_y = y;
            if (y > max_y) max_y = y;
        }
    }

    if (changed_bytes != NULL) {
        *changed_bytes = changed;
    }
    if (changed == 0) {
        *native_x = 0;
        *native_y = 0;
        *native_width = 0;
        *native_height = 0;
        return 0;
    }

    *native_x = min_byte_x * 8;
    *native_y = min_y;
    *native_width = (max_byte_x - min_byte_x + 1) * 8;
    *native_height = max_y - min_y + 1;
    return 1;
}
