#ifndef ESP_WEB_ADMIN_H
#define ESP_WEB_ADMIN_H

#include "app/app_state.h"
int esp_web_admin_refresh_password(void);
void esp_web_admin_turn(int64_t elapsed);
const char *esp_web_admin_password(void);
int esp_web_admin_reboot_due(void);
int esp_web_admin_busy(void);
void esp_web_admin_publish(const app_state_t *a, int rebuild);
int esp_web_admin_take_search(char keyword[65]);
int esp_web_admin_start(int sd_mounted, int provisioning_mode);
void esp_web_admin_stop(void);
int esp_web_admin_is_running(void);
int esp_web_admin_take_books_changed(void);

#endif
