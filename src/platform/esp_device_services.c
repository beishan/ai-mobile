#include "app/reading_stats.h"
#include "platform/reader_info.h"
#include "platform/esp_upgrade.h"
#include "platform/esp_device_services.h"
#include "app/runtime_policy.h"
#include "app/power_policy.h"
#include "platform/esp_state_store.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "platform/esp_power.h"
#include "platform/esp_battery.h"
#include "platform/esp_async_runtime.h"
#include "platform/esp_config_backup.h"
#include "platform/esp_time_sync.h"
#include "platform/esp_web_admin.h"
#include "platform/esp_weather.h"

#include <stdio.h>
#include <string.h>
#include <time.h>
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"

static const char *TAG = "device_services";

#define WIFI_SCAN_TASK_STACK_SIZE 6144
#define POWER_WIFI_SESSION_MS 20000
#define POWER_WEATHER_MINUTES 60

/* Session timers belong to the main loop. The scan worker only exchanges
 * request/result snapshots through esp_async_runtime. */
static int sd_mounted;
static int provisioning_mode;
static long long last_clock_minute;
static long long last_weather_request_minute = -1;
static long long last_battery_sample_minute = -1;
static unsigned int weather_generation;
static weather_wait_t weather_wait;
static int64_t wifi_session_deadline_us = -1;

static long long current_epoch_minute(void) {
    time_t now = time(NULL);
    return now >= (time_t)1700000000 ? (long long)(now / 60) : -1;
}

static void refresh_wifi_networks(app_state_t *app) {
    esp_wifi_scan_result_t results[ESP_WIFI_SCAN_MAX];
    int count;
    int saved_count;
    int displayed_saved = 0;
    int displayed_scanned = 0;
    if (app == NULL) return;
    app->wifi_ip[0] = '\0';
    if (app->wifi_connected) {
        (void)esp_time_sync_get_ip(app->wifi_ip, sizeof(app->wifi_ip));
    }
    memset(app->wifi_saved_ssids, 0, sizeof(app->wifi_saved_ssids));
    saved_count = esp_time_sync_load_saved_networks(app->wifi_saved_ssids,
                                                     APP_WIFI_SAVED_MAX);
    if (saved_count < 0) saved_count = 0;
    for (int i = 0; i < saved_count; i++) {
        if (app->wifi_connected && strcmp(app->wifi_saved_ssids[i], app->wifi_ssid) == 0) {
            continue;
        }
        if (displayed_saved != i) {
            memmove(app->wifi_saved_ssids[displayed_saved], app->wifi_saved_ssids[i],
                    sizeof(app->wifi_saved_ssids[displayed_saved]));
        }
        displayed_saved++;
    }
    app->wifi_saved_count = displayed_saved;
    for (int i = displayed_saved; i < APP_WIFI_SAVED_MAX; i++) {
        app->wifi_saved_ssids[i][0] = '\0';
    }
    memset(results, 0, sizeof(results));
    count = esp_time_sync_scan_networks(results, ESP_WIFI_SCAN_MAX);
    for (int i = 0; i < (count > 0 ? count : 0); i++) {
        int duplicate = app->wifi_connected && strcmp(results[i].ssid, app->wifi_ssid) == 0;
        for (int j = 0; !duplicate && j < app->wifi_saved_count; j++) {
            duplicate = strcmp(results[i].ssid, app->wifi_saved_ssids[j]) == 0;
        }
        if (duplicate || results[i].ssid[0] == '\0') continue;
        snprintf(app->wifi_network_ssids[displayed_scanned],
                 sizeof(app->wifi_network_ssids[displayed_scanned]), "%s", results[i].ssid);
        app->wifi_network_rssi[displayed_scanned] = results[i].rssi;
        app->wifi_network_secure[displayed_scanned] = results[i].secure;
        displayed_scanned++;
    }
    app->wifi_network_count = displayed_scanned;
    for (int i = app->wifi_network_count; i < APP_WIFI_SCAN_MAX; i++) {
        app->wifi_network_ssids[i][0] = '\0';
        app->wifi_network_rssi[i] = 0;
        app->wifi_network_secure[i] = 0;
    }
    if (app->wifi_network_selection >= app->wifi_saved_count + app->wifi_network_count) {
        app->wifi_network_selection = 0;
    }
    app->wifi_scan_in_progress = 0;
    app->wifi_scan_requested = 0;
    if (count < 0) ESP_LOGW(TAG, "Wi-Fi scan failed");
}

static void wifi_scan_task(void *context) {
    app_state_t result;
    (void)context;
    if (!esp_async_wifi_copy_request(&result)) {
        esp_async_wifi_fail();
        vTaskDelete(NULL);
        return;
    }
    refresh_wifi_networks(&result);
    esp_async_wifi_complete(&result);
    vTaskDelete(NULL);
}

static int start_wifi_scan(const app_state_t *app) {
    if (!esp_async_wifi_try_start(app)) {
        return -1;
    }
    if (xTaskCreate(wifi_scan_task, "wifi_scan", WIFI_SCAN_TASK_STACK_SIZE,
                    NULL, tskIDLE_PRIORITY + 1, NULL) != pdPASS) {
        esp_async_wifi_fail();
        return -1;
    }
    return 0;
}

void esp_services_start(const app_state_t *app, int mounted) {
    sd_mounted = mounted;
    provisioning_mode = !esp_time_sync_has_credentials();
    esp_time_sync_start();
    if (provisioning_mode &&
        esp_time_sync_start_provisioning_ap("AI-Reader-Setup") != 0) {
        ESP_LOGE(TAG, "failed to start Wi-Fi provisioning access point");
    }
    if ((provisioning_mode || !app->power_saving_enabled) &&
        esp_web_admin_start(sd_mounted, provisioning_mode) != 0) {
        ESP_LOGE(TAG, "failed to start web administration service");
    }
    last_clock_minute = current_epoch_minute();
    if (app->power_saving_enabled && !provisioning_mode) {
        wifi_session_deadline_us =
            esp_timer_get_time() + (int64_t)POWER_WIFI_SESSION_MS * 1000;
    }
}

void esp_services_resume(const app_state_t *app) {
    if (provisioning_mode) {
        (void)esp_time_sync_start_provisioning_ap("AI-Reader-Setup");
        (void)esp_web_admin_start(sd_mounted, 1);
    } else if (!app->power_saving_enabled) {
        esp_time_sync_start();
        (void)esp_web_admin_start(sd_mounted, 0);
    }
}

int esp_services_take_scan(app_state_t *app) {
    int scan_succeeded;
    if (!esp_async_wifi_take_result(app, &scan_succeeded)) return 0;
    if (scan_succeeded) {
        ESP_LOGI(TAG, "background Wi-Fi scan complete: %d network(s)",
                 app->wifi_saved_count + app->wifi_network_count);
    } else {
        app->wifi_scan_in_progress = 0;
        app->wifi_scan_requested = 0;
        ESP_LOGW(TAG, "background Wi-Fi scan task failed");
    }
    return app->page == APP_PAGE_WIFI_SETUP;
}

void esp_services_handle_changes(app_state_t *app, const app_state_t *previous_app) {
    app_page_t previous_page = previous_app->page;
    if (app->tool == TOOL_WORD && previous_app->tool != TOOL_WORD && !provisioning_mode &&
        !app->power_saving_enabled) {
        (void)esp_web_admin_start(sd_mounted, 0);
    }
    if (app->update_check_requested != previous_app->update_check_requested) {
        if (provisioning_mode) app->update_check_requested = 0;
        app->ota_code = esp_upgrade_authorize(app->update_check_requested);
        if (app->ota_code) {
            esp_time_sync_start();
            (void)esp_web_admin_start(sd_mounted, 0);
            wifi_session_deadline_us = esp_timer_get_time() + 120000000LL;
        }
    }
    if (previous_page != APP_PAGE_WIFI_SETUP && app->page == APP_PAGE_WIFI_SETUP) {
        esp_time_sync_start();
        (void)esp_web_admin_start(sd_mounted, provisioning_mode);
        wifi_session_deadline_us = -1;
        esp_time_sync_load_credentials(app->wifi_ssid, sizeof(app->wifi_ssid),
                                        app->wifi_password, sizeof(app->wifi_password));
        app->wifi_scan_requested = 1;
    }
    if (app->page == APP_PAGE_WIFI_SETUP && app->wifi_scan_requested) {
        if (esp_async_wifi_phase() == ESP_ASYNC_RUNNING) {
            app->wifi_scan_requested = 0;
            app->wifi_scan_in_progress = 1;
            ESP_LOGD(TAG, "Wi-Fi scan already running");
        } else {
            app->wifi_scan_in_progress = 1;
            app->wifi_scan_requested = 0;
            if (start_wifi_scan(app) != 0) {
                app->wifi_scan_in_progress = 0;
            }
        }
    }
    if (app->wifi_config_save_requested) {
        app->wifi_config_save_requested = 0;
        if (esp_time_sync_save_credentials(app->wifi_ssid, app->wifi_password) == 0) {
            if (sd_mounted && esp_config_backup_save_platform() != 0) {
                ESP_LOGW(TAG, "failed to back up Wi-Fi configuration to SD");
            }
            ESP_LOGI(TAG, "Wi-Fi configuration saved; rebooting for network time sync");
            vTaskDelay(pdMS_TO_TICKS(250));
            if (esp_store_save_now(app) != 0) {
                ESP_LOGW(TAG, "failed to save app state before restart");
            }
            esp_restart();
        }
        ESP_LOGE(TAG, "failed to save Wi-Fi configuration");
    }
    if (app->time_sync_requested) {
        ESP_LOGI(TAG, "time synchronization requested from Settings");
        esp_time_sync_start();
        wifi_session_deadline_us =
            esp_timer_get_time() + (int64_t)POWER_WIFI_SESSION_MS * 1000;
        app->wifi_connected = esp_time_sync_wifi_connected();
        app->time_synchronized = esp_time_sync_is_ready();
        app->time_sync_requested = 0;
    }
    if (app->weather_refreshes != previous_app->weather_refreshes &&
        esp_weather_is_configured()) {
        esp_time_sync_start();
        wifi_session_deadline_us =
            esp_timer_get_time() + (int64_t)POWER_WIFI_SESSION_MS * 1000;
        weather_wait.deadline_us = wifi_session_deadline_us;
    }
    if (app->power_saving_enabled != previous_app->power_saving_enabled) {
        esp_power_set_enabled(app->power_saving_enabled);
        if (app->power_saving_enabled) {
            wifi_session_deadline_us =
                esp_timer_get_time() + (int64_t)POWER_WIFI_SESSION_MS * 1000;
        } else {
            wifi_session_deadline_us = -1;
            esp_time_sync_start();
            (void)esp_web_admin_start(sd_mounted, provisioning_mode);
        }
    }
    if (previous_page == APP_PAGE_WIFI_SETUP &&
        app->page != APP_PAGE_WIFI_SETUP &&
        app->power_saving_enabled && !provisioning_mode) {
        wifi_session_deadline_us =
            esp_timer_get_time() + 5000LL * 1000LL;
    }
}

esp_status_update_t esp_services_poll(app_state_t *app) {
    int connected = esp_time_sync_wifi_connected();
    int time_ready = esp_time_sync_is_ready();
    long long minute = current_epoch_minute();
    int network_changed = connected != app->wifi_connected;
    int clock_ready_changed = time_ready != app->time_synchronized;
    int status_changed = network_changed || clock_ready_changed;
    int body_changed = (network_changed &&
                        (app->page == APP_PAGE_SETTINGS || app->page == APP_PAGE_WIFI_SETUP ||
                         (app->page == APP_PAGE_WEATHER && !app->weather_valid))) ||
                       (clock_ready_changed && app->page == APP_PAGE_CALENDAR);
    app->wifi_connected = connected;
    app->time_synchronized = time_ready;
    if (minute != last_clock_minute) {
        last_clock_minute = minute;
        if (clock_refresh_due(app, minute)) status_changed = 1;
    }
    int64_t weather_now = esp_timer_get_time();
    if (weather_wait_expire(&weather_wait, weather_now)) {
        ESP_LOGW(TAG, "weather connection timed out; deferring automatic retry");
    }
    if (weather_can_schedule(&weather_wait, weather_now) &&
        !esp_weather_is_busy() &&
        (!app->power_saving_enabled || !app_low_battery(app)) &&
        (last_weather_request_minute < 0 ||
         (minute >= 0 && minute - last_weather_request_minute >=
             (app->power_saving_enabled ? POWER_WEATHER_MINUTES : 30))) &&
        esp_weather_is_configured()) {
        weather_wait.deadline_us = weather_now + (int64_t)POWER_WIFI_SESSION_MS * 1000;
        if (!connected) esp_time_sync_start();
        if (app->power_saving_enabled && !provisioning_mode) {
            wifi_session_deadline_us = weather_wait.deadline_us;
        }
    }
    /* HTTPS certificate dates require a valid clock. The connection
     * deadline still releases the radio when SNTP is unavailable. */
    if (weather_wait.deadline_us && connected && time_ready &&
        esp_weather_request_update() == 0) {
        weather_wait = (weather_wait_t){0};
        last_weather_request_minute = minute >= 0 ? minute : 0;
    }
    {
        esp_weather_result_t weather;
        if (esp_weather_get_result(&weather) == 0 &&
            weather.generation != weather_generation) {
            weather_generation = weather.generation;
            app->weather_valid = weather.valid;
            app->weather_temperature = weather.temperature;
            app->weather_humidity = weather.humidity;
            app->weather_type = weather.type;
            snprintf(app->weather_text, sizeof(app->weather_text), "%s", weather.text);
            snprintf(app->weather_error, sizeof(app->weather_error), "%s", weather.error);
            snprintf(app->weather_wind, sizeof(app->weather_wind), "%s", weather.wind);
            app->weather_stale = 0;
            app->weather_last_updated_minutes = 0;
            status_changed = 1;
            if (app->page == APP_PAGE_WEATHER) body_changed = 1;
            if (time_ready && app->power_saving_enabled && !provisioning_mode &&
                app->page != APP_PAGE_WIFI_SETUP) {
                wifi_session_deadline_us = esp_timer_get_time() + 2000LL * 1000LL;
            }
        }
    }
    long long battery_minute = esp_timer_get_time()/60000000;
    if (last_battery_sample_minute < 0 || battery_minute - last_battery_sample_minute >= 5) {
        int battery_mv;
        int battery_percent = 0;
        int battery_valid = esp_battery_read_percent(&battery_percent,
                                                     &battery_mv) == 0;
        if (battery_valid != app->battery_valid ||
            (battery_valid && battery_percent != app->battery_percent)) {
            app->battery_valid = battery_valid;
            app->battery_percent = battery_percent;
            status_changed = 1;
        }
        reader_info_power(battery_percent,battery_valid ? battery_mv : 0);
        if (battery_valid) reading_stats_battery(time(NULL),battery_mv,battery_percent);
        last_battery_sample_minute = battery_minute;
    }
    if (app->ota_code && !esp_upgrade_available()) {
        app->ota_code = app->update_check_requested = 0;
        body_changed = 1;
    }
    if (app->power_saving_enabled && !provisioning_mode && !app->ota_code &&
        !esp_web_admin_busy() && app->page != APP_PAGE_WIFI_SETUP &&
        wifi_session_deadline_us >= 0 &&
        esp_timer_get_time() >= wifi_session_deadline_us &&
        !weather_wait.deadline_us && !esp_weather_is_busy()) {
        esp_web_admin_stop();
        esp_time_sync_stop();
        wifi_session_deadline_us = -1;
    }
    if (body_changed) return ESP_STATUS_PAGE;
    return status_changed ? ESP_STATUS_HEADER : ESP_STATUS_NONE;
}

int esp_services_can_sleep(void) {
    return !esp_web_admin_busy() && !esp_time_sync_is_running() && !weather_wait.deadline_us && !esp_weather_is_busy();
}
