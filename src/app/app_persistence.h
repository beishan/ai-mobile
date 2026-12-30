#ifndef APP_PERSISTENCE_H
#define APP_PERSISTENCE_H

#include "app/app_state.h"

#include <stddef.h>
#include <stdint.h>

#define APP_PERSISTENCE_VERSION 4
#define APP_PERSISTENCE_TEXT_MAX 1280

typedef struct {
    int version;
    reading_record_t reading;
    int current_book;
    int recent_book;
    uint32_t book_ids[APP_BOOK_COUNT];
    int book_current_pages[APP_BOOK_COUNT];
    int book_bookmark_pages[APP_BOOK_COUNT];
    int reader_font_index;
    int system_font_index;
    char system_font_name[64];
    int font_size_index;
    int line_spacing_index;
    int reader_margin_index;
    int reader_indent_enabled;
    int reader_bold_enabled;
    int reader_page_turn_mode;
    int reader_refresh_mode;
    int wifi_connected;
    int weather_city_index;
    int power_saving_enabled;
    int sleep_index, goal_index;
    int bookshelf_layout;
    int bluetooth_enabled;
    int dictionary_enabled;
    int paragraph_gap, hide_header, hide_footer, progress_bar, screensaver, deep_sleep;
} app_persisted_state_t;

void app_persistence_capture(const app_state_t *app, app_persisted_state_t *snapshot);
/* While indexing, update settings without reading the changing book slots. */
void app_persistence_capture_settings(const app_state_t *app, app_persisted_state_t *snapshot);
int app_persistence_apply_progress(app_state_t *app, const app_persisted_state_t *snapshot);
int app_persistence_apply(app_state_t *app, const app_persisted_state_t *snapshot);
int app_persistence_encode(const app_persisted_state_t *snapshot, char *buffer, size_t buffer_size);
int app_persistence_decode(const char *buffer, app_persisted_state_t *snapshot);
int app_persistence_save_file(const char *path, const app_persisted_state_t *snapshot);
int app_persistence_load_file(const char *path, app_persisted_state_t *snapshot);
int app_persistence_save_app_file(const char *path, const app_state_t *app);
int app_persistence_load_app_file(const char *path, app_state_t *app);
int app_persistence_save_nvs(const char *namespace_name, const char *key, const app_persisted_state_t *snapshot);
int app_persistence_load_nvs(const char *namespace_name, const char *key, app_persisted_state_t *snapshot);

#endif
