#include "app/reading_stats.h"
#include "app/power_policy.h"
#include "app/reading_position.h"
#include "app/shelf.h"
#include "app/reader_metrics.h"
#include "app/app_state.h"
#include "app/file_browser.h"
#include "app/reader_library.h"
#include "font/font.h"
#include "gfx/gfx.h"
#include "platform/esp_time_sync.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#ifdef READER_SIM_CACHE
#define BROWSER_ROOT "assets/books"
#else
#define BROWSER_ROOT "/sdcard"
#endif

#define HOME_ITEM_COUNT 6
#ifdef ESP_PLATFORM
#include "platform/esp_async_runtime.h"
#endif
#define READER_MENU_COUNT 14
#define READER_SETTINGS_COUNT 9
#define WEATHER_CITY_COUNT 3
#define WEATHER_SCROLL_STEP 120
#define WEATHER_SCROLL_MAX 190
#define CALENDAR_DAYS_IN_MONTH 30
#define SETTINGS_COUNT 11
static const char wifi_edit_characters[] =
    " ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_.@!#";

static app_page_t page_for_home_selection(int selection) {
    switch (selection) {
        case 0:
            return APP_PAGE_BOOKSHELF;
        case 1:
            return APP_PAGE_FILE_BROWSER;
        case 2:
            return APP_PAGE_WEATHER;
        case 3:
            return APP_PAGE_CALENDAR;
        case 4:
            return APP_PAGE_ENGLISH;
        case 5:
            return APP_PAGE_SETTINGS;
        default:
            return APP_PAGE_HOME;
    }
}

static int wrap_index(int value, int count) {
    if (value < 0) {
        return count - 1;
    }
    if (value >= count) {
        return 0;
    }
    return value;
}

static int clamp_page(int page, int total) {
    if (total <= 0 || page < 0) {
        return 0;
    }
    if (page >= total) {
        return total - 1;
    }
    return page;
}

static int chapter_page_for_selection(const app_state_t *app, int selection) {
    int total = reader_library_page_count(app->current_book);
    int page = reader_library_chapter_page(app->current_book, selection);
    return clamp_page(page, total);
}

static void sync_reader_page(app_state_t *app) {
    int total = reader_library_page_count(app->current_book);
    app->reader_page = clamp_page(app->reader_page, total);
    reading_move(app, app->reader_page);
}

static void record_english_answer(app_state_t *app, int known) {
    int word = app->english_word;
    int previous = app->english_answer_state[word];
    if (previous == 1) {
        app->english_known_count--;
    } else if (previous == 2) {
        app->english_review_count--;
    }
    app->english_answer_state[word] = known ? 1 : 2;
    if (known) {
        app->english_known_count++;
    } else {
        app->english_review_count++;
    }
    app->english_word = wrap_index(app->english_word + 1, APP_ENGLISH_WORD_COUNT);
    app->english_show_back = 0;
}

static int configure_reader_layout(const app_state_t *app) {
    reader_metrics_t metrics = reader_metrics(app);
    return reader_library_configure_layout_for_book(
        metrics.size, app->reader_font_index, metrics.width, metrics.height, metrics.line_height,
        app->reader_indent_enabled, app->reader_bold_enabled, app->paragraph_gap,
        app->current_book);
}

void app_sync_reader_library(app_state_t *app) {
    int book_count;
    if (app == NULL) {
        return;
    }
    (void)configure_reader_layout(app);
    book_count = reader_library_book_count();
    for (int i = 0; i < APP_BOOK_COUNT; i++) {
        app->book_pages[i] = i < book_count ? reader_library_page_count(i) : 0;
        if (i >= book_count) {
            app->book_current_pages[i] = 0;
            app->book_bookmark_pages[i] = -1;
        }
    }
    if (book_count == 0 && !reader_library_book_id(app->current_book)) {
        app->bookshelf_selection = 0;
        app->current_book = 0;
        app->reader_page = 0;
        return;
    }
    if (app->bookshelf_selection < 0 || app->bookshelf_selection >= book_count) {
        app->bookshelf_selection = 0;
    }
    if (!reader_library_book_id(app->current_book)) {
        app->current_book = 0;
    }
}

void app_init(app_state_t *app) {
    if (app == NULL) {
        return;
    }

    memset(app, 0, sizeof(*app));
    app->page = APP_PAGE_HOME;
    app->home_selection = 0;
    app->bookshelf_selection = 0;
    app->bookshelf_layout = 0;
    app->file_browser_selection = 0;
    app->file_browser_error = 0;
    app->reader_library_loading = 0;
    app->reader_library_progress = 0;
    app->current_book = 0;
    app->recent_book = -1;
    for (int i = 0; i < APP_BOOK_COUNT; i++) {
        app->book_pages[i] = 0;
        app->book_current_pages[i] = 0;
        app->book_bookmark_pages[i] = -1;
    }
    app->reader_page = 0;
    app->reader_page_turn_pending = 0;
    app->reader_background_pagination_active = 0;
    app->reader_background_pagination_progress = 0;
    app->reader_menu_open = 0;
    app->reader_menu_selection = 0;
    app->reader_catalog_open = 0;
    app->reader_catalog_selection = 0;
    app->reader_settings_selection = 0;
    app->reader_settings_editing = 0;
    app->reader_pending_font_size_index = 2;
    app->reader_pending_font_index = 0;
    app->reader_pending_line_spacing_index = 2;
    app->reader_pending_margin_index = 1;
    app->reader_pending_indent_enabled = 1;
    app->reader_pending_bold_enabled = 0;
    app->reader_pending_page_turn_mode = 0;
    app->reader_pending_refresh_mode = 0;
    app->reader_layout_apply_requested = 0;
    app->reader_margin_index = 1;
    app->reader_indent_enabled = 1;
    app->reader_bold_enabled = 0;
    app->reader_page_turn_mode = 0;
    app->reader_refresh_mode = 1;
    app->bookmark_added = 0;
    app->weather_refreshes = 0;
    app->weather_city_index = 0;
    app->weather_stale = 0;
    app->weather_last_updated_minutes = 15;
    app->weather_type = 0; /* sunny - default */
    app->weather_valid = 0;
    app->weather_temperature = 0;
    app->weather_humidity = 0;
    app->weather_text[0] = '\0';
    app->weather_error[0] = '\0';
    app->weather_wind[0] = '\0';
    app->weather_scroll = 0;
    app->calendar_month_offset = 0;
    app->calendar_selected_day = 21;
    app->calendar_detail_open = 0;
    app->english_word = 0;
    app->english_show_back = 0;
    app->english_known_count = 0;
    app->english_review_count = 0;
    for (int i = 0; i < APP_ENGLISH_WORD_COUNT; i++) {
        app->english_answer_state[i] = 0;
    }
    app->settings_selection = 0;
    app->bluetooth_enabled = 0;
    app->dictionary_enabled = 1;
    app->time_sync_requested = 0;
    app->update_check_requested = 0;
    app->reader_font_index = 0;
    app->reader_font_selection = 0;
    app->system_font_index = 0;
    app->system_font_selection = 0;
    app->font_size_index = 2;
    app->line_spacing_index = 2;
    app->wifi_connected = 0;
    app->time_synchronized = 0;
    app->battery_valid = 0;
    app->battery_percent = 0;
    app->wifi_setup_selection = 0;
    app->wifi_editor_active = 0;
    app->wifi_edit_char_index = 0;
    app->wifi_config_save_requested = 0;
    app->wifi_setup_stage = APP_WIFI_STAGE_NETWORKS;
    app->wifi_network_count = 0;
    app->wifi_network_selection = 0;
    app->wifi_scan_requested = 0;
    app->wifi_scan_in_progress = 0;
    memset(app->wifi_network_ssids, 0, sizeof(app->wifi_network_ssids));
    memset(app->wifi_network_rssi, 0, sizeof(app->wifi_network_rssi));
    memset(app->wifi_network_secure, 0, sizeof(app->wifi_network_secure));
    app->wifi_saved_count = 0;
    memset(app->wifi_saved_ssids, 0, sizeof(app->wifi_saved_ssids));
    app->wifi_ip[0] = '\0';
    app->wifi_ssid[0] = '\0';
    app->wifi_password[0] = '\0';
    app->power_saving_enabled = 1;
    app_sync_reader_library(app);
}

static int open_reader(app_state_t *app, int book, int from_files) {
    if (book < 0 || reading_select(app, book) < 0) return -1;
    app->search_jump = 0;
    app->reader_from_files = from_files;
    app->reader_page_turn_pending = 0;
    app->recent_book = book;
    app->page = APP_PAGE_READER;
    app->bookmark_list_open = app->jump_open = app->return_valid = 0;
    app->reader_menu_open = app->reader_menu_selection = 0;
    app->reader_catalog_open = app->reader_catalog_selection = 0;
    shelf_record(app, 1);
    return 0;
}

void app_continue_reading(app_state_t *app) {
    if (app->reader_library_loading) return;
    int book = shelf_latest();
    if (book < 0) book = app->recent_book;
    if (book >= 0 && book < reader_library_shelf_count() && !open_reader(app, book, 0))
        shelf_rebuild(app, book);
}

static void handle_home(app_state_t *app, app_button_t button) {
    if (button == APP_BUTTON_POWER) {
        app_continue_reading(app);
        return;
    }
    if (button == APP_BUTTON_UP) {
        app->home_selection = wrap_index(app->home_selection - 1, HOME_ITEM_COUNT);
    } else if (button == APP_BUTTON_DOWN) {
        app->home_selection = wrap_index(app->home_selection + 1, HOME_ITEM_COUNT);
    } else if (button == APP_BUTTON_HOME) {
        if (app->home_selection == 1) {
            app->file_browser_selection = 0;
            app->file_browser_error = file_browser_open(BROWSER_ROOT) < 0;
        }
        app->page = page_for_home_selection(app->home_selection);
        if (app->page == APP_PAGE_BOOKSHELF && !app->reader_library_loading)
            shelf_rebuild(app, app->recent_book);
    }
}

static void handle_bookshelf(app_state_t *app, app_button_t button) {
    if (app->reader_library_loading) return;
    int book_count = shelf_count();
    app->reader_open_error = 0;
    if (app->shelf_menu_open) {
        if (button == APP_BUTTON_UP || button == APP_BUTTON_DOWN)
            app->shelf_menu_row = wrap_index(app->shelf_menu_row + (button == APP_BUTTON_UP ? -1 : 1), 7);
        else if (button == APP_BUTTON_HOME) {
            if (app->shelf_menu_row==4 && book_count) {
                app->book_details=1;
                app->shelf_menu_open=0;
            } else app->reader_open_error = shelf_change(app) < 0;
        }
        else if (button == APP_BUTTON_POWER) app->shelf_menu_open = 0;
        return;
    }
    if (button == APP_BUTTON_POWER) {
        app->shelf_menu_open = 1;
        app->shelf_menu_row = 0;
        return;
    }
    if (book_count <= 0) return;
    if (button == APP_BUTTON_UP || button == APP_BUTTON_DOWN)
        app->bookshelf_selection = wrap_index(app->bookshelf_selection + (button == APP_BUTTON_UP ? -1 : 1), book_count);
    else if (button == APP_BUTTON_HOME)
        if (open_reader(app,shelf_book(app->bookshelf_selection),0)<0)
            app->reader_open_error = reader_library_open_error();
}

static void handle_file_browser(app_state_t *app, app_button_t button) {
    int count = file_browser_count();
    if (button == APP_BUTTON_UP && count > 0) {
        app->file_browser_selection = wrap_index(app->file_browser_selection - 1, count);
        app->file_browser_error = 0;
    } else if (button == APP_BUTTON_DOWN && count > 0) {
        app->file_browser_selection = wrap_index(app->file_browser_selection + 1, count);
        app->file_browser_error = 0;
    } else if (button == APP_BUTTON_POWER) {
        if (file_browser_at_root()) {
            app->page = APP_PAGE_HOME;
        } else {
            app->file_browser_error = file_browser_go_parent() < 0;
            app->file_browser_selection = 0;
        }
    } else if (button == APP_BUTTON_HOME && count > 0) {
        const file_browser_entry_t *entry = file_browser_entry(app->file_browser_selection);
        if (entry == NULL) {
            app->file_browser_error = 1;
        } else if (entry->is_directory) {
            app->file_browser_error = file_browser_enter_directory(app->file_browser_selection) < 0;
            app->file_browser_selection = 0;
        } else if (entry->is_text || entry->is_epub) {
            char path[FILE_BROWSER_PATH_MAX];
            int book = file_browser_entry_path(app->file_browser_selection, path, sizeof(path)) == 0
                ? reader_library_open_book_file(app->current_book, path) : -1;
            app->file_browser_error = open_reader(app,book,1)<0 ? reader_library_open_error() : 0;
        } else {
            app->file_browser_error = 2;
        }
    }
}

static void remember_jump(app_state_t *app) {
    app->return_position = (reading_mark_t){app->reader_page, app->reading.offset};
    app->return_valid = 1;
}

int app_jump_limit(const app_state_t *app) {
    if (app->jump_kind == 0) return 100;
    return app->jump_kind == 1 ? reader_library_page_count(app->current_book)
                               : reader_library_chapter_count(app->current_book);
}

static void handle_jump(app_state_t *app, app_button_t button) {
    int limit = app_jump_limit(app);
    if (button == APP_BUTTON_POWER) {
        app->jump_kind = (app->jump_kind + 1) % 3;
        app->jump_digit = 1;
        app->jump_value = app->jump_kind ? 1 : 0;
    } else if (button == APP_BUTTON_UP || button == APP_BUTTON_DOWN) {
        int min = app->jump_kind != 0;
        int64_t next = app->jump_value + (button == APP_BUTTON_UP ? 1LL : -1LL) * app->jump_digit;
        app->jump_value = next > limit ? limit : next < min ? min : (int)next;
    } else if (button == APP_BUTTON_HOME) {
        int page = app->jump_value - 1;
        int last = reader_library_page_count(app->current_book) - 1;
        if (app->jump_kind == 0) page = (int)((int64_t)last * app->jump_value / 100);
        if (app->jump_kind == 2) page = chapter_page_for_selection(app, page);
        remember_jump(app);
        reading_move(app, page);
        app->jump_open = 0;
    }
}

static void handle_reader(app_state_t *app, app_button_t button) {
    if (app->reader_resume_pending) return;
    if (app->jump_open) {
        handle_jump(app, button);
        return;
    }
    if (app->bookmark_list_open) {
        int count = app->reading.mark_count;
        if (!count) return;
        if (button == APP_BUTTON_UP || button == APP_BUTTON_DOWN) {
            app->bookmark_selection = wrap_index(app->bookmark_selection +
                (button == APP_BUTTON_UP ? -1 : 1), count);
        } else if (button == APP_BUTTON_HOME) {
            remember_jump(app);
            reading_mark_t mark = app->reading.marks[app->bookmark_selection];
            app->reading.page = mark.page;
            app->reading.offset = mark.offset;
            app->reading.chapter = -1;
            app->bookmark_list_open = 0;
            reading_resume(app);
        } else if (button == APP_BUTTON_POWER) {
            reading_remove_mark(app, app->bookmark_selection);
        }
        return;
    }
    if (app->reader_menu_open) {
        if (button == APP_BUTTON_UP) {
            app->reader_menu_selection = wrap_index(app->reader_menu_selection - 1, READER_MENU_COUNT);
        } else if (button == APP_BUTTON_DOWN) {
            app->reader_menu_selection = wrap_index(app->reader_menu_selection + 1, READER_MENU_COUNT);
        } else if (button == APP_BUTTON_POWER) {
            app->reader_menu_open = 0;
        } else if (button == APP_BUTTON_HOME) {
            if (app->reader_menu_selection >= 7 && app->reader_menu_selection < READER_MENU_COUNT) {
                static const int tools[] = {TOOL_WORD, TOOL_STATS, TOOL_STYLE, TOOL_IMAGES, TOOL_EXCERPT, TOOL_NOTES, TOOL_EXPORT};
                app_tool_open(app, tools[app->reader_menu_selection - 7]);
            } else if (app->reader_menu_selection == 0) {
                app->reader_menu_open = 0;
                app->reader_catalog_open = 0;
                app->reader_catalog_selection = app->reading.chapter > 0 ? app->reading.chapter : 0;
                app->page = APP_PAGE_READER_CATALOG;
            } else if (app->reader_menu_selection == 1) {
                reading_toggle_mark(app);
                app->reader_menu_open = app->bookmark_full;
            } else if (app->reader_menu_selection == 3) {
                app->bookmark_list_open = 1;
                app->bookmark_selection = 0;
                app->reader_menu_open = 0;
            } else if (app->reader_menu_selection == 4) {
                if (!reader_library_book_layout_complete(app->current_book)) return;
                app->reader_menu_open = 0;
                app->jump_open = 1;
                app->jump_kind = app->jump_value = 0;
                app->jump_digit = 1;
            } else if (app->reader_menu_selection == 5 && app->return_valid) {
                reading_mark_t target = app->return_position;
                remember_jump(app);
                app->reading.offset = target.offset;
                app->reading.page = target.page;
                reading_resume(app);
                app->reader_menu_open = 0;
            } else if (app->reader_menu_selection == 6) {
                app->manual_refresh ^= 1;
                app->reader_menu_open = 0;
            } else if (app->reader_menu_selection == 2) {
                app->reader_menu_open = 0;
                app->reader_catalog_open = 0;
                app->page = APP_PAGE_READER_SETTINGS;
                app->reader_settings_selection = 0;
                app->reader_settings_editing = 0;
                app->reader_pending_font_size_index = app->font_size_index;
            }
        }
        return;
    }

    if (button == APP_BUTTON_POWER) {
        return;
    } else if (button == APP_BUTTON_UP && app->reader_page > 0) {
        app->reader_page_turn_pending = 0;
        app->reader_page--;
        sync_reader_page(app);
    } else if (button == APP_BUTTON_DOWN && app->reader_page < reader_library_page_count(app->current_book) - 1) {
        app->reader_page_turn_pending = 0;
        app->reader_page++;
        sync_reader_page(app);
    } else if (button == APP_BUTTON_DOWN &&
               !reader_library_book_layout_complete(app->current_book)) {
        /*
         * The SD library initially exposes only the first few pages so a book
         * opens quickly. Remember a turn requested at that temporary boundary;
         * the background paginator will satisfy it as soon as the full page
         * table is committed.
         */
        app->reader_page_turn_pending = 1;
    } else if (button == APP_BUTTON_HOME) {
        app->reader_page_turn_pending = 0;
        app->bookmark_full = 0;
        app->reader_menu_open = 1;
        app->reader_menu_selection = 0;
        app->reader_catalog_open = 0;
    }
}

static void handle_reader_catalog(app_state_t *app, app_button_t button) {
    if (button == APP_BUTTON_UP) {
        app->reader_catalog_selection = wrap_index(app->reader_catalog_selection - 1, reader_library_chapter_count(app->current_book));
    } else if (button == APP_BUTTON_DOWN) {
        app->reader_catalog_selection = wrap_index(app->reader_catalog_selection + 1, reader_library_chapter_count(app->current_book));
    } else if (button == APP_BUTTON_POWER) {
        app->page = APP_PAGE_READER;
    } else if (button == APP_BUTTON_HOME) {
        remember_jump(app);
        app->reader_page = chapter_page_for_selection(app, app->reader_catalog_selection);
        sync_reader_page(app);
        app->page = APP_PAGE_READER;
    }
}

static void reset_reader_settings(app_state_t *app) {
    app->paragraph_gap = app->hide_header = app->hide_footer = app->progress_bar = 0;
    app->reader_font_index = 0;
    app->font_size_index = 2;
    app->line_spacing_index = 2;
    app->reader_margin_index = 1;
    app->reader_indent_enabled = 1;
    app->reader_bold_enabled = 0;
    app->reader_page_turn_mode = 0;
    app->reader_refresh_mode = 1;
}

void app_finish_background_pagination(app_state_t *app, int book_index) {
    if (!app || !reader_library_book_id(book_index)) return;
    int total = reader_library_page_count(book_index);
    if (book_index < APP_BOOK_COUNT) app->book_pages[book_index] = total;
    if (book_index != app->current_book) {
        reader_library_release_layout(book_index);
        return;
    }
    app->reader_pagination_failed = 0;
    if (app->reading.id == reader_library_book_id(book_index)) reading_resume(app);
    else sync_reader_page(app);
    if (app->reader_page_turn_pending && app->reader_page + 1 < total) {
        reading_move(app, app->reader_page + 1);
        reading_stats_tick(time(NULL), app->page == APP_PAGE_READER, 1, 1);
    }
    app->reader_page_turn_pending = 0;
}

static void handle_reader_settings(app_state_t *app, app_button_t button) {
    if (app->reader_settings_editing) {
        if (button == APP_BUTTON_UP) {
            switch (app->reader_settings_selection) {
                case 0:
                    if (app->reader_pending_font_size_index < 4) app->reader_pending_font_size_index++;
                    break;
                case 1:
                    if (app->reader_pending_font_index + 1 < font_manager_family_count()) app->reader_pending_font_index++;
                    break;
                case 2:
                    if (app->reader_pending_line_spacing_index < 3) app->reader_pending_line_spacing_index++;
                    break;
                case 3:
                    if (app->reader_pending_margin_index < 3) app->reader_pending_margin_index++;
                    break;
                case 4: app->reader_pending_indent_enabled = 1; break;
                case 5: app->reader_pending_bold_enabled = 1; break;
                case 6:
                    if (app->reader_pending_page_turn_mode < 2) app->reader_pending_page_turn_mode++;
                    break;
                case 7:
                    if (app->reader_pending_refresh_mode < 2) app->reader_pending_refresh_mode++;
                    break;
                default: break;
            }
        } else if (button == APP_BUTTON_DOWN) {
            switch (app->reader_settings_selection) {
                case 0:
                    if (app->reader_pending_font_size_index > 0) app->reader_pending_font_size_index--;
                    break;
                case 1:
                    if (app->reader_pending_font_index > 0) app->reader_pending_font_index--;
                    break;
                case 2:
                    if (app->reader_pending_line_spacing_index > 0) app->reader_pending_line_spacing_index--;
                    break;
                case 3:
                    if (app->reader_pending_margin_index > 0) app->reader_pending_margin_index--;
                    break;
                case 4: app->reader_pending_indent_enabled = 0; break;
                case 5: app->reader_pending_bold_enabled = 0; break;
                case 6:
                    if (app->reader_pending_page_turn_mode > 0) app->reader_pending_page_turn_mode--;
                    break;
                case 7:
                    if (app->reader_pending_refresh_mode > 0) app->reader_pending_refresh_mode--;
                    break;
                default: break;
            }
        } else if (button == APP_BUTTON_BACK) {
            app->reader_settings_editing = 0;
            switch (app->reader_settings_selection) {
                case 0:
                    if (app->font_size_index != app->reader_pending_font_size_index) app->reader_layout_apply_requested = 1;
                    app->font_size_index = app->reader_pending_font_size_index;
                    break;
                case 1:
                    if (app->reader_font_index != app->reader_pending_font_index) app->reader_layout_apply_requested = 1;
                    app->reader_font_index = app->reader_pending_font_index;
                    break;
                case 2:
                    if (app->line_spacing_index != app->reader_pending_line_spacing_index) app->reader_layout_apply_requested = 1;
                    app->line_spacing_index = app->reader_pending_line_spacing_index;
                    break;
                case 3:
                    if (app->reader_margin_index != app->reader_pending_margin_index) app->reader_layout_apply_requested = 1;
                    app->reader_margin_index = app->reader_pending_margin_index;
                    break;
                case 4:
                    if (app->reader_indent_enabled != app->reader_pending_indent_enabled) app->reader_layout_apply_requested = 1;
                    app->reader_indent_enabled = app->reader_pending_indent_enabled;
                    break;
                case 5:
                    if (app->reader_bold_enabled != app->reader_pending_bold_enabled) app->reader_layout_apply_requested = 1;
                    app->reader_bold_enabled = app->reader_pending_bold_enabled;
                    break;
                case 6: app->reader_page_turn_mode = app->reader_pending_page_turn_mode; break;
                case 7: app->reader_refresh_mode = app->reader_pending_refresh_mode; break;
                default: break;
            }
        } else if (button == APP_BUTTON_POWER) {
            app->reader_settings_editing = 0;
            app->page = APP_PAGE_READER;
        }
        return;
    }

    if (button == APP_BUTTON_UP) {
        app->reader_settings_selection = wrap_index(app->reader_settings_selection - 1, READER_SETTINGS_COUNT);
    } else if (button == APP_BUTTON_DOWN) {
        app->reader_settings_selection = wrap_index(app->reader_settings_selection + 1, READER_SETTINGS_COUNT);
    } else if (button == APP_BUTTON_POWER) {
        app->page = APP_PAGE_READER;
    } else if (button == APP_BUTTON_HOME) {
        if (app->reader_settings_selection == 1) {
            app->reader_font_selection = app->reader_font_index;
            app->reader_settings_editing = 0;
            app->page = APP_PAGE_READER_FONT;
        } else if (app->reader_settings_selection < 8) {
            app->reader_pending_font_size_index = app->font_size_index;
            app->reader_pending_font_index = app->reader_font_index;
            app->reader_pending_line_spacing_index = app->line_spacing_index;
            app->reader_pending_margin_index = app->reader_margin_index;
            app->reader_pending_indent_enabled = app->reader_indent_enabled;
            app->reader_pending_bold_enabled = app->reader_bold_enabled;
            app->reader_pending_page_turn_mode = app->reader_page_turn_mode;
            app->reader_pending_refresh_mode = app->reader_refresh_mode;
            app->reader_settings_editing = 1;
        } else {
            reset_reader_settings(app);
            app->reader_layout_apply_requested = 1;
        }
    }
}

static void handle_secondary_page(app_state_t *app, app_button_t button) {
    switch (app->page) {
        case APP_PAGE_WEATHER:
            if (button == APP_BUTTON_UP) {
                app->weather_city_index = wrap_index(app->weather_city_index - 1, WEATHER_CITY_COUNT);
                app->weather_scroll -= WEATHER_SCROLL_STEP;
                if (app->weather_scroll < 0) {
                    app->weather_scroll = 0;
                }
                app->weather_stale = 1;
            } else if (button == APP_BUTTON_DOWN) {
                app->weather_city_index = wrap_index(app->weather_city_index + 1, WEATHER_CITY_COUNT);
                app->weather_scroll += WEATHER_SCROLL_STEP;
                if (app->weather_scroll > WEATHER_SCROLL_MAX) {
                    app->weather_scroll = WEATHER_SCROLL_MAX;
                }
                app->weather_stale = 1;
            } else if (button == APP_BUTTON_HOME && app->wifi_connected) {
                app->weather_refreshes++;
                app->weather_stale = 0;
                app->weather_last_updated_minutes = 0;
            } else if (button == APP_BUTTON_HOME) {
                app->weather_stale = 1;
                app->weather_last_updated_minutes += 30;
            }
            break;
        case APP_PAGE_CALENDAR:
            if (app->calendar_detail_open) {
                if (button == APP_BUTTON_UP) {
                    app->calendar_selected_day -= 7;
                    if (app->calendar_selected_day < 1) {
                        app->calendar_selected_day = 1;
                    }
                } else if (button == APP_BUTTON_DOWN) {
                    app->calendar_selected_day += 7;
                    if (app->calendar_selected_day > CALENDAR_DAYS_IN_MONTH) {
                        app->calendar_selected_day = CALENDAR_DAYS_IN_MONTH;
                    }
                } else if (button == APP_BUTTON_HOME) {
                    app->calendar_detail_open = 0;
                }
            } else if (button == APP_BUTTON_UP) {
                app->calendar_month_offset--;
                app->calendar_selected_day = 21;
            } else if (button == APP_BUTTON_DOWN) {
                app->calendar_month_offset++;
                app->calendar_selected_day = 21;
            } else if (button == APP_BUTTON_HOME) {
                app->calendar_detail_open = 1;
            }
            break;
        case APP_PAGE_ENGLISH:
            if (app->english_show_back && button == APP_BUTTON_UP) {
                record_english_answer(app, 0);
            } else if (app->english_show_back && button == APP_BUTTON_DOWN) {
                record_english_answer(app, 1);
            } else if (button == APP_BUTTON_UP) {
                app->english_word = wrap_index(app->english_word - 1, APP_ENGLISH_WORD_COUNT);
                app->english_show_back = 0;
            } else if (button == APP_BUTTON_DOWN) {
                app->english_word = wrap_index(app->english_word + 1, APP_ENGLISH_WORD_COUNT);
                app->english_show_back = 0;
            } else if (button == APP_BUTTON_HOME) {
                app->english_show_back = !app->english_show_back;
            }
            break;
        case APP_PAGE_SETTINGS:
            if (button == APP_BUTTON_UP) {
                app->settings_selection = wrap_index(app->settings_selection - 1, SETTINGS_COUNT);
            } else if (button == APP_BUTTON_DOWN) {
                app->settings_selection = wrap_index(app->settings_selection + 1, SETTINGS_COUNT);
            } else if (button == APP_BUTTON_HOME) {
                switch (app->settings_selection) {
                    case 0:
                        app->page = APP_PAGE_WIFI_SETUP;
                        app->wifi_setup_selection = 0;
                        app->wifi_editor_active = 0;
                        app->wifi_edit_char_index = 0;
                        app->wifi_setup_stage = APP_WIFI_STAGE_NETWORKS;
                        app->wifi_scan_requested = 0;
                        break;
                    case 1:
                        app->bluetooth_enabled = !app->bluetooth_enabled;
                        break;
                    case 2:
                        app->weather_city_index = wrap_index(app->weather_city_index + 1, WEATHER_CITY_COUNT);
                        break;
                    case 3:
                        /* NTP runs on boot after Wi-Fi setup; expose a user-visible request state. */
                        app->time_sync_requested = 1;
                        break;
                    case 4:
                        app->power_saving_enabled = !app->power_saving_enabled;
                        break;
                    case 5:
                        app->storage_revision++;
                        app->storage_row = app->storage_status = 0;
                        app->storage_book = app->current_book;
                        app->storage_view = 1;
                        app->page = APP_PAGE_ABOUT;
                        break;
                    case 6:
                        app->dictionary_enabled = !app->dictionary_enabled;
                        break;
                    case 7:
                        app->storage_view = 0;
                        app->page = APP_PAGE_ABOUT;
                        break;
                    case 8:
                        app->update_check_requested = !app->update_check_requested;
                        break;
                    case 9:
                        app->system_font_selection = app->system_font_index;
                        app->page = APP_PAGE_SYSTEM_FONT;
                        break;
                    case 10:
                        app->bookshelf_layout = wrap_index(app->bookshelf_layout + 1, 2);
                        break;
                    default:
                        break;
                }
            }
            break;
        case APP_PAGE_SYSTEM_FONT:
            if (button == APP_BUTTON_UP) {
                app->system_font_selection = wrap_index(app->system_font_selection - 1,
                                                        font_manager_family_count());
            } else if (button == APP_BUTTON_DOWN) {
                app->system_font_selection = wrap_index(app->system_font_selection + 1,
                                                        font_manager_family_count());
            } else if (button == APP_BUTTON_HOME) {
                app->system_font_index = app->system_font_selection;
                font_manager_set_system_family(app->system_font_index);
                app->page = APP_PAGE_SETTINGS;
            }
            break;
        case APP_PAGE_READER_FONT:
            if (button == APP_BUTTON_UP) {
                app->reader_font_selection = wrap_index(app->reader_font_selection - 1,
                                                        font_manager_family_count());
            } else if (button == APP_BUTTON_DOWN) {
                app->reader_font_selection = wrap_index(app->reader_font_selection + 1,
                                                        font_manager_family_count());
            } else if (button == APP_BUTTON_HOME) {
                if (app->reader_font_index != app->reader_font_selection) {
                    app->reader_layout_apply_requested = 1;
                }
                app->reader_font_index = app->reader_font_selection;
                app->reader_pending_font_index = app->reader_font_index;
                app->page = APP_PAGE_READER_SETTINGS;
            }
            break;
        case APP_PAGE_WIFI_SETUP:
            if (app->wifi_setup_stage == APP_WIFI_STAGE_KEYBOARD) {
                int length = (int)strlen(app->wifi_password);
                int char_count = (int)strlen(wifi_edit_characters);
                if (button == APP_BUTTON_UP) {
                    app->wifi_edit_char_index = wrap_index(app->wifi_edit_char_index - 1, char_count);
                } else if (button == APP_BUTTON_DOWN) {
                    app->wifi_edit_char_index = wrap_index(app->wifi_edit_char_index + 1, char_count);
                } else if (button == APP_BUTTON_HOME && length < 64) {
                    app->wifi_password[length] = wifi_edit_characters[app->wifi_edit_char_index];
                    app->wifi_password[length + 1] = '\0';
                } else if (button == APP_BUTTON_POWER && length > 0) {
                    app->wifi_password[length - 1] = '\0';
                }
            } else if (app->wifi_setup_stage == APP_WIFI_STAGE_CONFIRM) {
                if (button == APP_BUTTON_UP || button == APP_BUTTON_DOWN) {
                    app->wifi_setup_selection = 1 - app->wifi_setup_selection;
                } else if (button == APP_BUTTON_HOME && app->wifi_setup_selection == 0) {
                    app->wifi_setup_stage = APP_WIFI_STAGE_KEYBOARD;
                    app->wifi_editor_active = 1;
                } else if (button == APP_BUTTON_HOME && app->wifi_ssid[0] != '\0') {
                    app->wifi_config_save_requested = 1;
                }
            } else if (!app->wifi_scan_in_progress) {
                int network_count = app->wifi_saved_count + app->wifi_network_count;
                if (button == APP_BUTTON_UP && network_count > 0) {
                    app->wifi_network_selection = wrap_index(app->wifi_network_selection - 1,
                                                             network_count);
                } else if (button == APP_BUTTON_DOWN && network_count > 0) {
                    app->wifi_network_selection = wrap_index(app->wifi_network_selection + 1,
                                                             network_count);
                } else if (button == APP_BUTTON_HOME && network_count > 0) {
                    if (app->wifi_network_selection < app->wifi_saved_count) {
                        snprintf(app->wifi_ssid, sizeof(app->wifi_ssid), "%s",
                                 app->wifi_saved_ssids[app->wifi_network_selection]);
                        if (esp_time_sync_load_saved_password(app->wifi_ssid,
                                                              app->wifi_password,
                                                              sizeof(app->wifi_password)) != 0) {
                            app->wifi_password[0] = '\0';
                        }
                        app->wifi_setup_stage = APP_WIFI_STAGE_CONFIRM;
                        app->wifi_setup_selection = 1;
                        app->wifi_editor_active = 0;
                    } else {
                        int scanned = app->wifi_network_selection - app->wifi_saved_count;
                        snprintf(app->wifi_ssid, sizeof(app->wifi_ssid), "%s",
                                 app->wifi_network_ssids[scanned]);
                        app->wifi_password[0] = '\0';
                        app->wifi_setup_stage = APP_WIFI_STAGE_KEYBOARD;
                        app->wifi_editor_active = 1;
                        app->wifi_edit_char_index = 0;
                    }
                } else if (button == APP_BUTTON_POWER) {
                    app->wifi_scan_requested = 1;
                }
            }
            break;
        case APP_PAGE_READER_SETTINGS:
            handle_reader_settings(app, button);
            break;
        default:
            break;
    }
}

int app_apply_pending_reader_layout(app_state_t *app) {
    if (app == NULL || !app->reader_layout_apply_requested ||
        app->page == APP_PAGE_READER_SETTINGS) {
        return 0;
    }
    app->reader_layout_apply_requested = 0;
    app->reader_pagination_failed = 0;
    if (!app->reader_resume_pending && (!app->reading.id || app->reading.page != app->reader_page))
        sync_reader_page(app);
    app_sync_reader_library(app);
    reading_resume(app);
    return 1;
}

int app_idle_seconds(const app_state_t *a) {
    static const int seconds[] = {POWER_IDLE_SLEEP_MS/1000,60,180,300};
    int timeout = seconds[a->sleep_index & 3];
    return a->page == APP_PAGE_READER && !a->tool && !a->reader_menu_open && timeout < 120 ? 120 : timeout;
}

static void storage_button(app_state_t *a, app_button_t b) {
    if (a->reader_library_loading && b==APP_BUTTON_POWER) {
        reader_library_cancel();
        return;
    }
    a->storage_status = 0;
    if (a->reader_library_loading || a->reader_background_pagination_active || a->reindex_requested
#ifdef ESP_PLATFORM
        || esp_async_pagination_snapshot().phase != ESP_ASYNC_IDLE
#endif
    ) { a->storage_status = 2; return; }
    int count = reader_library_shelf_count();
    if (a->storage_book >= count || a->storage_book < 0) a->storage_book = 0;
    if (b == APP_BUTTON_UP || b == APP_BUTTON_DOWN)
        a->storage_row = wrap_index(a->storage_row + (b == APP_BUTTON_UP ? -1 : 1),4);
    if (a->storage_row == 2 && count && (b == APP_BUTTON_POWER ||
        b == APP_BUTTON_UP_HOLD || b == APP_BUTTON_DOWN_HOLD)) {
        int step = b == APP_BUTTON_POWER ? 1 : b == APP_BUTTON_UP_HOLD ? -10 : 10;
        a->storage_book = (a->storage_book + count + step % count) % count;
    }
    if (b != APP_BUTTON_HOME) return;
    if (!a->storage_row) {
        a->file_browser_selection = 0;
        a->file_browser_error = file_browser_open(BROWSER_ROOT) < 0;
        a->page = APP_PAGE_FILE_BROWSER;
        return;
    }
    a->storage_revision++;
#ifdef ESP_PLATFORM
    if (a->storage_row>=2) {
        if (a->storage_row==2 && !count) { a->storage_status=-1; return; }
        a->reindex_requested=a->storage_row==2?a->storage_book+2:1;
        return;
    }
#endif
    int rc = a->storage_row == 1 ? reader_library_cleanup() :
        reader_library_rebuild(a->storage_row == 2 ? a->storage_book : -1);
    if (!rc && a->storage_row == 3) {
#ifdef ESP_PLATFORM
        a->reindex_requested = 1;
#else
        rc = reader_library_load_external_books() < 0 ? -1 : 0;
        if (!rc) app_sync_reader_library(a);
#endif
    }
    a->storage_status = rc ? -1 : 1;
}

static void dispatch_button(app_state_t *app, app_button_t button) {
    if (app->page==APP_PAGE_BOOKSHELF && app->book_details) {
        if (button==APP_BUTTON_BACK || button==APP_BUTTON_POWER) app->book_details=0;
        if (button==APP_BUTTON_HOME && !app->reader_library_loading) {
            app->book_details=0;
            handle_bookshelf(app,button);
        }
        return;
    }
    if (app->page == APP_PAGE_ABOUT) {
        if (button == APP_BUTTON_BACK) app->page = APP_PAGE_SETTINGS;
        else if (app->storage_view) storage_button(app,button);
        return;
    }
    if (app->page == APP_PAGE_SETTINGS && app->settings_selection == 4 &&
        (button == APP_BUTTON_UP_HOLD || button == APP_BUTTON_DOWN_HOLD)) {
        app->sleep_index = (app->sleep_index + (button == APP_BUTTON_UP_HOLD ? 3 : 1)) % 4;
        return;
    }
    if (app && app->page == APP_PAGE_READER && app->search_jump && !app->tool &&
        !app->reader_menu_open && !app->jump_open && !app->bookmark_list_open) {
        if (button == APP_BUTTON_POWER) { app->tool = TOOL_RESULTS; app->search_jump = 0; return; }
        if (button == APP_BUTTON_UP_HOLD || button == APP_BUTTON_DOWN_HOLD) {
            int row = app->tool_row + (button == APP_BUTTON_UP_HOLD ? -1 : 1);
            if (row >= 0 && row < app->search.count) {
                app->tool_row = row;
                reading_move(app,app->search.pages[row]);
            } else if (row == app->search.count && app->search.more) {
                app->tool = TOOL_RESULTS;
                app->search_jump = 0;
                app->tool_row = row;
            }
            return;
        }
        app->search_jump = 0;
    }
    if (app && app->page == APP_PAGE_READER && app->tool) {
        app_tool_button(app, button);
        return;
    }
    if (app && app->page == APP_PAGE_SETTINGS && button == APP_BUTTON_POWER &&
        (app->settings_selection == 4 || app->settings_selection == 10)) {
        if (app->settings_selection == 4) app->deep_sleep ^= 1;
        if (app->settings_selection == 10) app->screensaver = (app->screensaver + 1) % 4;
        return;
    }
    if (app == NULL) {
        return;
    }

    if (button == APP_BUTTON_UP_HOLD || button == APP_BUTTON_DOWN_HOLD) {
        int direction = button == APP_BUTTON_UP_HOLD ? -1 : 1;
        int *selection = NULL;
        int count = 0, step = 0;
        if (app->page == APP_PAGE_READER && app->jump_open) {
            app->jump_digit = app->jump_digit <= app_jump_limit(app) / 10 ? app->jump_digit * 10 : 1;
            return;
        }
        if (app->page == APP_PAGE_READER_CATALOG) {
            selection = &app->reader_catalog_selection;
            count = reader_library_chapter_count(app->current_book);
            step = 14;
        } else if (app->page == APP_PAGE_BOOKSHELF && !app->shelf_menu_open && !app->reader_library_loading) {
            selection = &app->bookshelf_selection;
            count = shelf_count();
            step = APP_BOOK_COUNT;
        } else if (app->page == APP_PAGE_FILE_BROWSER) {
            selection = &app->file_browser_selection;
            count = file_browser_count();
            step = 8;
        } else if (app->page == APP_PAGE_READER && !app->reader_menu_open &&
                   !app->bookmark_list_open && app->reader_page_turn_mode != 2) {
            int turns = app->reader_page_turn_mode == 1 ? 5 : 1;
            while (turns--) handle_reader(app, direction > 0 ? APP_BUTTON_DOWN : APP_BUTTON_UP);
        }
        if (selection && count) *selection = clamp_page(*selection + step * direction, count);
        return;
    }
    if (button == APP_BUTTON_BACK) {
        if (app->page == APP_PAGE_BOOKSHELF && app->shelf_menu_open) {
            app->shelf_menu_open = 0;
            return;
        }
        if (app->page == APP_PAGE_READER_SETTINGS && app->reader_settings_editing) {
            handle_reader_settings(app, button);
            return;
        }
        switch (app->page) {
            case APP_PAGE_HOME:
                return;
            case APP_PAGE_FILE_BROWSER:
                handle_file_browser(app, APP_BUTTON_POWER);
                return;
            case APP_PAGE_READER:
                app->reader_page_turn_pending = 0;
                if (app->jump_open) {
                    app->jump_open = 0;
                } else if (app->bookmark_list_open) {
                    app->bookmark_list_open = 0;
                } else if (app->reader_menu_open) {
                    app->reader_menu_open = 0;
                } else {
                    shelf_record(app, 0);
                    app->reader_open_error = reading_backup(&app->reading) < 0;
                    shelf_rebuild(app, app->current_book);
                    app->page = app->reader_from_files ? APP_PAGE_FILE_BROWSER : APP_PAGE_BOOKSHELF;
                }
                return;
            case APP_PAGE_READER_CATALOG:
            case APP_PAGE_READER_SETTINGS:
                app->page = APP_PAGE_READER;
                return;
            case APP_PAGE_READER_FONT:
                app->page = APP_PAGE_READER_SETTINGS;
                return;
            case APP_PAGE_BOOKSHELF:
            case APP_PAGE_WEATHER:
            case APP_PAGE_CALENDAR:
            case APP_PAGE_ENGLISH:
            case APP_PAGE_SETTINGS:
            case APP_PAGE_SYSTEM_FONT:
            case APP_PAGE_ABOUT:
            default:
                app->page = app->page == APP_PAGE_SYSTEM_FONT ? APP_PAGE_SETTINGS : APP_PAGE_HOME;
                return;
            case APP_PAGE_WIFI_SETUP:
                if (app->wifi_setup_stage == APP_WIFI_STAGE_KEYBOARD) {
                    app->wifi_editor_active = 0;
                    app->wifi_setup_stage = APP_WIFI_STAGE_CONFIRM;
                    app->wifi_setup_selection = 1;
                } else if (app->wifi_setup_stage == APP_WIFI_STAGE_CONFIRM) {
                    app->wifi_setup_stage = APP_WIFI_STAGE_NETWORKS;
                } else {
                    app->page = APP_PAGE_SETTINGS;
                }
                return;
        }
    }

    if (button == APP_BUTTON_POWER && app->page != APP_PAGE_HOME && app->page != APP_PAGE_BOOKSHELF && app->page != APP_PAGE_FILE_BROWSER && app->page != APP_PAGE_READER && app->page != APP_PAGE_READER_CATALOG && app->page != APP_PAGE_WIFI_SETUP) {
        app->page = APP_PAGE_HOME;
        return;
    }

    switch (app->page) {
        case APP_PAGE_HOME:
            handle_home(app, button);
            break;
        case APP_PAGE_BOOKSHELF:
            handle_bookshelf(app, button);
            break;
        case APP_PAGE_FILE_BROWSER:
            handle_file_browser(app, button);
            break;
        case APP_PAGE_READER:
            handle_reader(app, button);
            break;
        case APP_PAGE_READER_CATALOG:
            handle_reader_catalog(app, button);
            break;
        case APP_PAGE_READER_SETTINGS:
            handle_reader_settings(app, button);
            break;
        default:
            handle_secondary_page(app, button);
            break;
    }
}

void app_handle_button(app_state_t *app, app_button_t button) {
    if (!app) return;
    int old = app->reader_page;
    int turn = app->page == APP_PAGE_READER && !app->reader_menu_open &&
        !app->tool && !app->jump_open && !app->bookmark_list_open &&
        (button == APP_BUTTON_DOWN || button == APP_BUTTON_DOWN_HOLD);
    reading_stats_select(app->reading.id);
    dispatch_button(app, button);
    if (app->page != APP_PAGE_SETTINGS || app->settings_selection != 8)
        app->update_check_requested = 0;
    int reading = app->page == APP_PAGE_READER && !app->reader_menu_open &&
        !app->tool && !app->jump_open && !app->bookmark_list_open && !app->reader_resume_pending;
    reading_stats_tick(time(NULL), reading, 1, turn && app->reader_page > old ?
                       (unsigned)(app->reader_page - old) : 0);
}
