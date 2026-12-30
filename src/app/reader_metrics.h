#ifndef APP_READER_METRICS_H
#define APP_READER_METRICS_H

#include "app/app_state.h"
#include "font/font.h"
#include "platform/epd_panel.h"

/* Pagination and glyph drawing must use the same pixel grid. */
typedef struct {
    int size, margin, top, width, height, line_height;
} reader_metrics_t;

static inline int reader_font_size(int index) {
#if EPD_NATIVE_PORTRAIT
    static const int sizes[] = {12, 14, 16, 18, 20};
#else
    static const int sizes[] = {16, 18, 20, 22, 24};
#endif
    return sizes[index >= 0 && index < 5 ? index : 2];
}

static inline reader_metrics_t reader_metrics(const app_state_t *app) {
    int margin = app->reader_margin_index;
    int spacing = app->line_spacing_index;
    if (margin < 0 || margin > 3) margin = 1;
    if (spacing < 0 || spacing > 3) spacing = 2;
    int size = reader_font_size(app->font_size_index);
#if EPD_NATIVE_PORTRAIT
    static const int margins[] = {10, 14, 18, 24};
    static const int gaps[] = {3, 5, 7, 10};
    const external_font_t *external = font_manager_get_family(app->reader_font_index, size);
    int glyph_height = external ? external->height : size;
    return (reader_metrics_t){size, margins[margin], 36, EPD_NATIVE_WIDTH - 2 * margins[margin],
                              359, glyph_height + gaps[spacing]};
#else
    static const int margins[] = {20, 28, 36, 48};
    static const int gaps[] = {14, 17, 20, 26};
    return (reader_metrics_t){size, margins[margin], 70, GFX_WIDTH - 2 * margins[margin],
                              690, size + gaps[spacing]};
#endif
}

#endif
