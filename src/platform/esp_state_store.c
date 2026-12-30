#include "platform/esp_state_store.h"
#include "app/app_persistence.h"
#include "app/runtime_policy.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "platform/esp_board_config.h"
#include "platform/storage_io.h"
#include "esp_log.h"

#include <stdio.h>
#include <string.h>

static const char *TAG = "state_store";

#define APP_NVS_NAMESPACE "reader"
#define APP_NVS_KEY "app_state"
#define ESP_SD_CONFIG_DIRECTORY ESP_SD_MOUNT_POINT "/.ai_mobile"
#define ESP_SD_APP_CONFIG_PATH ESP_SD_CONFIG_DIRECTORY "/app_state.cfg"
#define ESP_SD_APP_CONFIG_TEMP ESP_SD_CONFIG_DIRECTORY "/app_state.tmp"
#define ESP_SD_APP_CONFIG_BACKUP ESP_SD_CONFIG_DIRECTORY "/app_state.bak"
#define APP_SAVE_DEBOUNCE_MS 1000
#define APP_SAVE_TASK_STACK_SIZE 6144
#define APP_SD_BACKUP_SAVE_INTERVAL 10

static app_save_queue_t save_queue;
static StaticSemaphore_t save_writer_storage;
static SemaphoreHandle_t save_writer;
/* Main task only. Keep original IDs until the new library is published. */
static app_persisted_state_t library_snapshot_before_index;
static int preserve_book_progress;
static int deferred_save_sd_mounted;
static TaskHandle_t deferred_save_task_handle;
static StaticSemaphore_t deferred_save_mutex_storage;
static SemaphoreHandle_t deferred_save_mutex;

static int backup_app_configuration_sd(const app_persisted_state_t *snapshot) {
    int result = -1;
    storage_io_lock(STORAGE_IO_BACKGROUND);
    if (app_persistence_save_file(ESP_SD_APP_CONFIG_TEMP, snapshot) == 0) {
        remove(ESP_SD_APP_CONFIG_BACKUP);
        rename(ESP_SD_APP_CONFIG_PATH, ESP_SD_APP_CONFIG_BACKUP);
        if (rename(ESP_SD_APP_CONFIG_TEMP, ESP_SD_APP_CONFIG_PATH) != 0) {
            rename(ESP_SD_APP_CONFIG_BACKUP, ESP_SD_APP_CONFIG_PATH);
            ESP_LOGW(TAG, "failed to commit app configuration backup to SD");
            goto done;
        } else {
            remove(ESP_SD_APP_CONFIG_BACKUP);
        }
        result = 0;
        goto done;
    }
    ESP_LOGW(TAG, "failed to write app configuration backup to SD");
done:
    storage_io_unlock();
    return result;
}

/* Lock before taking the pending snapshot. A synchronous flush waits for
 * any in-flight write, and a stale task notification then finds an empty queue. */
int esp_store_flush(void) {
    static int saves_since_sd_backup;
    app_persisted_state_t snapshot;
    int backup;
    int result = 0;
    xSemaphoreTake(save_writer, portMAX_DELAY);
    xSemaphoreTake(deferred_save_mutex, portMAX_DELAY);
    int pending = app_save_take(&save_queue, &snapshot, &backup);
    xSemaphoreGive(deferred_save_mutex);
    if (pending) {
        result = app_persistence_save_nvs(APP_NVS_NAMESPACE, APP_NVS_KEY, &snapshot);
        if (deferred_save_sd_mounted &&
            (backup || ++saves_since_sd_backup >= APP_SD_BACKUP_SAVE_INTERVAL)) {
            if (backup_app_configuration_sd(&snapshot) != 0) {
                result = -1;
            } else {
                saves_since_sd_backup = 0;
            }
        }
        if (result != 0) {
            xSemaphoreTake(deferred_save_mutex, portMAX_DELAY);
            app_save_retry(&save_queue, backup);
            xSemaphoreGive(deferred_save_mutex);
        }
    }
    xSemaphoreGive(save_writer);
    return result;
}

static void deferred_configuration_save_task(void *context) {
    (void)context;
    int delay_ms = APP_SAVE_DEBOUNCE_MS;
    while (1) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        while (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(delay_ms)) > 0) {
            delay_ms = APP_SAVE_DEBOUNCE_MS;
        }
        if (esp_store_flush() != 0) {
            ESP_LOGW(TAG, "background app state save failed; retrying");
            if (delay_ms < 16000) delay_ms *= 2;
            xTaskNotifyGive(xTaskGetCurrentTaskHandle());
        } else {
            delay_ms = APP_SAVE_DEBOUNCE_MS;
        }
    }
}

int esp_store_start(int sd_mounted) {
    deferred_save_sd_mounted = sd_mounted;
    save_writer = xSemaphoreCreateMutexStatic(&save_writer_storage);
    deferred_save_mutex = xSemaphoreCreateMutexStatic(&deferred_save_mutex_storage);
    if (xTaskCreatePinnedToCore(deferred_configuration_save_task, "app_save",
                                APP_SAVE_TASK_STACK_SIZE, NULL,
                                tskIDLE_PRIORITY + 1,
                                &deferred_save_task_handle, 0) != pdPASS) {
        deferred_save_task_handle = NULL;
        return -1;
    }
    return 0;
}

static void capture_configuration(const app_state_t *app, app_persisted_state_t *snapshot) {
    if (preserve_book_progress) {
        *snapshot = library_snapshot_before_index;
        app_persistence_capture_settings(app, snapshot);
    } else {
        app_persistence_capture(app, snapshot);
    }
}

static int submit_configuration(const app_state_t *app, int flush) {
    app_persisted_state_t snapshot = {0};
    capture_configuration(app, &snapshot);
    xSemaphoreTake(deferred_save_mutex, portMAX_DELAY);
    app_save_submit(&save_queue, &snapshot, flush);
    xSemaphoreGive(deferred_save_mutex);
    if (flush || !deferred_save_task_handle) {
        int result = esp_store_flush();
        if (result && deferred_save_task_handle) xTaskNotifyGive(deferred_save_task_handle);
        return result;
    }
    xTaskNotifyGive(deferred_save_task_handle);
    ESP_LOGD(TAG, "scheduled app state save after %d ms idle", APP_SAVE_DEBOUNCE_MS);
    return 0;
}

void esp_store_schedule(const app_state_t *app) {
    if (submit_configuration(app, 0) != 0) {
        ESP_LOGW(TAG, "synchronous fallback app state save failed");
    }
}

int esp_store_changed(const app_state_t *previous,
                                       const app_state_t *current) {
    app_persisted_state_t previous_snapshot = {0};
    app_persisted_state_t current_snapshot = {0};

    if (previous == NULL || current == NULL) {
        return 1;
    }
    capture_configuration(previous, &previous_snapshot);
    capture_configuration(current, &current_snapshot);
    return memcmp(&previous_snapshot, &current_snapshot,
                  sizeof(previous_snapshot)) != 0;
}

int esp_store_save_now(const app_state_t *app) {
    return submit_configuration(app, 1);
}

void esp_store_restore(app_state_t *app, int sd_mounted) {
    if (app_persistence_load_nvs(APP_NVS_NAMESPACE, APP_NVS_KEY,
                                 &library_snapshot_before_index) == 0 ||
        (sd_mounted && app_persistence_load_file(ESP_SD_APP_CONFIG_PATH,
                                                 &library_snapshot_before_index) == 0)) {
        app_persistence_apply(app, &library_snapshot_before_index);
    } else {
        app_persistence_capture(app, &library_snapshot_before_index);
    }
    preserve_book_progress = sd_mounted;
}

void esp_store_begin_reindex(const app_state_t *app) {
    if (!preserve_book_progress) {
        app_persistence_capture(app, &library_snapshot_before_index);
        preserve_book_progress = 1;
    }
}

void esp_store_cancel_reindex(void) {
    preserve_book_progress = 0;
}

void esp_store_finish_reindex(app_state_t *app) {
    app_persistence_apply_progress(app, &library_snapshot_before_index);
    preserve_book_progress = 0;
    esp_store_schedule(app);
}
