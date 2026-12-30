#ifndef ESP_DEVICE_SERVICES_H
#define ESP_DEVICE_SERVICES_H

#include "app/app_state.h"

typedef enum {
    ESP_STATUS_NONE,
    ESP_STATUS_HEADER,
    ESP_STATUS_PAGE
} esp_status_update_t;

void esp_services_start(const app_state_t *app, int mounted);
void esp_services_resume(const app_state_t *app);
int esp_services_take_scan(app_state_t *app);
void esp_services_handle_changes(app_state_t *app, const app_state_t *previous_app);
esp_status_update_t esp_services_poll(app_state_t *app);
int esp_services_can_sleep(void);

#endif
