#include "app/reading_position.h"
#include "app/shelf.h"
#include "platform/file_commit.h"
#include "app/app_persistence.h"
#include "app/reader_library.h"
#include "font/font.h"

#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>

#ifdef ESP_PLATFORM
#include "nvs.h"
#endif

#define APP_PERSISTENCE_CITY_COUNT 3
#define APP_PERSISTENCE_FONT_COUNT 5
#define APP_PERSISTENCE_LINE_SPACING_COUNT 4

static int clamp_int(int value, int min, int max) {
    if (value < min) {
        return min;
    }
    if (value > max) {
        return max;
    }
    return value;
}

static int clamp_page_index(int value, int total_pages) {
    if (total_pages <= 0) {
        return 0;
    }
    return clamp_int(value, 0, total_pages - 1);
}

static int clamp_bookmark_page(int value, int total_pages) {
    if (value < 0 || total_pages <= 0) {
        return -1;
    }
    return clamp_int(value, 0, total_pages - 1);
}

static int normalize_bool(int value) {
    return value > 0 ? 1 : 0;
}

static int ensure_parent_dir(const char *path) {
    const char *slash;
    char dir[256];
    size_t len;
    if (path == NULL) {
        return -1;
    }

    slash = strrchr(path, '/');
    if (slash == NULL) {
        return 0;
    }

    len = (size_t)(slash - path);
    if (len == 0 || len >= sizeof(dir)) {
        return -1;
    }
    memcpy(dir, path, len);
    dir[len] = '\0';

    if (mkdir(dir, 0777) == 0 || errno == EEXIST) {
        return 0;
    }
    return -1;
}

void app_persistence_capture(const app_state_t *app, app_persisted_state_t *snapshot) {
    if (app == NULL || snapshot == NULL) {
        return;
    }

    snapshot->version = APP_PERSISTENCE_VERSION;
    app_persistence_capture_settings(app, snapshot);
    snapshot->reading = app->reading.id == reader_library_book_id(app->current_book)
        ? app->reading : (reading_record_t){0};
    snapshot->current_book = app->current_book;
    snapshot->recent_book = app->recent_book;
    for (int i = 0; i < APP_BOOK_COUNT; i++) {
        snapshot->book_ids[i] = reader_library_book_id(i);
        snapshot->book_current_pages[i] = app->book_current_pages[i];
        snapshot->book_bookmark_pages[i] = app->book_bookmark_pages[i];
    }
}

void app_persistence_capture_settings(const app_state_t *app, app_persisted_state_t *snapshot) {
    if (app == NULL || snapshot == NULL) return;
    snapshot->reader_font_index = app->reader_font_index;
    snapshot->system_font_index = app->system_font_index;
    snprintf(snapshot->system_font_name, sizeof(snapshot->system_font_name), "%s",
             font_manager_family_name(app->system_font_index));
    snapshot->font_size_index = app->font_size_index;
    snapshot->line_spacing_index = app->line_spacing_index;
    snapshot->reader_margin_index = app->reader_margin_index;
    snapshot->reader_indent_enabled = app->reader_indent_enabled;
    snapshot->reader_bold_enabled = app->reader_bold_enabled;
    snapshot->reader_page_turn_mode = app->reader_page_turn_mode;
    snapshot->reader_refresh_mode = app->reader_refresh_mode;
    snapshot->wifi_connected = app->wifi_connected;
    snapshot->weather_city_index = app->weather_city_index;
    snapshot->sleep_index = app->sleep_index;
    snapshot->goal_index = app->goal_index;
    snapshot->power_saving_enabled = app->power_saving_enabled;
    snapshot->bookshelf_layout = app->bookshelf_layout;
    snapshot->bluetooth_enabled = app->bluetooth_enabled;
    snapshot->dictionary_enabled = app->dictionary_enabled;
    snapshot->paragraph_gap = app->paragraph_gap;
    snapshot->hide_header = app->hide_header;
    snapshot->hide_footer = app->hide_footer;
    snapshot->progress_bar = app->progress_bar;
    snapshot->screensaver = app->screensaver;
    snapshot->deep_sleep = app->deep_sleep;
}

int app_persistence_apply(app_state_t *app, const app_persisted_state_t *snapshot) {
    if (app == NULL || snapshot == NULL || snapshot->version != APP_PERSISTENCE_VERSION) {
        return -1;
    }

    app->reader_font_index = clamp_int(snapshot->reader_font_index, 0,
                                       font_manager_family_count() - 1);
    app->system_font_index = font_manager_family_index(snapshot->system_font_name);
    if (app->system_font_index < 0) {
        app->system_font_index = clamp_int(snapshot->system_font_index, 0,
                                           font_manager_family_count() - 1);
    }
    font_manager_set_system_family(app->system_font_index);
    app->font_size_index = clamp_int(snapshot->font_size_index, 0, APP_PERSISTENCE_FONT_COUNT - 1);
    app->line_spacing_index = clamp_int(snapshot->line_spacing_index, 0, APP_PERSISTENCE_LINE_SPACING_COUNT - 1);
    app->reader_margin_index = clamp_int(snapshot->reader_margin_index, 0, 3);
    app->reader_indent_enabled = normalize_bool(snapshot->reader_indent_enabled);
    app->reader_bold_enabled = normalize_bool(snapshot->reader_bold_enabled);
    app->reader_page_turn_mode = clamp_int(snapshot->reader_page_turn_mode, 0, 2);
    app->paragraph_gap = clamp_int(snapshot->paragraph_gap, 0, 1);
    app->hide_header = clamp_int(snapshot->hide_header, 0, 1);
    app->hide_footer = clamp_int(snapshot->hide_footer, 0, 1);
    app->progress_bar = clamp_int(snapshot->progress_bar, 0, 1);
    app->screensaver = clamp_int(snapshot->screensaver, 0, 3);
    app->deep_sleep = clamp_int(snapshot->deep_sleep, 0, 1);
    app->reader_refresh_mode = clamp_int(snapshot->reader_refresh_mode, 0, 2);
    app->wifi_connected = normalize_bool(snapshot->wifi_connected);
    app->weather_city_index = clamp_int(snapshot->weather_city_index, 0, APP_PERSISTENCE_CITY_COUNT - 1);
    app->sleep_index = snapshot->sleep_index & 3;
    app->goal_index = snapshot->goal_index & 3;
    app->power_saving_enabled = normalize_bool(snapshot->power_saving_enabled);
    app->bookshelf_layout = clamp_int(snapshot->bookshelf_layout, 0, 1);
    app->bluetooth_enabled = normalize_bool(snapshot->bluetooth_enabled);
    app->dictionary_enabled = normalize_bool(snapshot->dictionary_enabled);
    return app_persistence_apply_progress(app, snapshot);
}

static int matches_id(int book, uint32_t id) {
    return id && (reader_library_book_id(book) == id || reader_library_legacy_id(book) == id);
}

int app_persistence_apply_progress(app_state_t *app, const app_persisted_state_t *snapshot) {
    if (app == NULL || snapshot == NULL || snapshot->version != APP_PERSISTENCE_VERSION) {
        return -1;
    }
    app->reading = (reading_record_t){0};
    app->reader_resume_pending = 0;
    app_sync_reader_library(app);
    for (int i = 0; i < APP_BOOK_COUNT; i++) {
        int saved = -1;
        uint32_t current_id = reader_library_book_id(i);
        for (int j = 0; j < APP_BOOK_COUNT; j++) {
            if (current_id && matches_id(i, snapshot->book_ids[j])) {
                saved = j;
                break;
            }
        }
        if (saved < 0 && snapshot->book_ids[0] == 0) saved = i;
        if (saved >= 0 && current_id && snapshot->book_ids[saved] &&
            !reader_library_book_layout_complete(i)) {
            int page = snapshot->book_current_pages[saved];
            int mark = snapshot->book_bookmark_pages[saved];
            app->book_current_pages[i] = page < 0 ? 0 : page;
            app->book_bookmark_pages[i] = mark < 0 ? -1 : mark;
            continue;
        }
        app->book_current_pages[i] = saved >= 0
            ? clamp_page_index(snapshot->book_current_pages[saved], app->book_pages[i]) : 0;
        app->book_bookmark_pages[i] = saved >= 0
            ? clamp_bookmark_page(snapshot->book_bookmark_pages[saved], app->book_pages[i]) : -1;
    }
    app->current_book = 0;
    app->recent_book = -1;
    if (snapshot->current_book >= 0 && snapshot->current_book < APP_BOOK_COUNT) {
        uint32_t wanted = snapshot->book_ids[snapshot->current_book];
        for (int i = 0; i < reader_library_book_count(); i++) {
            if ((matches_id(i, wanted)) ||
                (wanted == 0 && i == snapshot->current_book)) app->current_book = i;
        }
    }
    if (snapshot->recent_book >= 0 && snapshot->recent_book < APP_BOOK_COUNT) {
        uint32_t wanted = snapshot->book_ids[snapshot->recent_book];
        for (int i = 0; i < reader_library_book_count(); i++) {
            if ((matches_id(i, wanted)) ||
                (wanted == 0 && i == snapshot->recent_book)) app->recent_book = i;
        }
    }
    /* An inserted book can push a legacy slot onto a later shelf screen. */
    for (int i = APP_BOOK_COUNT; i < reader_library_book_count(); i++) {
        uint32_t id = reader_library_book_id(i);
        if (!id || id == snapshot->reading.id) continue;
        for (int j = 0; j < APP_BOOK_COUNT; j++) {
            if (matches_id(i, snapshot->book_ids[j])) {
                reading_import_legacy(id, snapshot->book_current_pages[j],
                                      snapshot->book_bookmark_pages[j]);
                break;
            }
        }
    }
    app->reader_page = app->current_book < APP_BOOK_COUNT
        ? app->book_current_pages[app->current_book] : 0;
    if (snapshot->reading.id) {
        for (int i = 0; i < reader_library_book_count(); i++) {
            if (!matches_id(i, snapshot->reading.id)) continue;
            app->current_book = app->recent_book = i;
            app->reading = snapshot->reading;
            app->reading.id = reader_library_book_id(i);
            reading_resume(app);
            break;
        }
    }
    app->bookshelf_selection = app->current_book;
    shelf_restore_active(app);
    shelf_rebuild(app, app->current_book);
    return 0;
}

int app_persistence_encode(const app_persisted_state_t *snapshot, char *buffer, size_t buffer_size) {
    int written;
    if (snapshot == NULL || buffer == NULL || buffer_size == 0 || snapshot->version != APP_PERSISTENCE_VERSION) {
        return -1;
    }

    written = snprintf(buffer,
                       buffer_size,
                       "AIPERSIST %d\n"
                       "current=%d\n"
                       "recent=%d\n"
                       "ids=%08" PRIx32 ",%08" PRIx32 ",%08" PRIx32 "\n"
                       "pages=%d,%d,%d\n"
                       "bookmarks=%d,%d,%d\n"
                       "reader_font=%d\n"
                       "font=%d\n"
                       "spacing=%d\n"
                       "margin=%d\n"
                       "indent=%d\n"
                       "bold=%d\n"
                       "turn=%d\n"
                       "refresh=%d\n"
                       "wifi=%d\n"
                       "city=%d\n"
                       "power=%d\n"
                       "system_font=%d\n",
                       snapshot->version,
                       snapshot->current_book,
                       snapshot->recent_book,
                       snapshot->book_ids[0], snapshot->book_ids[1], snapshot->book_ids[2],
                       snapshot->book_current_pages[0],
                       snapshot->book_current_pages[1],
                       snapshot->book_current_pages[2],
                       snapshot->book_bookmark_pages[0],
                       snapshot->book_bookmark_pages[1],
                       snapshot->book_bookmark_pages[2],
                       snapshot->reader_font_index,
                       snapshot->font_size_index,
                       snapshot->line_spacing_index,
                       snapshot->reader_margin_index,
                       snapshot->reader_indent_enabled,
                       snapshot->reader_bold_enabled,
                       snapshot->reader_page_turn_mode,
                       snapshot->reader_refresh_mode,
                       snapshot->wifi_connected,
                       snapshot->weather_city_index,
                       snapshot->power_saving_enabled,
                       snapshot->system_font_index);
    if (written < 0 || (size_t)written >= buffer_size) {
        if (buffer_size > 0) {
            buffer[0] = '\0';
        }
        return -1;
    }
    if (APP_BOOK_COUNT > 3) {
        int extra = snprintf(buffer + written, buffer_size - (size_t)written,
                             "ids_extra=%08" PRIx32 ",%08" PRIx32 ",%08" PRIx32
                             ",%08" PRIx32 ",%08" PRIx32 ",%08" PRIx32 "\n"
                             "pages_extra=%d,%d,%d,%d,%d,%d\n"
                             "bookmarks_extra=%d,%d,%d,%d,%d,%d\n"
                             "bookshelf_layout=%d\n"
                             "system_font_name=%s\n"
                             "bluetooth=%d\n"
                             "dictionary=%d\n",
                             snapshot->book_ids[3], snapshot->book_ids[4], snapshot->book_ids[5],
                             snapshot->book_ids[6], snapshot->book_ids[7], snapshot->book_ids[8],
                             snapshot->book_current_pages[3], snapshot->book_current_pages[4],
                             snapshot->book_current_pages[5], snapshot->book_current_pages[6],
                             snapshot->book_current_pages[7], snapshot->book_current_pages[8],
                             snapshot->book_bookmark_pages[3], snapshot->book_bookmark_pages[4],
                             snapshot->book_bookmark_pages[5], snapshot->book_bookmark_pages[6],
                             snapshot->book_bookmark_pages[7], snapshot->book_bookmark_pages[8],
                             snapshot->bookshelf_layout,
                             snapshot->system_font_name,
                             snapshot->bluetooth_enabled,
                             snapshot->dictionary_enabled);
        if (extra < 0 || (size_t)extra >= buffer_size - (size_t)written) {
            buffer[0] = '\0';
            return -1;
        }
        written += extra;
    }
    int styles = snprintf(buffer + written, buffer_size - (size_t)written,
                          "habits=%d,%d\noptions=%d,%d,%d,%d,%d,%d\n", snapshot->sleep_index, snapshot->goal_index, snapshot->paragraph_gap,
                          snapshot->hide_header, snapshot->hide_footer, snapshot->progress_bar,
                          snapshot->screensaver, snapshot->deep_sleep);
    if (styles < 0 || (size_t)styles >= buffer_size - (size_t)written) return -1;
    written += styles;
    return reading_encode(&snapshot->reading, buffer + written, buffer_size - (size_t)written);
}

int app_persistence_decode(const char *buffer, app_persisted_state_t *snapshot) {
    app_persisted_state_t parsed;
    int consumed = 0;
    int matched;
    if (buffer == NULL || snapshot == NULL) {
        return -1;
    }

    memset(&parsed, 0, sizeof(parsed));
    matched = sscanf(buffer,
                     "AIPERSIST %d\n"
                     "current=%d\n"
                     "recent=%d\n"
                     "ids=%" SCNx32 ",%" SCNx32 ",%" SCNx32 "\n"
                     "pages=%d,%d,%d\n"
                     "bookmarks=%d,%d,%d\n"
                     "reader_font=%d\n"
                     "font=%d\n"
                     "spacing=%d\n"
                     "margin=%d\n"
                     "indent=%d\n"
                     "bold=%d\n"
                     "turn=%d\n"
                     "refresh=%d\n"
                     "wifi=%d\n"
                     "city=%d\n"
                     "power=%d\n%n",
                     &parsed.version,
                     &parsed.current_book,
                     &parsed.recent_book,
                     &parsed.book_ids[0], &parsed.book_ids[1], &parsed.book_ids[2],
                     &parsed.book_current_pages[0], &parsed.book_current_pages[1],
                     &parsed.book_current_pages[2],
                     &parsed.book_bookmark_pages[0], &parsed.book_bookmark_pages[1],
                     &parsed.book_bookmark_pages[2],
                     &parsed.reader_font_index, &parsed.font_size_index,
                     &parsed.line_spacing_index, &parsed.reader_margin_index,
                     &parsed.reader_indent_enabled, &parsed.reader_bold_enabled,
                     &parsed.reader_page_turn_mode, &parsed.reader_refresh_mode,
                     &parsed.wifi_connected, &parsed.weather_city_index,
                     &parsed.power_saving_enabled, &consumed);
    if (matched == 23) goto parsed_ok;

    memset(&parsed, 0, sizeof(parsed));
    matched = sscanf(buffer,
                     "AIPERSIST %d\n"
                     "current=%d\n"
                     "recent=%d\n"
                     "pages=%d,%d,%d\n"
                     "bookmarks=%d,%d,%d\n"
                     "reader_font=%d\n"
                     "font=%d\n"
                     "spacing=%d\n"
                     "wifi=%d\n"
                     "city=%d\n"
                     "power=%d\n%n",
                     &parsed.version,
                     &parsed.current_book,
                     &parsed.recent_book,
                     &parsed.book_current_pages[0],
                     &parsed.book_current_pages[1],
                     &parsed.book_current_pages[2],
                     &parsed.book_bookmark_pages[0],
                     &parsed.book_bookmark_pages[1],
                     &parsed.book_bookmark_pages[2],
                     &parsed.reader_font_index,
                     &parsed.font_size_index,
                     &parsed.line_spacing_index,
                     &parsed.wifi_connected,
                     &parsed.weather_city_index,
                     &parsed.power_saving_enabled,
                     &consumed);
    if (matched != 15) {
        consumed = 0;
        memset(&parsed, 0, sizeof(parsed));
        matched = sscanf(buffer,
                         "AIPERSIST %d\n"
                         "current=%d\n"
                         "recent=%d\n"
                         "pages=%d,%d,%d\n"
                         "bookmarks=%d,%d,%d\n"
                         "font=%d\n"
                         "spacing=%d\n"
                         "wifi=%d\n"
                         "city=%d\n"
                         "power=%d\n%n",
                         &parsed.version,
                         &parsed.current_book,
                         &parsed.recent_book,
                         &parsed.book_current_pages[0],
                         &parsed.book_current_pages[1],
                         &parsed.book_current_pages[2],
                         &parsed.book_bookmark_pages[0],
                         &parsed.book_bookmark_pages[1],
                         &parsed.book_bookmark_pages[2],
                         &parsed.font_size_index,
                         &parsed.line_spacing_index,
                         &parsed.wifi_connected,
                         &parsed.weather_city_index,
                         &parsed.power_saving_enabled,
                         &consumed);
        if (matched != 14) {
            return -1;
        }
    }
parsed_ok:
    for (int i = 3; i < APP_BOOK_COUNT; i++) {
        parsed.book_bookmark_pages[i] = -1;
    }
    {
        int extra = 0;
        int system_font = 0;
        if (sscanf(buffer + consumed, "system_font=%d\n%n", &system_font, &extra) == 1) {
            parsed.system_font_index = system_font;
            consumed += extra;
        }
    }
    {
        int extra = 0;
        int extra_matched = sscanf(buffer + consumed,
                         "ids_extra=%" SCNx32 ",%" SCNx32 ",%" SCNx32
                         ",%" SCNx32 ",%" SCNx32 ",%" SCNx32 "\n"
                         "pages_extra=%d,%d,%d,%d,%d,%d\n"
                         "bookmarks_extra=%d,%d,%d,%d,%d,%d\n%n",
                         &parsed.book_ids[3], &parsed.book_ids[4], &parsed.book_ids[5],
                         &parsed.book_ids[6], &parsed.book_ids[7], &parsed.book_ids[8],
                         &parsed.book_current_pages[3], &parsed.book_current_pages[4],
                         &parsed.book_current_pages[5], &parsed.book_current_pages[6],
                         &parsed.book_current_pages[7], &parsed.book_current_pages[8],
                         &parsed.book_bookmark_pages[3], &parsed.book_bookmark_pages[4],
                         &parsed.book_bookmark_pages[5], &parsed.book_bookmark_pages[6],
                         &parsed.book_bookmark_pages[7], &parsed.book_bookmark_pages[8],
                         &extra);
        if (extra_matched == 18) {
            consumed += extra;
        }
    }
    {
        int extra = 0;
        if (sscanf(buffer + consumed, "bookshelf_layout=%d\n%n",
                   &parsed.bookshelf_layout, &extra) == 1) {
            consumed += extra;
        }
    }
    {
        static const char prefix[] = "system_font_name=";
        const char *line = buffer + consumed;
        if (strncmp(line, prefix, sizeof(prefix) - 1) == 0) {
            const char *value = line + sizeof(prefix) - 1;
            const char *newline = strchr(value, '\n');
            if (newline != NULL) {
                size_t length = (size_t)(newline - value);
                if (length >= sizeof(parsed.system_font_name)) {
                    length = sizeof(parsed.system_font_name) - 1;
                }
                memcpy(parsed.system_font_name, value, length);
                parsed.system_font_name[length] = '\0';
                consumed = (int)(newline - buffer) + 1;
            }
        }
    }
    {
        int extra = 0;
        if (sscanf(buffer + consumed, "bluetooth=%d\n%n",
                   &parsed.bluetooth_enabled, &extra) == 1) {
            consumed += extra;
        }
    }
    {
        int extra = 0;
        if (sscanf(buffer + consumed, "dictionary=%d\n%n",
                   &parsed.dictionary_enabled, &extra) == 1) {
            consumed += extra;
        }
    }
    if (!strncmp(buffer + consumed, "habits=", 7)) {
        int extra = 0;
        if (sscanf(buffer+consumed,"habits=%1d,%1d\n%n",&parsed.sleep_index,&parsed.goal_index,&extra)!=2 ||
            parsed.sleep_index>3 || parsed.goal_index>3) return -1;
        consumed += extra;
    }
    if (!strncmp(buffer + consumed, "options=", 8)) {
        int extra = 0;
        if (sscanf(buffer + consumed, "options=%1d,%1d,%1d,%1d,%1d,%1d\n%n",
                   &parsed.paragraph_gap, &parsed.hide_header, &parsed.hide_footer,
                   &parsed.progress_bar, &parsed.screensaver, &parsed.deep_sleep, &extra) != 6)
            return -1;
        consumed += extra;
    }
    if (parsed.version == 1) {
        parsed.reader_margin_index = 1;
        parsed.reader_indent_enabled = 1;
        parsed.bluetooth_enabled = 0;
        parsed.dictionary_enabled = 1;
        parsed.version = APP_PERSISTENCE_VERSION;
    } else if (parsed.version == 2) {
        parsed.bluetooth_enabled = 0;
        parsed.dictionary_enabled = 1;
        parsed.version = APP_PERSISTENCE_VERSION;
    } else if (parsed.version == 3) {
        parsed.version = APP_PERSISTENCE_VERSION;
    } else if (parsed.version == APP_PERSISTENCE_VERSION) {
        if (reading_decode(&parsed.reading, buffer + consumed)) return -1;
        consumed = (int)strlen(buffer);
    } else {
        return -1;
    }
    while (buffer[consumed] != '\0') {
        if (!isspace((unsigned char)buffer[consumed])) {
            return -1;
        }
        consumed++;
    }

    *snapshot = parsed;
    return 0;
}

int app_persistence_save_file(const char *path, const app_persisted_state_t *snapshot) {
    char encoded[APP_PERSISTENCE_TEXT_MAX];
    file_commit_t tx;
    if (!path || app_persistence_encode(snapshot, encoded, sizeof(encoded)) != 0 ||
        ensure_parent_dir(path) != 0 || file_commit_begin(&tx, path) != 0) return -1;
    size_t length = strlen(encoded);
    if (fwrite(encoded, 1, length, tx.file) != length) {
        file_commit_abort(&tx);
        return -1;
    }
    return file_commit_finish(&tx);
}

int app_persistence_load_file(const char *path, app_persisted_state_t *snapshot) {
    char encoded[APP_PERSISTENCE_TEXT_MAX];
    FILE *file;
    size_t read;
    if (path == NULL || snapshot == NULL) {
        return -1;
    }

    (void)file_commit_recover(path);
    file = fopen(path, "rb");
    if (file == NULL) {
        return -1;
    }
    read = fread(encoded, 1, sizeof(encoded) - 1, file);
    if (ferror(file)) {
        fclose(file);
        return -1;
    }
    if (!feof(file)) {
        fclose(file);
        return -1;
    }
    fclose(file);
    encoded[read] = '\0';

    return app_persistence_decode(encoded, snapshot);
}

int app_persistence_save_app_file(const char *path, const app_state_t *app) {
    app_persisted_state_t snapshot;
    if (path == NULL || app == NULL) {
        return -1;
    }
    app_persistence_capture(app, &snapshot);
    return app_persistence_save_file(path, &snapshot);
}

int app_persistence_load_app_file(const char *path, app_state_t *app) {
    app_persisted_state_t snapshot;
    if (path == NULL || app == NULL) {
        return -1;
    }
    if (app_persistence_load_file(path, &snapshot) != 0) {
        return -1;
    }
    return app_persistence_apply(app, &snapshot);
}

#ifdef ESP_PLATFORM
int app_persistence_save_nvs(const char *namespace_name, const char *key, const app_persisted_state_t *snapshot) {
    char encoded[APP_PERSISTENCE_TEXT_MAX];
    nvs_handle_t handle;
    esp_err_t err;
    if (namespace_name == NULL || key == NULL || snapshot == NULL) {
        return -1;
    }

    if (app_persistence_encode(snapshot, encoded, sizeof(encoded)) != 0) {
        return -1;
    }

    err = nvs_open(namespace_name, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        return -1;
    }
    err = nvs_set_str(handle, key, encoded);
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);
    return err == ESP_OK ? 0 : -1;
}

int app_persistence_load_nvs(const char *namespace_name, const char *key, app_persisted_state_t *snapshot) {
    char encoded[APP_PERSISTENCE_TEXT_MAX];
    nvs_handle_t handle;
    size_t required = sizeof(encoded);
    esp_err_t err;
    if (namespace_name == NULL || key == NULL || snapshot == NULL) {
        return -1;
    }

    err = nvs_open(namespace_name, NVS_READONLY, &handle);
    if (err != ESP_OK) {
        return -1;
    }
    err = nvs_get_str(handle, key, encoded, &required);
    nvs_close(handle);
    if (err != ESP_OK || required > sizeof(encoded)) {
        return -1;
    }
    return app_persistence_decode(encoded, snapshot);
}
#else
int app_persistence_save_nvs(const char *namespace_name, const char *key, const app_persisted_state_t *snapshot) {
    (void)namespace_name;
    (void)key;
    (void)snapshot;
    return -1;
}

int app_persistence_load_nvs(const char *namespace_name, const char *key, app_persisted_state_t *snapshot) {
    (void)namespace_name;
    (void)key;
    (void)snapshot;
    return -1;
}
#endif
