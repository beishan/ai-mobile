#ifndef ESP_READER_TASKS_H
#define ESP_READER_TASKS_H

#include "app/app_state.h"
#include "platform/esp_display.h"

typedef struct {
    gfx_framebuffer_t *fb;
    esp_display_t *display;
    int last_presented_percent;
} reader_pagination_progress_t;

int esp_reader_index(app_state_t *app);
void esp_reader_paginate(int book_index);
int esp_reader_start_prefetch(void);
void esp_reader_prefetch(int book_index, int page_index);
void esp_reader_show_progress(int book_index, int percent, void *context);

#endif
