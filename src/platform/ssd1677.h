#ifndef SSD1677_H
#define SSD1677_H

#include "platform/epd_io.h"

#define SSD1677_PANEL_WIDTH 800
#define SSD1677_PANEL_HEIGHT 480
#define SSD1677_FRAME_BYTES ((SSD1677_PANEL_WIDTH * SSD1677_PANEL_HEIGHT) / 8)

typedef epd_io_t ssd1677_io_t;

typedef struct {
    ssd1677_io_t io;
    int initialized;
    int sleeping;
} ssd1677_t;

int ssd1677_init(ssd1677_t *controller, const ssd1677_io_t *io);
int ssd1677_present(ssd1677_t *controller, const uint8_t *frame, size_t length);
int ssd1677_present_partial(ssd1677_t *controller, const uint8_t *frame, size_t length,
                            int x, int y, int width, int height);
int ssd1677_sleep(ssd1677_t *controller);

#endif
