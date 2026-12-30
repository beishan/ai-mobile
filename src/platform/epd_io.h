#ifndef EPD_IO_H
#define EPD_IO_H

#include <stdint.h>
#include <stddef.h>

typedef struct {
    void *context;
    int (*write_command)(void *context, uint8_t command);
    int (*write_data)(void *context, const uint8_t *data, size_t length);
    int (*wait_busy)(void *context, int timeout_ms);
    void (*delay_ms)(void *context, int delay_ms);
} epd_io_t;

/* Both controllers address source windows in whole bytes. Check before
 * any command is sent, including entry into partial mode. */
static inline int epd_window_valid(int x, int y, int width, int height,
                                   int panel_width, int panel_height) {
    return x >= 0 && y >= 0 && width > 0 && height > 0 &&
           x <= panel_width - width && y <= panel_height - height &&
           (x & 7) == 0 && (width & 7) == 0;
}

#endif
