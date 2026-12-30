#include "platform/esp_reader_tasks.h"
#include "app/reader_library.h"
#include "font/font.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "platform/esp_board_config.h"
#include "platform/esp_async_runtime.h"
#include "esp_log.h"

#include <stdio.h>

static const char *TAG = "reader_tasks";

#define SD_LIBRARY_TASK_STACK_SIZE 16384
#define READER_PAGINATION_TASK_STACK_SIZE 10240
#define PAGE_PREFETCH_TASK_STACK_SIZE 4096

static int maintenance;
static TaskHandle_t page_prefetch_task_handle;
static int page_prefetch_book;
static int page_prefetch_page;
static portMUX_TYPE page_prefetch_lock = portMUX_INITIALIZER_UNLOCKED;

static void sd_library_progress_callback(int book_index, int percent, void *context) {
    esp_async_library_snapshot_t snapshot = esp_async_library_snapshot();
    int total = snapshot.total_count;
    int progress;
    (void)context;
    if (total <= 0) {
        esp_async_library_update_progress(100);
        return;
    }
    progress = maintenance>1 ? percent : (book_index * 100 + percent) / total;
    esp_async_library_update_progress(progress);
}

static void reader_pagination_task(void *arg) {
    int book_index = (int)(intptr_t)arg;
    int result = reader_library_build_book_layout_background(book_index);
    esp_async_pagination_complete(result);
    vTaskDelete(NULL);
}

void esp_reader_paginate(int book_index) {
    if (reader_library_book_layout_complete(book_index) ||
        !esp_async_pagination_try_start(book_index)) return;
    if (xTaskCreatePinnedToCore(reader_pagination_task, "page_rest",
                                READER_PAGINATION_TASK_STACK_SIZE,
                                (void *)(intptr_t)book_index,
                                tskIDLE_PRIORITY + 1, NULL, 1) != pdPASS) {
        esp_async_pagination_fail_start();
        ESP_LOGE(TAG, "failed to start background pagination task");
    } else {
        ESP_LOGI(TAG, "first pages ready; continuing pagination in background");
    }
}

static void sd_library_load_task(void *arg) {
    int total_count;
    int loaded_count;
    (void)arg;
    total_count = reader_library_count_directory(ESP_SD_BOOK_DIRECTORY);
    esp_async_library_update_total(total_count);
    esp_async_library_update_progress(0);
    reader_library_set_progress_callback(sd_library_progress_callback, NULL);
    int rc=maintenance ? reader_library_rebuild(maintenance-2) : 0;
    if (maintenance) loaded_count=rc?-1:reader_library_book_count();
    else loaded_count=reader_library_load_directory(ESP_SD_BOOK_DIRECTORY);
    reader_library_reset_cancel();
    reader_library_set_progress_callback(NULL, NULL);
    if (loaded_count >= 0) esp_async_library_complete(loaded_count);
    else esp_async_library_fail();
    vTaskDelete(NULL);
}

int esp_reader_index(app_state_t *app) {
    maintenance=app->reindex_requested;
    app->reindex_requested=0;
    reader_library_reset_cancel();
    esp_async_library_start();
    if (xTaskCreatePinnedToCore(sd_library_load_task, "book_index",
                                SD_LIBRARY_TASK_STACK_SIZE, NULL,
                                tskIDLE_PRIORITY + 1, NULL, 0) != pdPASS) {
        esp_async_library_fail();
        app->reader_library_loading = 0;
        ESP_LOGE(TAG, "failed to start background book indexing task");
        return -1;
    }
    app->reader_library_loading = 1;
    app->reader_library_progress = 0;
    ESP_LOGI(TAG, "indexing TXT/EPUB books in background");
    return 0;
}

void esp_reader_show_progress(int book_index, int percent, void *context) {
    reader_pagination_progress_t *progress = context;
    char percent_text[16];
    int fill_width;
    (void)book_index;
    if (progress == NULL || progress->fb == NULL || progress->display == NULL) return;
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    /* E-paper progress animation is expensive. Show the initial feedback and
     * one useful midpoint; the completed page is rendered immediately after. */
    if (percent >= 100 ||
        (percent > 0 && percent - progress->last_presented_percent < 50)) {
        return;
    }
    progress->last_presented_percent = percent;
    if (percent == 0) {
        gfx_clear(progress->fb, GFX_WHITE);
    } else {
        gfx_fill_rect(progress->fb, 0, 250, GFX_WIDTH, 300, GFX_WHITE);
    }
    font_draw_text_aligned_builtin(28, progress->fb, 0, 292, GFX_WIDTH,
                                   "正在重新分页", FONT_ALIGN_CENTER, GFX_BLACK);
    font_draw_text_aligned_builtin(18, progress->fb, 0, 344, GFX_WIDTH,
                                   "正在处理当前书籍，请稍候", FONT_ALIGN_CENTER, GFX_BLACK);
    gfx_draw_rounded_rect_thick(progress->fb, 40, 400, 400, 30, 6, 2, GFX_BLACK);
    fill_width = percent * 392 / 100;
    if (fill_width > 0) {
        gfx_fill_rounded_rect(progress->fb, 44, 404, fill_width, 22, 4, GFX_BLACK);
    }
    snprintf(percent_text, sizeof(percent_text), "%d%%", percent);
    font_draw_text_aligned_builtin(20, progress->fb, 0, 454, GFX_WIDTH,
                                   percent_text, FONT_ALIGN_CENTER, GFX_BLACK);
    (void)esp_display_present_partial(progress->display, progress->fb,
                                      0,
                                      percent == 0 ? 32 : 250,
                                      GFX_WIDTH,
                                      percent == 0 ? GFX_HEIGHT - 32 : 300);
}

static void page_prefetch_task(void *context) {
    (void)context;
    while (1) {
        int book_index;
        int page_index;
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        taskENTER_CRITICAL(&page_prefetch_lock);
        book_index = page_prefetch_book;
        page_index = page_prefetch_page;
        taskEXIT_CRITICAL(&page_prefetch_lock);
        reader_library_prefetch_adjacent_pages(book_index, page_index);
    }
}

int esp_reader_start_prefetch(void) {
    if (xTaskCreatePinnedToCore(page_prefetch_task, "page_prefetch",
                                PAGE_PREFETCH_TASK_STACK_SIZE, NULL,
                                tskIDLE_PRIORITY + 1,
                                &page_prefetch_task_handle, 0) != pdPASS) {
        page_prefetch_task_handle = NULL;
        return -1;
    }
    return 0;
}

void esp_reader_prefetch(int book_index, int page_index) {
    if (page_prefetch_task_handle == NULL) return;
    taskENTER_CRITICAL(&page_prefetch_lock);
    page_prefetch_book = book_index;
    page_prefetch_page = page_index;
    taskEXIT_CRITICAL(&page_prefetch_lock);
    xTaskNotifyGive(page_prefetch_task_handle);
}
