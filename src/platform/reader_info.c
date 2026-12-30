#if defined(__linux__) && !defined(_DEFAULT_SOURCE)
#define _DEFAULT_SOURCE
#endif
#include "app/reader_library_path.h"
#include "platform/reader_info.h"
#include "platform/storage_io.h"
#include "platform/epd_panel.h"
#include <dirent.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <sys/stat.h>
#ifdef ESP_PLATFORM
#include "esp_app_desc.h"
#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_ota_ops.h"
#include "esp_image_format.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_vfs_fat.h"
#include "platform/esp_time_sync.h"
#define BOOKS "/sdcard/books"
#define FONTS "/sdcard/fonts"
#define EPUB "/sdcard/.ai_epub_cache"
#define INDEXES "/sdcard/.ai_mobile/indexes"
#else
#include <sys/statvfs.h>
#define BOOKS "assets/books/realbook"
#define FONTS "assets/fonts/external"
#define EPUB "out/.epub_cache"
#define INDEXES "out/indexes"
#endif

static atomic_int percent, voltage;
void reader_info_power(int pct, int mv) {
    percent = pct;
    voltage = mv;
}

static uint64_t tree_bytes(char path[560],int books,int depth) {
    DIR *d=opendir(path);
    if (!d) return 0;
    size_t prefix=strlen(path);
    uint64_t bytes=0;
    struct dirent *e;
    while ((e=readdir(d))) {
        struct stat st;
        const char *name=e->d_name;
        if (*name=='.' || prefix+strlen(name)+2>560) continue;
#ifndef ESP_PLATFORM
        if (e->d_type==DT_LNK) continue;
#endif
        path[prefix]='/';
        strcpy(path+prefix+1,name);
        if (stat(path,&st)) continue;
        if (books && S_ISDIR(st.st_mode) && depth<8) bytes+=tree_bytes(path,1,depth+1);
        else if (S_ISREG(st.st_mode) && (!books || reader_path_has_book_extension(name))) bytes+=st.st_size;
    }
    path[prefix]=0;
    closedir(d);
    return bytes;
}

static uint64_t usage(const char *dir,int books) {
    char path[560];
    snprintf(path,sizeof(path),"%s",dir);
    return tree_bytes(path,books,0);
}

#define LINE(i,...) snprintf(info->rows[i],sizeof(info->rows[i]),__VA_ARGS__)
void reader_info_read(reader_info_t *info, int storage) {
    memset(info,0,sizeof(*info));
    uint64_t total = 0, available = 0;
    storage_io_lock(STORAGE_IO_BACKGROUND);
#ifdef ESP_PLATFORM
    int ok = esp_vfs_fat_info("/sdcard",&total,&available) == ESP_OK;
#else
    struct statvfs st;
    int ok = !statvfs(".",&st);
    if (ok) {
        total = (uint64_t)st.f_blocks*st.f_frsize;
        available = (uint64_t)st.f_bavail*st.f_frsize;
    }
#endif
    if (storage && ok) {
        LINE(0,"SD  %.1f MiB",total/1048576.0);
        LINE(1,"可用空间  %.1f MiB",available/1048576.0);
        LINE(2,"已使用  %.1f MiB",(total-available)/1048576.0);
        LINE(3,"书籍  %.2f MiB",usage(BOOKS,1)/1048576.0);
        LINE(4,"字体  %.2f MiB",usage(FONTS,0)/1048576.0);
        LINE(5,"正文缓存  %.2f MiB",usage(EPUB,0)/1048576.0);
        LINE(6,"索引缓存  %.2f MiB",usage(INDEXES,0)/1048576.0);
        if (available < 16777216) LINE(7,"剩余空间不足 16 MiB");
    } else if (storage) LINE(0,"SD 卡不可用");
    storage_io_unlock();
    if (storage) return;
    LINE(2,"%s",EPD_PANEL_NAME);
    LINE(3,"%s",EPD_DRIVER_NAME);
    if (ok) LINE(9,"SD  %.0f / %.0f MiB 可用",available/1048576.0,total/1048576.0);
    else LINE(9,"SD 卡不可用");
#ifdef ESP_PLATFORM
    esp_chip_info_t chip;
    esp_chip_info(&chip);
    LINE(0,"FW  %.31s",esp_app_get_description()->version);
    LINE(1,"%s rev.%d   %d cores",CONFIG_IDF_TARGET,chip.revision,chip.cores);
    uint32_t flash = 0;
    esp_flash_get_size(NULL,&flash);
    LINE(4,"Flash  %u MiB",(unsigned)(flash/1048576));
    const esp_partition_t *part = esp_ota_get_running_partition();
    esp_image_metadata_t image = {0};
    esp_partition_pos_t pos = {0};
    if (part) { pos.offset = part->address; pos.size = part->size; }
    size_t used = part && esp_image_get_metadata(&pos,&image) == ESP_OK ? image.image_len : 0;
    if (part && used && used <= part->size)
        LINE(5,"APP  %s  %.1f%%",part->label,100.0*used/part->size);
    const unsigned ram = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    LINE(6,"RAM  %u KiB   min %u KiB",(unsigned)heap_caps_get_free_size(ram)/1024,
         (unsigned)heap_caps_get_minimum_free_size(ram)/1024);
    LINE(7,"PSRAM  %u / %u KiB",(unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM)/1024,
         (unsigned)heap_caps_get_total_size(MALLOC_CAP_SPIRAM)/1024);
    if (voltage) LINE(8,"电池  %d%%   %d mV",(int)percent,(int)voltage);
    else LINE(8,"电池  --");
    char ip[16] = "--";
    wifi_ap_record_t ap;
    if (!esp_time_sync_get_ip(ip,sizeof(ip)) && esp_wifi_sta_get_ap_info(&ap)==ESP_OK)
        LINE(10,"Wi-Fi  %s   %d dBm",ip,ap.rssi);
    else LINE(10,"Wi-Fi  --");
    LINE(11,"运行时间  %lld s",(long long)(esp_timer_get_time()/1000000));
    LINE(12,"重启原因  %d",(int)esp_reset_reason());
#else
    LINE(0,"Reader simulator");
    LINE(1,"Host");
#endif
}
