#ifndef ESP_CONFIG_BACKUP_H
#define ESP_CONFIG_BACKUP_H
/* One-time migration of the original SD credentials to NVS. */
int esp_config_backup_restore_platform(void);
int esp_config_sealed(int restore);
int esp_config_reset(int factory);
#endif
