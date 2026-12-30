#ifndef ESP_MAINTENANCE_H
#define ESP_MAINTENANCE_H
#include "app/app_state.h"
#include "esp_http_server.h"
int maintenance_recover(void);
int maintenance_busy(void);
void maintenance_poll(app_state_t *app);
esp_err_t maintenance_http(httpd_req_t *req);
esp_err_t send_file(httpd_req_t *req,const char *path);
#endif
