#ifndef UI_PAGE_SIMPLE_H
#define UI_PAGE_SIMPLE_H

#include "app/app_state.h"
#include "font/font.h"
#include "gfx/gfx.h"

void ui_render_english_page(gfx_framebuffer_t *fb, const app_state_t *app,
                            const font_t *font);
void ui_render_about_page(gfx_framebuffer_t *fb, const app_state_t *app, const font_t *font);

#endif
