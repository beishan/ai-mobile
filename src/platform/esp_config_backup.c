#include "platform/esp_config_backup.h"

#include <errno.h>
#include <unistd.h>
#include "platform/file_commit.h"
#include "psa/crypto.h"
#include "esp_random.h"
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "esp_log.h"
#include "nvs.h"
#include "platform/esp_board_config.h"
#include "platform/esp_time_sync.h"

#define CONFIG_DIRECTORY ESP_SD_MOUNT_POINT "/.ai_mobile"
#define PLATFORM_CONFIG_PATH CONFIG_DIRECTORY "/platform.cfg"
#define PLATFORM_CONFIG_MAGIC "AICFG3"
#define PLATFORM_CONFIG_VERSION 1U
#define WEATHER_NVS_NAMESPACE "qweather"

typedef struct {
    char magic[8];
    uint32_t version;
    char wifi_ssid[33];
    char wifi_password[65];
    char weather_host[128];
    char weather_api_key[128];
    char weather_location[64];
    uint32_t checksum;
} platform_config_t;

static const char *TAG = "config_backup";

static uint32_t config_checksum(const platform_config_t *config) {
    const unsigned char *data = (const unsigned char *)config;
    size_t length = offsetof(platform_config_t, checksum);
    uint32_t hash = 2166136261u;
    for (size_t i = 0; i < length; i++) {
        hash ^= data[i];
        hash *= 16777619u;
    }
    return hash;
}

static int weather_load(char *host, size_t host_size,
                        char *key, size_t key_size,
                        char *location, size_t location_size) {
    nvs_handle_t nvs;
    size_t size;
    int loaded = 0;
    host[0] = key[0] = location[0] = '\0';
    if (nvs_open(WEATHER_NVS_NAMESPACE, NVS_READONLY, &nvs) != ESP_OK) return -1;
    size = host_size;
    if (nvs_get_str(nvs, "api_host", host, &size) == ESP_OK) loaded = 1;
    size = key_size;
    if (nvs_get_str(nvs, "api_key", key, &size) == ESP_OK) loaded = 1;
    size = location_size;
    if (nvs_get_str(nvs, "location", location, &size) == ESP_OK) loaded = 1;
    nvs_close(nvs);
    return loaded ? 0 : -1;
}

static int weather_save(const platform_config_t *config) {
    nvs_handle_t nvs;
    esp_err_t result;
    if (nvs_open(WEATHER_NVS_NAMESPACE, NVS_READWRITE, &nvs) != ESP_OK) return -1;
    result = nvs_set_str(nvs, "api_host", config->weather_host);
    if (result == ESP_OK) result = nvs_set_str(nvs, "api_key", config->weather_api_key);
    if (result == ESP_OK) result = nvs_set_str(nvs, "location", config->weather_location);
    if (result == ESP_OK) result = nvs_commit(nvs);
    nvs_close(nvs);
    return result == ESP_OK ? 0 : -1;
}

static int read_platform_config(platform_config_t *config) {
    FILE *file = fopen(PLATFORM_CONFIG_PATH, "rb");
    if (file == NULL) return -1;
    int valid = fread(config, sizeof(*config), 1, file) == 1 &&
                fgetc(file) == EOF && !ferror(file);
    fclose(file);
    if (!valid || memcmp(config->magic, PLATFORM_CONFIG_MAGIC,
                         sizeof(PLATFORM_CONFIG_MAGIC)) != 0 ||
        config->version != PLATFORM_CONFIG_VERSION ||
        config->checksum != config_checksum(config)) return -1;
    config->wifi_ssid[sizeof(config->wifi_ssid) - 1] = '\0';
    config->wifi_password[sizeof(config->wifi_password) - 1] = '\0';
    config->weather_host[sizeof(config->weather_host) - 1] = '\0';
    config->weather_api_key[sizeof(config->weather_api_key) - 1] = '\0';
    config->weather_location[sizeof(config->weather_location) - 1] = '\0';
    return 0;
}

static int apply(const platform_config_t *c,int missing_only) {
    if (c->wifi_ssid[0] && (!missing_only || !esp_time_sync_has_credentials()) &&
        esp_time_sync_save_credentials(c->wifi_ssid,c->wifi_password)) return -1;
    char host[128],key[128],location[64];
    if ((c->weather_host[0] || c->weather_api_key[0] || c->weather_location[0]) &&
        (!missing_only || weather_load(host,sizeof(host),key,sizeof(key),location,sizeof(location))) &&
        weather_save(c)) return -1;
    return 0;
}

static void remove_legacy(void) {
    const char *files[]={PLATFORM_CONFIG_PATH,PLATFORM_CONFIG_PATH ".tmp",PLATFORM_CONFIG_PATH ".bak"};
    for (int i=0;i<3;i++)
        if (unlink(files[i]) && errno!=ENOENT) ESP_LOGW(TAG,"legacy configuration cleanup failed");
}

int esp_config_backup_restore_platform(void) {
    platform_config_t c;
    if (access(PLATFORM_CONFIG_PATH,F_OK) && errno==ENOENT) {
        if (rename(PLATFORM_CONFIG_PATH ".bak",PLATFORM_CONFIG_PATH))
            (void)rename(PLATFORM_CONFIG_PATH ".tmp",PLATFORM_CONFIG_PATH);
    }
    if (read_platform_config(&c) || apply(&c,1)) return -1;
    remove_legacy();
    return 0;
}

/* A separate optional credential backup is bound to this NVS installation.
 * No key or plaintext credential crosses the HTTP connection. */
#define SEALED CONFIG_DIRECTORY "/platform.enc"
typedef struct {
    unsigned char nonce[12], payload[sizeof(platform_config_t)+16];
} sealed_t;

int esp_config_sealed(int restore) {
    platform_config_t c={0};
    sealed_t box;
    unsigned char key[32];
    size_t size=sizeof(key),written=0;
    nvs_handle_t nvs;
    if (psa_crypto_init()!=PSA_SUCCESS || nvs_open("reader_keys",NVS_READWRITE,&nvs)!=ESP_OK) return -1;
    esp_err_t err=nvs_get_blob(nvs,"backup",key,&size);
    if (!restore && err==ESP_ERR_NVS_NOT_FOUND) {
        esp_fill_random(key,sizeof(key));
        err=nvs_set_blob(nvs,"backup",key,sizeof(key));
        if (err==ESP_OK) err=nvs_commit(nvs);
    }
    nvs_close(nvs);
    if (err!=ESP_OK || size!=sizeof(key)) return -1;
    psa_key_attributes_t attr=PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attr,PSA_KEY_TYPE_AES);
    psa_set_key_bits(&attr,256);
    psa_set_key_usage_flags(&attr,PSA_KEY_USAGE_ENCRYPT|PSA_KEY_USAGE_DECRYPT);
    psa_set_key_algorithm(&attr,PSA_ALG_GCM);
    psa_key_id_t id;
    psa_status_t status=psa_import_key(&attr,key,sizeof(key),&id);
    memset(key,0,sizeof(key));
    if (status!=PSA_SUCCESS) return -1;
    int result=-1;
    const unsigned char aad[]="reader-config-1";
    if (restore) {
        if (file_commit_recover(SEALED)) goto done;
        FILE *file=fopen(SEALED,"rb");
        if (!file) goto done;
        int ok=fread(&box,1,sizeof(box),file)==sizeof(box) && fgetc(file)==EOF && !ferror(file);
        fclose(file);
        if (ok && psa_aead_decrypt(id,PSA_ALG_GCM,box.nonce,sizeof(box.nonce),aad,sizeof(aad),
            box.payload,sizeof(box.payload),(unsigned char *)&c,sizeof(c),&written)==PSA_SUCCESS &&
            written==sizeof(c)) result=apply(&c,0);
    } else {
        esp_time_sync_load_credentials(c.wifi_ssid,sizeof(c.wifi_ssid),c.wifi_password,sizeof(c.wifi_password));
        weather_load(c.weather_host,sizeof(c.weather_host),c.weather_api_key,sizeof(c.weather_api_key),
                     c.weather_location,sizeof(c.weather_location));
        esp_fill_random(box.nonce,sizeof(box.nonce));
        if (psa_aead_encrypt(id,PSA_ALG_GCM,box.nonce,sizeof(box.nonce),aad,sizeof(aad),
            (unsigned char *)&c,sizeof(c),box.payload,sizeof(box.payload),&written)!=PSA_SUCCESS ||
            written!=sizeof(box.payload)) goto done;
        file_commit_t tx;
        if (file_commit_begin(&tx,SEALED)) goto done;
        if (fwrite(&box,1,sizeof(box),tx.file)==sizeof(box)) result=file_commit_finish(&tx);
        else file_commit_abort(&tx);
    }
done:
    psa_destroy_key(id);
    memset(&c,0,sizeof(c));
    return result;
}

int esp_config_reset(int factory) {
    const char *names[]={"reader","network",WEATHER_NVS_NAMESPACE,"reader_keys"};
    for (int i=0;i<(factory?4:1);i++) {
        nvs_handle_t h;
        if (nvs_open(names[i],NVS_READWRITE,&h)!=ESP_OK) return -1;
        int ok=nvs_erase_all(h)==ESP_OK && nvs_commit(h)==ESP_OK;
        nvs_close(h);
        if (!ok) return -1;
    }
    if (factory) {
        remove_legacy();
        unlink(SEALED);
        unlink(CONFIG_DIRECTORY "/app_state.cfg");
        unlink(CONFIG_DIRECTORY "/app_state.bak");
    }
    return 0;
}
