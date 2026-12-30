#include "platform/ota_public_key.h"
#include "psa/crypto.h"
#include "nvs.h"
#include "platform/esp_upgrade.h"
#include "platform/firmware_policy.h"
#include "platform/upload_stream.h"
#include "esp_app_desc.h"
#include "esp_app_format.h"
#include "esp_ota_ops.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_log.h"
#include <stdatomic.h>
#include <stdlib.h>

static atomic_int token, busy;
static portMUX_TYPE guard = portMUX_INITIALIZER_UNLOCKED;
static int64_t deadline, reboot_at;

static atomic_int power_ok;
static const esp_partition_t *pending;
static char outcome[32] = "none";

void esp_upgrade_power(int valid, int percent) {
    power_ok = firmware_power_allowed(valid,percent);
}

static void set_outcome(const char *state) {
    if (state != outcome) {
        portENTER_CRITICAL(&guard);
        strcpy(outcome,state);
        portEXIT_CRITICAL(&guard);
    }
    nvs_handle_t nvs;
    if (nvs_open("upgrade", NVS_READWRITE, &nvs) != ESP_OK) return;
    if (nvs_set_str(nvs, "result", state) == ESP_OK) (void)nvs_commit(nvs);
    nvs_close(nvs);
}

static int verify_signature(const unsigned char digest[32], const unsigned char sig[64]) {
    static const unsigned char key[] = READER_PUBLIC_KEY;
    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attr, PSA_KEY_TYPE_ECC_PUBLIC_KEY(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&attr, 256);
    psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_VERIFY_HASH);
    psa_set_key_algorithm(&attr, PSA_ALG_ECDSA(PSA_ALG_SHA_256));
    psa_key_id_t id;
    if (psa_import_key(&attr, key, sizeof(key), &id) != PSA_SUCCESS) return 0;
    psa_status_t result = psa_verify_hash(id, PSA_ALG_ECDSA(PSA_ALG_SHA_256), digest, 32, sig, 64);
    psa_destroy_key(id);
    return result == PSA_SUCCESS;
}

/* Only the main task can confirm a durable state save and select a new slot. */
int esp_upgrade_activate(int saved) {
    int ok = saved && power_ok && pending && esp_ota_set_boot_partition(pending) == ESP_OK;
    set_outcome(ok ? "pending" : "activation-failed");
    if (!ok) {
        portENTER_CRITICAL(&guard);
        reboot_at = 0;
        portEXIT_CRITICAL(&guard);
        busy = 0;
    }
    return ok;
}

int esp_upgrade_authorize(int enable) {
    int code = enable ? 100000 + esp_random() % 900000 : 0;
    int64_t expiry = esp_timer_get_time() + 120000000LL;
    portENTER_CRITICAL(&guard);
    deadline = expiry;
    token = code;
    portEXIT_CRITICAL(&guard);
    return code;
}

int esp_upgrade_available(void) {
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&guard);
    int available = token && now < deadline;
    portEXIT_CRITICAL(&guard);
    return available;
}

int esp_upgrade_busy(void) { return busy; }

int esp_upgrade_reboot_due(void) {
    portENTER_CRITICAL(&guard);
    int64_t at = reboot_at;
    portEXIT_CRITICAL(&guard);
    return at && esp_timer_get_time() >= at;
}

void esp_upgrade_confirm(int healthy) {
    nvs_handle_t nvs;
    if (nvs_open("upgrade", NVS_READONLY, &nvs) == ESP_OK) {
        size_t size = sizeof(outcome);
        nvs_get_str(nvs,"result",outcome,&size);
        nvs_close(nvs);
    }
    esp_ota_img_states_t state;
    if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) != ESP_OK ||
        state != ESP_OTA_IMG_PENDING_VERIFY) {
        if (!strcmp(outcome,"pending")) {
            strcpy(outcome,"rolled-back");
            set_outcome(outcome);
        }
        return;
    }
    if (!healthy || esp_ota_mark_app_valid_cancel_rollback() != ESP_OK) {
        ESP_LOGE("upgrade", "boot self-test failed, restoring prior image");
        set_outcome("boot-failed");
        esp_ota_mark_app_invalid_rollback_and_reboot();
    } else {
        strcpy(outcome,"confirmed");
        set_outcome(outcome);
    }
}

esp_err_t esp_upgrade_version(httpd_req_t *req) {
    char json[160], last[sizeof(outcome)];
    portENTER_CRITICAL(&guard);
    memcpy(last,outcome,sizeof(last));
    portEXIT_CRITICAL(&guard);
    snprintf(json, sizeof(json), "{\"version\":\"%.31s\",\"last\":\"%.31s\",\"power\":%d,\"rollback\":%s}",
             esp_app_get_description()->version, last, (int)power_ok,
#ifdef CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE
             "true"
#else
             "false"
#endif
    );
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, json);
}

static int receive(void *req, char *buffer, int n) {
    return httpd_req_recv(req, buffer, n);
}

static int compatible(const esp_app_desc_t *image) {
    const esp_app_desc_t *local = esp_app_get_description();
    return image->magic_word == ESP_APP_DESC_MAGIC_WORD &&
           memchr(image->version, 0, sizeof(image->version)) &&
           !strncmp(image->project_name, local->project_name, sizeof(image->project_name)) &&
           firmware_upgrade_allowed(local->version, image->version);
}

esp_err_t esp_upgrade_receive(httpd_req_t *req) {
    char auth[8];
    if (!power_ok) return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN,"battery unknown or below 30%");
    size_t image_length = req->content_len > 64 ? req->content_len - 64 : 0;
    const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
    if (!part || part == esp_ota_get_running_partition() ||
        image_length < 288 || image_length > part->size ||
        httpd_req_get_hdr_value_str(req, "X-Reader-Code", auth, sizeof(auth)) != ESP_OK ||
        strlen(auth) != 6 || strspn(auth, "0123456789") != 6)
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid image or code");
#ifndef CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE
    return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "rollback disabled");
#endif
    int64_t now = esp_timer_get_time();
    int supplied = atoi(auth);
    portENTER_CRITICAL(&guard);
    int valid = token && supplied == token && now < deadline && !busy;
    token = 0;
    if (valid) busy = 1;
    portEXIT_CRITICAL(&guard);
    if (!valid) return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "authorize again on reader");

    upload_stream_t stream = { .context=req, .receive=receive, .now=esp_timer_get_time,
        .deadline=now+300000000LL, .timeout_error=HTTPD_SOCK_ERR_TIMEOUT };
    psa_hash_operation_t hash = PSA_HASH_OPERATION_INIT;
    unsigned char digest[32], signature[64];
    size_t hash_size;
    char *block = malloc(4096);
    esp_ota_handle_t handle;
    const char *error = "unable to prepare upgrade";
    esp_app_desc_t image;
    const size_t prefix = sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t);
    const size_t header = prefix + sizeof(image);
    if (!block || upload_read(&stream, block, header)) goto fail;
    memcpy(&image, block + prefix, sizeof(image));
    if ((unsigned char)block[0] != ESP_IMAGE_HEADER_MAGIC || !compatible(&image)) {
        error = "wrong project, panel or version";
        goto fail;
    }
    if (psa_crypto_init() != PSA_SUCCESS ||
        psa_hash_setup(&hash, PSA_ALG_SHA_256) != PSA_SUCCESS ||
        psa_hash_update(&hash, (const uint8_t *)block, header) != PSA_SUCCESS ||
        esp_ota_begin(part, image_length, &handle) != ESP_OK) goto fail;
    if (esp_ota_write(handle, block, header) != ESP_OK) {
        esp_ota_abort(handle);
        goto fail;
    }
    for (size_t left = image_length - header; left;) {
        int n = left > 4096 ? 4096 : (int)left;
        if (!power_ok || upload_read(&stream, block, n) ||
            psa_hash_update(&hash, (const uint8_t *)block, n) != PSA_SUCCESS ||
            esp_ota_write(handle, block, n) != ESP_OK) {
            esp_ota_abort(handle);
            error = "transfer failed";
            goto fail;
        }
        left -= n;
    }
    error = "invalid firmware signature";
    if (upload_read(&stream,(char *)signature,sizeof(signature)) ||
        psa_hash_finish(&hash,digest,sizeof(digest),&hash_size) != PSA_SUCCESS ||
        hash_size != sizeof(digest) || !verify_signature(digest,signature)) {
        esp_ota_abort(handle);
        goto fail;
    }
    error = "invalid firmware image";
    if (esp_ota_end(handle) != ESP_OK ||
        esp_ota_get_partition_description(part, &image) != ESP_OK ||
        !compatible(&image)) goto fail;
    pending = part;
    free(block);
    int64_t at = esp_timer_get_time() + 1500000;
    portENTER_CRITICAL(&guard);
    reboot_at = at;
    portEXIT_CRITICAL(&guard);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":true}");
fail:
    psa_hash_abort(&hash);
    set_outcome("rejected");
    free(block);
    busy = 0;
    return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, error);
}
