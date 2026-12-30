#ifndef UI_PAGES_H
#define UI_PAGES_H

#include "app/app_state.h"
#include "font/font.h"
#include "gfx/gfx.h"

/* Update only the header of an already rendered page. Returns dirty height. */
int ui_render_header(gfx_framebuffer_t *fb, const app_state_t *app, const font_t *font);
void ui_render_page(gfx_framebuffer_t *fb, const app_state_t *app, const font_t *font);
int ui_home_tile_bounds(int index, int *x, int *y, int *width, int *height);

#endif
