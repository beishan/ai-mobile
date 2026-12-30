#include "platform/esp_maintenance.h"
#include "platform/esp_config_backup.h"
#include "platform/esp_state_store.h"
#include "platform/esp_upgrade.h"
#include "platform/esp_async_runtime.h"
#include "platform/file_commit.h"
#include "platform/storage_io.h"
#include "platform/upload_stream.h"
#include "app/archive.h"
#include "app/reading_stats.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdatomic.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define ROOT "/sdcard/.ai_mobile"
#define EXPORT "/sdcard/.reader-export"
#define INPUT "/sdcard/.reader-import"
#define UNDO "/sdcard/.reader-before-restore"
#define SYNC ROOT "/sync.pending"

enum { IDLE,SAVE,RESTORE,RESET,SEAL,UNSEAL,WORK,OK,ERROR,REBOOT };
static atomic_int state;
static int64_t restart_at;
int maintenance_busy(void) { return state!=IDLE; }

static int sync_state(void) {
    if (esp_config_reset(0)) return -1;
    unlink(ROOT "/app_state.bak");
    return unlink(SYNC);
}

int maintenance_recover(void) {
    if (access(ROOT,F_OK)) return errno==ENOENT?0:-1;
    if (file_commit_recover(SYNC) || file_commit_recover(UNDO) ||
        archive_recover(ROOT,UNDO)) return -1;
    if (!access(SYNC,F_OK)) return sync_state();
    return 0;
}

static int restore(void) {
    file_commit_t tx;
    if (file_commit_begin(&tx,SYNC)) return -1;
    if (fputs("1",tx.file)<0) { file_commit_abort(&tx); return -1; }
    if (file_commit_finish(&tx)) return -1;
    int rc=archive_restore(ROOT,INPUT,UNDO);
    if (rc) {
        /* A failed rollback must be retried before accepting new writes. */
        if (!access(ROOT "/restore.pending",F_OK)) esp_restart();
        unlink(SYNC);
        return -1;
    }
    unlink(INPUT);
    /* Recover the NVS preference on boot even if power is lost here. */
    (void)sync_state();
    return 0;
}

/* The main task owns the live reader, save queue and restart decision. */
void maintenance_poll(app_state_t *a) {
    int cmd=state;
    if (cmd==REBOOT && esp_timer_get_time()>=restart_at) esp_restart();
    if (cmd<SAVE || cmd>UNSEAL || !atomic_compare_exchange_strong(&state,&cmd,WORK)) return;
    int rc=-1;
    if (!esp_upgrade_busy() && !a->reader_library_loading &&
        esp_async_pagination_snapshot().phase==ESP_ASYNC_IDLE &&
        (cmd==SAVE || a->page==APP_PAGE_WIFI_SETUP || a->page==APP_PAGE_SETTINGS)) {
        reading_stats_tick(time(NULL),0,0,0);
        if (!esp_store_save_now(a) && !reading_stats_save()) {
            storage_io_lock(STORAGE_IO_FOREGROUND);
            if (cmd==SAVE) rc=archive_create(ROOT,EXPORT);
            if (cmd==RESTORE) rc=restore();
            if (cmd==RESET) rc=esp_config_reset(1);
            if (cmd==SEAL || cmd==UNSEAL) rc=esp_config_sealed(cmd==UNSEAL);
            storage_io_unlock();
        }
    }
    state=rc?ERROR:OK;
    if (!rc && (cmd==RESET || cmd==RESTORE || cmd==UNSEAL)) {
        /* Do not allow button or deferred saves to overwrite the new state. */
        for (int i=0;i<100 && state==OK;i++) vTaskDelay(pdMS_TO_TICKS(20));
        vTaskDelay(pdMS_TO_TICKS(400));
        esp_restart();
    }
}

esp_err_t send_file(httpd_req_t *req,const char *path) {
    storage_io_lock(STORAGE_IO_BACKGROUND);
    FILE *file=fopen(path,"rb");
    storage_io_unlock();
    if (!file) return httpd_resp_send_err(req,HTTPD_404_NOT_FOUND,"file unavailable");
    httpd_resp_set_type(req,"application/octet-stream");
    httpd_resp_set_hdr(req,"Cache-Control","no-store");
    char *buf=malloc(8192);
    esp_err_t result=ESP_FAIL;
    while (buf) {
        storage_io_lock(STORAGE_IO_BACKGROUND);
        size_t n=fread(buf,1,8192,file);
        storage_io_unlock();
        if (!n) { if (!ferror(file)) result=httpd_resp_send_chunk(req,NULL,0); break; }
        if (httpd_resp_send_chunk(req,buf,n)!=ESP_OK) break;
    }
    free(buf);
    storage_io_lock(STORAGE_IO_BACKGROUND);
    fclose(file);
    storage_io_unlock();
    return result;
}

static int receive(void *ctx,char *dst,int n) { return httpd_req_recv(ctx,dst,n); }
static int receive_archive(httpd_req_t *req) {
    if (req->content_len<56 || req->content_len>ARCHIVE_LIMIT) return -1;
    file_commit_t tx;
    storage_io_lock(STORAGE_IO_BACKGROUND);
    int rc=file_commit_begin(&tx,INPUT);
    storage_io_unlock();
    if (rc) return -1;
    upload_stream_t stream={req,receive,esp_timer_get_time,esp_timer_get_time()+300000000LL,HTTPD_SOCK_ERR_TIMEOUT};
    char buf[2048];
    rc=upload_copy(&stream,tx.file,buf,sizeof(buf),req->content_len);
    storage_io_lock(STORAGE_IO_BACKGROUND);
    if (rc) file_commit_abort(&tx);
    else if (file_commit_finish(&tx) || archive_validate(INPUT)) { unlink(INPUT); rc=-1; }
    storage_io_unlock();
    return rc;
}

esp_err_t maintenance_http(httpd_req_t *req) {
    char action[24]={0};
    if (state!=IDLE || esp_upgrade_busy())
        return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"busy");
    if (httpd_req_get_hdr_value_str(req,"X-Action",action,sizeof(action))!=ESP_OK)
        return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"missing action");
    if (!strcmp(action,"undo")) return send_file(req,UNDO);
    int cmd=!strcmp(action,"backup")?SAVE:!strcmp(action,"restore")?RESTORE:
        !strcmp(action,"seal")?SEAL:!strcmp(action,"unseal")?UNSEAL:
        !strcmp(action,"RESET")?RESET:IDLE;
    if (!cmd) return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"unknown action");
    if (cmd==RESET || cmd==RESTORE || cmd==UNSEAL) {
        char confirm[16];
        if (httpd_req_get_hdr_value_str(req,"X-Confirm",confirm,sizeof(confirm))!=ESP_OK ||
            strcmp(confirm,"CONFIRM")) return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"confirm first");
    }
    if (cmd==RESTORE && receive_archive(req))
        return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"invalid reader backup");
    state=cmd;
    int64_t deadline=esp_timer_get_time()+10000000;
    while (state==cmd || state==WORK) {
        int expected=cmd;
        if (esp_timer_get_time()>deadline && atomic_compare_exchange_strong(&state,&expected,ERROR)) break;
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (state!=OK) {
        state=IDLE;
        return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"check SD card, open settings and wait for indexing");
    }
    if (cmd==SAVE) {
        esp_err_t result=send_file(req,EXPORT);
        unlink(EXPORT);
        state=IDLE;
        return result;
    }
    httpd_resp_set_type(req,"application/json");
    esp_err_t result=httpd_resp_sendstr(req,"{}");
    if (cmd==SEAL) state=IDLE;
    else { restart_at=esp_timer_get_time()+1000000; state=REBOOT; }
    return result;
}
