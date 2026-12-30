#include "platform/esp_maintenance.h"
#include "platform/reader_info.h"
#include "platform/esp_weather.h"
#include "esp_system.h"
#include "platform/esp_upgrade.h"
#include "ui/reader_image.h"
#include "app/reading_stats.h"
#include "platform/file_commit.h"
#include "app/shelf.h"
#include "app/power_policy.h"
#include "platform/esp_state_store.h"
#include "platform/esp_device_services.h"
#include "platform/esp_reader_tasks.h"
#include "app/reader_library.h"
#include "app/app_state.h"
#include "font/font.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "gfx/gfx.h"
#include "platform/esp_display.h"
#include "platform/esp_input.h"
#include "platform/esp_power.h"
#include "platform/esp_board_config.h"
#include "platform/esp_battery.h"
#include "platform/esp_async_runtime.h"
#include "platform/esp_config_backup.h"
#include "platform/esp_sd.h"
#include "platform/esp_time_sync.h"
#include "platform/esp_web_admin.h"
#include "platform/storage_io.h"
#include "ui/pages.h"

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "nvs_flash.h"

static const char *TAG = "ai_mobile";

#define ESP_SD_FONT_DIRECTORY ESP_SD_MOUNT_POINT "/fonts"

static void init_nvs_storage(void) {
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "NVS partition needs erase before initialization: %s", esp_err_to_name(err));
        if (nvs_flash_erase() == ESP_OK) {
            err = nvs_flash_init();
        }
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "NVS persistence unavailable: %s", esp_err_to_name(err));
    }
}

static void log_memory(const char *stage) {
    const uint32_t internal = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    const uint32_t external = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
    ESP_LOGI(TAG, "memory %s: internal free/min=%u/%u B, PSRAM free/min=%u/%u B",
             stage, (unsigned)heap_caps_get_free_size(internal),
             (unsigned)heap_caps_get_minimum_free_size(internal),
             (unsigned)heap_caps_get_free_size(external),
             (unsigned)heap_caps_get_minimum_free_size(external));
}

void app_main(void) {
    const int64_t boot_start_us = esp_timer_get_time();
    unsigned int turn_count = 0;
    int64_t turn_total_us = 0;
    int64_t turn_max_us = 0;
    static app_state_t app;
    gfx_framebuffer_t *fb;
    esp_display_t display;
    esp_input_t input;
    esp_sd_t sd;
    font_t font;
    int sd_mounted = 0;
    int first_index = 1;
    int64_t last_activity_us;

    ESP_LOGI(TAG, "booting ESP32 E-Ink reader firmware");

    esp_async_runtime_init();

    fb = heap_caps_malloc(sizeof(*fb), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (fb == NULL) {
        ESP_LOGE(TAG, "failed to allocate %u-byte framebuffer in PSRAM",
                 (unsigned int)sizeof(*fb));
        return;
    }
    ESP_LOGI(TAG, "allocated %u-byte framebuffer in PSRAM",
             (unsigned int)sizeof(*fb));

    init_nvs_storage();
    storage_io_init();
    sd_mounted = esp_sd_init(&sd) == 0;
    if (sd_mounted) {
        if (maintenance_recover()) {
            ESP_LOGE(TAG,"reader backup recovery incomplete; SD writes disabled");
            sd_mounted=0;
        }
    }
    if (sd_mounted) {
        file_commit_recover_directory(ESP_SD_BOOK_DIRECTORY);
        file_commit_recover_directory(ESP_SD_FONT_DIRECTORY);
        int font_count = font_manager_load_dir(ESP_SD_FONT_DIRECTORY);
        ESP_LOGI(TAG, "cataloged %d external font file(s) from %s",
                 font_count > 0 ? font_count : 0, ESP_SD_FONT_DIRECTORY);
        if (esp_config_backup_restore_platform() == 0) {
            ESP_LOGI(TAG, "restored missing platform configuration from SD");
        }
    }
    setenv("TZ", ESP_TIMEZONE, 1);
    tzset();
    app_init(&app);
    esp_store_restore(&app, sd_mounted);
    app_sync_reader_library(&app);
    app.wifi_connected = esp_time_sync_wifi_connected();
    app.time_synchronized = esp_time_sync_is_ready();
    {
        int battery_mv;
        app.battery_valid = esp_battery_read_percent(&app.battery_percent,
                                                     &battery_mv) == 0;
        reader_info_power(app.battery_percent,app.battery_valid ? battery_mv : 0);
        if (app.battery_valid) reading_stats_battery(time(NULL),battery_mv,app.battery_percent);
    }
    gfx_init(fb);
    esp_display_init(&display);
    esp_input_init(&input);
    esp_power_init(app.power_saving_enabled);
    esp_display_set_energy_saving(&display, app_display_energy_level(&app));
    if (!font_load_default(&font)) {
        ESP_LOGE(TAG, "failed to load built-in bitmap font");
        heap_caps_free(fb);
        return;
    }

    int64_t render_start_us = esp_timer_get_time();
    ui_render_page(fb, &app, &font);
    int64_t present_start_us = esp_timer_get_time();
    int first_frame_ok = esp_display_present(&display, fb) == 0;
    if (!first_frame_ok) {
        ESP_LOGE(TAG, "failed to present first frame");
    } else {
        int64_t visible_us = esp_timer_get_time();
        ESP_LOGI(TAG, "first frame: init=%lldms render=%lldms display=%lldms total=%lldms",
                 (long long)((render_start_us - boot_start_us) / 1000),
                 (long long)((present_start_us - render_start_us) / 1000),
                 (long long)((visible_us - present_start_us) / 1000),
                 (long long)((visible_us - boot_start_us) / 1000));
    }
    log_memory("first frame");
    if (esp_store_start(sd_mounted) != 0) {
        ESP_LOGW(TAG, "background app state save unavailable; using synchronous fallback");
    }
    if (esp_reader_start_prefetch() != 0) {
        ESP_LOGW(TAG, "reader page prefetch task unavailable");
    }

    esp_upgrade_power(app.battery_valid,app.battery_percent);
    last_activity_us = esp_timer_get_time();

    if (sd_mounted) {
        (void)esp_reader_index(&app);
    }

    ESP_LOGI(TAG, "input loop ready: %lldms",
             (long long)((esp_timer_get_time() - boot_start_us) / 1000));
    esp_upgrade_confirm(first_frame_ok && display.hardware_ready && input.event_queue && input.scan_task_started);
    esp_services_start(&app, sd_mounted);
    while (1) {
        maintenance_poll(&app);
        if (esp_web_admin_refresh_password() && app.page==APP_PAGE_WIFI_SETUP) {
            ui_render_page(fb,&app,&font);
            esp_display_present(&display,fb);
        }
        if (!app.reader_library_loading && !esp_upgrade_busy() && esp_web_admin_reboot_due()) {
            reading_stats_tick(time(NULL),0,0,0);
            if (!esp_store_save_now(&app) && !reading_stats_save()) esp_restart();
            ESP_LOGW(TAG,"Wi-Fi restart deferred because state save failed");
        }
        if (esp_upgrade_reboot_due()) {
            reading_stats_tick(time(NULL), 0, 0, 0);
            int saved = !esp_store_save_now(&app) && !reading_stats_save();
            if (esp_upgrade_activate(saved)) esp_restart();
        }
        app_button_t button;
        int button_repeat_count = 1;
        esp_async_library_snapshot_t library_snapshot = esp_async_library_snapshot();
        esp_async_pagination_snapshot_t pagination_snapshot =
            esp_async_pagination_snapshot();
        if (sd_mounted &&
            (library_snapshot.phase == ESP_ASYNC_IDLE ||
             library_snapshot.phase == ESP_ASYNC_READY ||
             library_snapshot.phase == ESP_ASYNC_FAILED) &&
            pagination_snapshot.phase == ESP_ASYNC_IDLE &&
            (app.page == APP_PAGE_HOME || app.page == APP_PAGE_BOOKSHELF ||
             app.page == APP_PAGE_WIFI_SETUP || app.page == APP_PAGE_SETTINGS || app.page == APP_PAGE_ABOUT) &&
            (app.reindex_requested || esp_web_admin_take_books_changed())) {
            if (!app.reindex_requested) reader_library_changed();
            ESP_LOGI(TAG, "web book change detected; refreshing bookshelf");
            esp_store_begin_reindex(&app);
            if (esp_reader_index(&app) != 0 && reader_library_book_count() > 0) {
                app.storage_status = -1;
                /* No worker started, so the previous live library remains usable. */
                esp_store_cancel_reindex();
            }
            library_snapshot = esp_async_library_snapshot();
        }
        if (esp_services_take_scan(&app)) {
            ui_render_page(fb, &app, &font);
            if (esp_display_present_partial(&display, fb, 0, 40,
                                            GFX_WIDTH, GFX_HEIGHT - 40) != 0) {
                ESP_LOGW(TAG, "failed to show Wi-Fi scan result");
            }
        }
        if (library_snapshot.phase == ESP_ASYNC_FAILED) {
            if (app.reader_library_loading) esp_store_cancel_reindex();
            if (app.reader_library_loading && app.page == APP_PAGE_ABOUT && app.storage_view) {
                app.reader_library_loading = 0;
                app.storage_status = -1;
                ui_render_page(fb,&app,&font);
                esp_display_present(&display,fb);
            }
            app.reader_library_loading = 0;
        }
        if (library_snapshot.phase == ESP_ASYNC_COMPLETE) {
            esp_async_library_mark_ready();
            log_memory("library ready");
            app.reader_library_loading = 0;
            if (app.storage_view) app.storage_status=1;
            app.storage_revision++;
            app.reader_library_progress = 100;
            esp_store_finish_reindex(&app);
            esp_web_admin_publish(&app, 1);
            if (first_index && app.page == APP_PAGE_HOME && shelf_auto_resume())
                app_continue_reading(&app);
            first_index = 0;
            display.reading_mode = app.page == APP_PAGE_READER ? app.reader_refresh_mode + 1 : 0;
            ESP_LOGI(TAG, "background indexing complete: loaded %d TXT/EPUB book(s) from %s",
                     library_snapshot.loaded_count, ESP_SD_BOOK_DIRECTORY);
            if (app.page == APP_PAGE_BOOKSHELF || app.page == APP_PAGE_HOME || app.page == APP_PAGE_READER ||
                (app.page == APP_PAGE_ABOUT && app.storage_view)) {
                ui_render_page(fb, &app, &font);
                if (esp_display_present_partial(&display, fb, 0, 32,
                                                GFX_WIDTH, GFX_HEIGHT - 32) != 0) {
                    ESP_LOGW(TAG, "failed to refresh bookshelf after indexing");
                }
            }
        }
        if (library_snapshot.phase == ESP_ASYNC_RUNNING &&
            app.reader_library_progress != library_snapshot.progress) {
            app.reader_library_progress = library_snapshot.progress;
            if (app.page == APP_PAGE_BOOKSHELF ||
                (app.page==APP_PAGE_ABOUT && app.storage_view && library_snapshot.progress%20==0)) {
                ui_render_page(fb, &app, &font);
                if (esp_display_present_partial(&display, fb, 0, 32,
                                                GFX_WIDTH, GFX_HEIGHT - 32) != 0) {
                    ESP_LOGW(TAG, "failed to update bookshelf loading progress");
                }
            }
        }
        if (pagination_snapshot.phase == ESP_ASYNC_COMPLETE) {
            int completed_book = -1;
            int commit_result = pagination_snapshot.result > 0
                                    ? reader_library_commit_background_layout(&completed_book)
                                    : -1;
            esp_async_pagination_mark_idle();
            app.reader_background_pagination_active = 0;
            app.reader_background_pagination_progress = 100;
            if (commit_result > 0) {
                app_finish_background_pagination(&app, completed_book);
                esp_web_admin_publish(&app, 0);
                esp_store_schedule(&app);
                ESP_LOGI(TAG, "background pagination complete for book %d", completed_book);
                if (app.page == APP_PAGE_READER && app.current_book == completed_book) {
                    ui_render_page(fb, &app, &font);
                    if (esp_display_present_partial(&display, fb, 0, 32,
                                                    GFX_WIDTH, GFX_HEIGHT - 32) != 0) {
                        ESP_LOGW(TAG, "failed to refresh reader after background pagination");
                    }
                    esp_reader_prefetch(app.current_book, app.reader_page);
                }
            } else if (commit_result < 0) {
                ESP_LOGW(TAG, "background pagination result was discarded");
                if (pagination_snapshot.result < 0 && app.page == APP_PAGE_READER &&
                    app.current_book == pagination_snapshot.book_index) {
                    app.reader_pagination_failed = 1;
                    ui_render_page(fb, &app, &font);
                    esp_display_present_partial(&display, fb, 0, 32, GFX_WIDTH, GFX_HEIGHT - 32);
                }
            }
        }
        if (!app.reader_library_loading && !app.reader_pagination_failed && app.page == APP_PAGE_READER) {
            esp_reader_paginate(app.current_book);
            pagination_snapshot = esp_async_pagination_snapshot();
        }
        if (pagination_snapshot.phase == ESP_ASYNC_RUNNING &&
            app.page == APP_PAGE_READER &&
            app.current_book == pagination_snapshot.book_index) {
            int progress = reader_library_background_progress();
            if (!app.reader_background_pagination_active ||
                app.reader_background_pagination_progress != progress) {
                app.reader_background_pagination_active = 1;
                app.reader_background_pagination_progress = progress;
                /*
                 * Do not refresh the e-paper for progress-only changes. BUSY
                 * waits here used to occupy the main loop repeatedly, delaying
                 * button events even though the first 16 pages were ready.
                 * The latest progress is shown on the next user-driven frame.
                 */
            }
        } else if (app.reader_background_pagination_active &&
                   (app.page != APP_PAGE_READER ||
                    app.current_book != pagination_snapshot.book_index)) {
            app.reader_background_pagination_active = 0;
        }
        if (esp_input_poll_button_batch(&input, &button, &button_repeat_count)) {
            static app_state_t previous_app;
            previous_app = app;
            app_page_t previous_page = previous_app.page;
            int button_state_changed;
            int persistence_changed;
            int reader_content_changed;
            int64_t button_started_us = esp_timer_get_time();
            int64_t render_time_us = 0;
            int64_t display_time_us = 0;
            reader_pagination_progress_t button_pagination_progress = {fb, &display, -100};
            ESP_LOGD(TAG, "button event %d on page %s", button, app_page_name(app.page));
            last_activity_us = esp_timer_get_time();
            if (button == APP_BUTTON_POWER_LONG) {
                if (esp_web_admin_busy() || library_snapshot.phase == ESP_ASYNC_RUNNING ||
                    pagination_snapshot.phase == ESP_ASYNC_RUNNING || esp_weather_is_busy() ||
                    esp_async_wifi_phase() == ESP_ASYNC_RUNNING) continue;
                reading_stats_tick(time(NULL), 0, 0, 0);
                if (esp_store_save_now(&app) != 0 || reading_stats_save() != 0) {
                    ESP_LOGW(TAG, "failed to save app state before sleep");
                    continue;
                }
                esp_web_admin_stop();
                if (esp_upgrade_busy()) continue;
                app.ota_code = app.update_check_requested = esp_upgrade_authorize(0);
                esp_time_sync_stop();
                if (app.screensaver) {
                    reader_screensaver(fb, &app);
                    esp_display_present(&display, fb);
                }
                esp_display_sleep(&display);
                if (app.deep_sleep) esp_power_timed_deep_sleep();
                (void)esp_power_light_sleep(1);
                last_activity_us = esp_timer_get_time();
                ui_render_page(fb, &app, &font);
                if (esp_display_present(&display, fb) != 0) {
                    ESP_LOGE(TAG, "failed to restore display after power-key wake");
                }
                esp_services_resume(&app);
                continue;
            }
            if (library_snapshot.phase == ESP_ASYNC_RUNNING && app.page == APP_PAGE_HOME &&
                button == APP_BUTTON_HOME &&
                app.home_selection == 1) {
                ESP_LOGI(TAG, "book indexing is still running; file browser will be available shortly");
                continue;
            }
            if (library_snapshot.phase != ESP_ASYNC_RUNNING) {
                reader_library_set_progress_callback(esp_reader_show_progress,
                                                      &button_pagination_progress);
            }
            for (int repeat = 0; repeat < button_repeat_count; repeat++) {
                app_handle_button(&app, button);
            }
            if (library_snapshot.phase != ESP_ASYNC_RUNNING) {
                reader_library_set_progress_callback(NULL, NULL);
            }
            display.reading_mode = app.page == APP_PAGE_READER ? app.reader_refresh_mode + 1 : 0;
            esp_services_handle_changes(&app, &previous_app);
            if (!app.reader_library_loading)
                esp_web_admin_publish(&app, app.shelf_revision != previous_app.shelf_revision);
            if (app.power_saving_enabled != previous_app.power_saving_enabled) {
                esp_display_set_energy_saving(&display, app_display_energy_level(&app));
            }
            button_state_changed = memcmp(&previous_app, &app, sizeof(app)) != 0;
            persistence_changed = esp_store_changed(&previous_app, &app);
            reader_content_changed =
                app.page == APP_PAGE_READER &&
                (previous_app.page != APP_PAGE_READER ||
                 previous_app.current_book != app.current_book ||
                 previous_app.reader_page != app.reader_page);
            if (button_state_changed) {
                int present_result;
                int64_t phase_started_us = esp_timer_get_time();
                ui_render_page(fb, &app, &font);
                render_time_us = esp_timer_get_time() - phase_started_us;
                phase_started_us = esp_timer_get_time();
                /*
                 * Entering a book and turning a page replace most of the text
                 * pixels, so the generic dirty-box heuristic sees more than
                 * 70% of the panel and promotes every turn to a full waveform.
                 * Reader content is intentionally updated with the partial
                 * waveform. The display driver still performs an occasional
                 * full refresh after its cumulative ghosting limit.
                 */
                if (app.manual_refresh != previous_app.manual_refresh) {
                    present_result = esp_display_present(&display, fb);
                } else if (app.tool != previous_app.tool ||
                           app.hide_header != previous_app.hide_header) {
                    present_result = esp_display_present_auto(&display, fb);
                } else if (previous_page == APP_PAGE_SETTINGS && app.page == APP_PAGE_SETTINGS &&
                    previous_app.settings_selection / APP_SETTINGS_ITEMS_PER_PAGE !=
                        app.settings_selection / APP_SETTINGS_ITEMS_PER_PAGE) {
                    present_result = esp_display_present(&display, fb);
                } else if (app.page == APP_PAGE_WIFI_SETUP && app.wifi_scan_in_progress) {
                    present_result = esp_display_present_partial(
                        &display, fb, 0, 40, GFX_WIDTH, GFX_HEIGHT - 40);
                } else if (reader_content_changed) {
                    present_result = esp_display_present_partial(
                        &display, fb, 0, 32, GFX_WIDTH, GFX_HEIGHT - 32);
                } else {
                    present_result = esp_display_present_auto(&display, fb);
                }
                if (present_result != 0) {
                    present_result = esp_display_present(&display, fb);
                    if (present_result != 0) ESP_LOGE(TAG, "failed to present button frame");
                }
                int64_t presented_us = esp_timer_get_time();
                display_time_us = presented_us - phase_started_us;
                if (present_result == 0 && previous_page == APP_PAGE_READER &&
                    app.page == APP_PAGE_READER && previous_app.current_book == app.current_book &&
                    previous_app.reader_page != app.reader_page) {
                    int64_t elapsed = presented_us - button_started_us;
                    ++turn_count;
                    turn_total_us += elapsed;
                    if (elapsed > turn_max_us) turn_max_us = elapsed;
                    ESP_LOGI(TAG, "page turn: count=%u last=%lldms avg=%lldms max=%lldms",
                             turn_count, (long long)(elapsed / 1000),
                             (long long)(turn_total_us / turn_count / 1000),
                             (long long)(turn_max_us / 1000));
                    esp_web_admin_turn(elapsed);
                    if (turn_count == 1 || turn_count % 20 == 0) log_memory("page turn");
                }
            } else {
                ESP_LOGD(TAG, "button produced no visible state change; skipped refresh");
            }

            /* Persist after the visible update so flash and SD latency never
             * delays button feedback. Transient cursor/menu state is skipped. */
            if (persistence_changed) {
                esp_store_schedule(&app);
            } else {
                ESP_LOGD(TAG, "skipped persistence for transient UI state");
            }
            {
                reader_pagination_progress_t pagination_progress = {fb, &display, -100};
                int layout_applied;
                reader_library_set_progress_callback(esp_reader_show_progress,
                                                      &pagination_progress);
                layout_applied = app_apply_pending_reader_layout(&app);
                reader_library_set_progress_callback(NULL, NULL);
                if (layout_applied) {
                    ESP_LOGI(TAG, "reader layout re-pagination complete");
                    esp_store_schedule(&app);
                    ui_render_page(fb, &app, &font);
                    if (esp_display_present_partial(&display, fb, 0, 32,
                                                    GFX_WIDTH, GFX_HEIGHT - 32) != 0) {
                        ESP_LOGE(TAG, "failed to present re-paginated reader frame");
                    }
                }
            }
            if (!app.reader_pagination_failed && app.page == APP_PAGE_READER) {
                esp_reader_paginate(app.current_book);
                esp_reader_prefetch(app.current_book, app.reader_page);
            }
            ESP_LOGI(TAG,
                     "button performance: event=%d repeats=%d render=%lldms display=%lldms total=%lldms",
                     (int)button, button_repeat_count,
                     (long long)(render_time_us / 1000),
                     (long long)(display_time_us / 1000),
                     (long long)((esp_timer_get_time() - button_started_us) / 1000));
        }
        if (app.tool == TOOL_WORD && esp_web_admin_take_search(app.search.keyword)) {
            search_begin(&app.search, app.search.keyword);
            app.tool = TOOL_SCAN;
            ui_render_page(fb, &app, &font);
            esp_display_present_auto(&display, fb);
        }
        if (app_tool_poll(&app)) {
            esp_web_admin_publish(&app, 0);
            ui_render_page(fb, &app, &font);
            esp_display_present_auto(&display, fb);
        }
        esp_status_update_t update = esp_services_poll(&app);
        esp_upgrade_power(app.battery_valid, app.battery_percent);
        if (update == ESP_STATUS_HEADER && app.page == APP_PAGE_READER &&
            (app.hide_header || app.tool)) update = ESP_STATUS_NONE;
        if (update != ESP_STATUS_NONE) {
            int result;
            esp_display_set_energy_saving(&display, app_display_energy_level(&app));
            if (update == ESP_STATUS_PAGE) {
                ui_render_page(fb, &app, &font);
                result = esp_display_present_auto(&display, fb);
            } else {
                int height = ui_render_header(fb, &app, &font);
                result = esp_display_present_partial(&display, fb, 0, 0, GFX_WIDTH, height);
            }
            if (result != 0) ESP_LOGW(TAG, "failed to update status");
        }
        {
            int64_t now_us = esp_timer_get_time();
            if (app.power_saving_enabled &&
                now_us - last_activity_us >=
                    (int64_t)app_idle_seconds(&app) * 1000000 &&
                esp_services_can_sleep() &&
                library_snapshot.phase != ESP_ASYNC_RUNNING &&
                pagination_snapshot.phase != ESP_ASYNC_RUNNING &&
                app.page != APP_PAGE_WIFI_SETUP && app.tool != TOOL_SCAN &&
                !app.ota_code) {
                reading_stats_tick(time(NULL), 0, 0, 0);
                if (esp_store_flush() != 0 || reading_stats_save() != 0) {
                    ESP_LOGW(TAG, "failed to flush pending state before idle sleep");
                    last_activity_us = now_us;
                    continue;
                }
                if (esp_power_light_sleep(0)) {
                    last_activity_us = esp_timer_get_time();
                }
            }
        }
        vTaskDelay(app.tool == TOOL_SCAN ? 1 : pdMS_TO_TICKS(ESP_BUTTON_POLL_MS));
    }
}
