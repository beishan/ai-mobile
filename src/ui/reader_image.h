#ifndef READER_IMAGE_H
#define READER_IMAGE_H
#include "gfx/gfx.h"
#include "app/app_state.h"
#include <stddef.h>
int reader_draw_jpeg(gfx_framebuffer_t *fb, const unsigned char *data, size_t n, int y, int h);
int reader_thumbnail(gfx_framebuffer_t *fb,int book,int x,int y);
int reader_draw_image(gfx_framebuffer_t *fb, int book, int index, int y, int h);
void reader_screensaver(gfx_framebuffer_t *fb, const app_state_t *a);
#endif
