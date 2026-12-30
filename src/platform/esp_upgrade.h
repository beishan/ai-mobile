#ifndef ESP_UPGRADE_H
#define ESP_UPGRADE_H
#include "esp_http_server.h"
void esp_upgrade_power(int valid, int percent);
int esp_upgrade_activate(int saved);
int esp_upgrade_authorize(int enable);
int esp_upgrade_available(void);
int esp_upgrade_busy(void);
int esp_upgrade_reboot_due(void);
void esp_upgrade_confirm(int healthy);
esp_err_t esp_upgrade_receive(httpd_req_t *req);
esp_err_t esp_upgrade_version(httpd_req_t *req);
#endif
