#include "platform/esp_maintenance.h"
#include "platform/esp_async_runtime.h"
#include "platform/reader_info.h"
#include "app/notes.h"
#include "esp_random.h"
#include "platform/resume.h"
#include "esp_vfs_fat.h"
#include "esp_heap_caps.h"
#include "platform/esp_upgrade.h"
#include "app/reader_library_path.h"
#include "app/shelf.h"
#include "platform/file_commit.h"
#include "platform/upload_stream.h"
#include "app/reader_index.h"
#include "platform/esp_web_admin.h"

#include <ctype.h>
#include <errno.h>
#include <stdatomic.h>
#include "app/text_codec.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "esp_err.h"
#include "esp_timer.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"
#include "nvs.h"
#include "platform/esp_board_config.h"
#include "platform/esp_config_backup.h"
#include "platform/storage_io.h"
#include "platform/esp_time_sync.h"
#include "platform/esp_weather.h"

#define ADMIN_AP_SSID "AI-Reader-Setup"
#define BOOK_DIRECTORY ESP_SD_MOUNT_POINT "/books"
#define FONT_DIRECTORY ESP_SD_MOUNT_POINT "/fonts"
#define BOOK_CACHE BOOK_DIRECTORY "/.ai_mobile_index.bin"
#define BOOK_CACHE_TEMP BOOK_DIRECTORY "/.ai_mobile_index.tmp"
#define BOOK_CACHE_BACKUP BOOK_DIRECTORY "/.ai_mobile_index.bak"
#define WEATHER_NVS_NAMESPACE "qweather"
#define HTTP_UPLOAD_BUFFER_SIZE (16 * 1024)

extern const unsigned char web_admin_html_start[];
extern const unsigned char web_admin_html_end[];

static const char *TAG = "web_admin";
static httpd_handle_t admin_server;
static int admin_sd_mounted;
static int admin_provisioning;
static portMUX_TYPE admin_change_lock = portMUX_INITIALIZER_UNLOCKED;
static int admin_books_changed;
static atomic_int rotate_password;
static unsigned turns,last_ms,peak_ms;
static uint64_t total_ms;
void esp_web_admin_turn(int64_t elapsed) {
    portENTER_CRITICAL(&admin_change_lock);
    turns++;
    last_ms=(unsigned)(elapsed/1000);
    total_ms+=last_ms;
    if (last_ms>peak_ms) peak_ms=last_ms;
    portEXIT_CRITICAL(&admin_change_lock);
}
static int64_t refresh_after, wifi_reboot_after;


/* The HTTP task never follows live reader pointers while a library is reloaded. */
typedef struct {
    char *name,*title,*author;
    uint32_t id;
    int percent, favorite;
} web_book_t;

static web_book_t *published;
static int published_count, transfer_active, can_search;
static char search_text[65];

static const char *relative_name(int i) {
    const char *p=reader_library_book_path(i);
    return !strncmp(p,BOOK_DIRECTORY "/",sizeof(BOOK_DIRECTORY)) ?
        p+sizeof(BOOK_DIRECTORY):reader_path_basename(p);
}

static int compare_book(const void *left, const void *right) {
    const web_book_t *a = left, *b = right;
    return strcmp(a->name, b->name);
}

static int compare_name(const void *key, const void *item) {
    const web_book_t *book = item;
    return strcmp(key, book->name);
}

void esp_web_admin_publish(const app_state_t *a, int rebuild) {
    int count = reader_library_shelf_count();
    if (rebuild) {
        web_book_t *next = heap_caps_calloc(count, sizeof(*next), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (next) {
            for (int i = 0; i < count; ++i) {
                const reader_book_t *b=reader_library_book(i);
                const char *name=relative_name(i);
                size_t n=strlen(name)+1,t=strlen(b->title)+1;
                next[i].name=heap_caps_malloc(n+t+strlen(b->author)+1,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
                if (!next[i].name) { count=i; break; }
                strcpy(next[i].name,name);
                next[i].title=next[i].name+n;
                next[i].author=next[i].title+t;
                strcpy(next[i].title,b->title);
                strcpy(next[i].author,b->author);
                next[i].id=reader_library_book_id(i);
                next[i].percent = shelf_percent(i);
                next[i].favorite = shelf_favorite(i);
            }
            qsort(next, count, sizeof(*next), compare_book);
        }
        storage_io_lock(STORAGE_IO_BACKGROUND);
        for (int i=0;i<published_count;i++) free(published[i].name);
        free(published);
        published = next;
        published_count = next ? count : 0;
        storage_io_unlock();
    }
    int book = a->current_book;
    int complete = reader_library_book_layout_complete(book);
    int pages = reader_library_page_count(book);
    if (complete && pages && !a->reader_resume_pending) {
        storage_io_lock(STORAGE_IO_BACKGROUND);
        if (book >= 0 && book < count && published_count && a->reading.id == reader_library_book_id(book)) {
            const char *name = relative_name(book);
            web_book_t *row = bsearch(name, published, published_count, sizeof(*published), compare_name);
            if (row) row->percent = (int)((a->reader_page + 1LL) * 100 / pages);
        }
        storage_io_unlock();
    }
    portENTER_CRITICAL(&admin_change_lock);
    can_search = a->page == APP_PAGE_READER && a->tool == TOOL_WORD && complete;
    if (!can_search) search_text[0] = 0;
    portEXIT_CRITICAL(&admin_change_lock);
}

int esp_web_admin_take_search(char keyword[65]) {
    portENTER_CRITICAL(&admin_change_lock);
    int ready = can_search && search_text[0];
    if (ready) {
        memcpy(keyword, search_text, sizeof(search_text));
        can_search = search_text[0] = 0;
    }
    portEXIT_CRITICAL(&admin_change_lock);
    return ready;
}

int esp_web_admin_busy(void) {
    portENTER_CRITICAL(&admin_change_lock);
    int active = transfer_active;
    portEXIT_CRITICAL(&admin_change_lock);
    return active || esp_upgrade_busy() || maintenance_busy();
}

static void set_json(httpd_req_t *req) {
    httpd_resp_set_type(req, "application/json; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
}

static void url_decode(char *text) {
    char *source = text;
    char *dest = text;
    while (*source != '\0') {
        if (*source == '+' ) {
            *dest++ = ' ';
            source++;
        } else if (*source == '%' && isxdigit((unsigned char)source[1]) &&
                   isxdigit((unsigned char)source[2])) {
            char hex[3] = {source[1], source[2], '\0'};
            *dest++ = (char)strtol(hex, NULL, 16);
            source += 3;
        } else {
            *dest++ = *source++;
        }
    }
    *dest = '\0';
}

static int read_request_body(httpd_req_t *req, char *buffer, size_t capacity) {
    int received = 0, timeouts = 0;
    if (req->content_len <= 0 || (size_t)req->content_len >= capacity) return -1;
    while (received < req->content_len) {
        int result = httpd_req_recv(req, buffer + received, req->content_len - received);
        if (result == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts < 3) continue;
        timeouts = 0;
        if (result <= 0) return -1;
        received += result;
    }
    buffer[received] = '\0';
    return received;
}

static esp_err_t search_handler(httpd_req_t *req) {
    char text[65];
    int n = read_request_body(req, text, sizeof(text));
    if (n <= 0 || (int)strlen(text) != n || strpbrk(text, "\r\n"))
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid keyword");
    portENTER_CRITICAL(&admin_change_lock);
    int ready = can_search;
    if (ready) memcpy(search_text, text, n+1);
    portEXIT_CRITICAL(&admin_change_lock);
    if (!ready) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "open search on reader first");
    set_json(req);
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

static int form_value(const char *body, const char *key, char *dest, size_t dest_size) {
    if (httpd_query_key_value(body, key, dest, dest_size) != ESP_OK) {
        if (dest_size > 0) dest[0] = '\0';
        return -1;
    }
    url_decode(dest);
    return 0;
}

static void json_escape(const char *source, char *dest, size_t capacity) {
    size_t used = 0;
    if (capacity == 0) return;
    while (source != NULL && *source != '\0' && used + 2 < capacity) {
        unsigned char c = (unsigned char)*source++;
        if (c == '"' || c == '\\') {
            if (used + 3 >= capacity) break;
            dest[used++] = '\\';
            dest[used++] = (char)c;
        } else if (c < 0x20) {
            dest[used++] = ' ';
        } else {
            dest[used++] = (char)c;
        }
    }
    dest[used] = '\0';
}

static int safe_filename(const char *name, const char *extension) {
    size_t name_length;
    size_t extension_length;
    if (name == NULL || name[0] == '\0' || strstr(name, "..") != NULL ||
        strchr(name, '/') != NULL || strchr(name, '\\') != NULL) return 0;
    name_length = strlen(name);
    extension_length = strlen(extension);
    if (name_length <= extension_length || name_length > 240) return 0;
    for (size_t i = 0; i < name_length; i++) {
        if ((unsigned char)name[i] < 0x20) return 0;
    }
    for (size_t i = 0; i < extension_length; i++) {
        if (tolower((unsigned char)name[name_length - extension_length + i]) !=
            tolower((unsigned char)extension[i])) return 0;
    }
    return 1;
}

static int filename_matches_type(const char *type, const char *name) {
    if (strcmp(type, "books") == 0) {
        return book_relative_path(name,0) &&
               (safe_filename(name, ".txt") || safe_filename(name, ".epub"));
    }
    if (!strcmp(type, "screen")) return !strcmp(name, "sleep.jpg");
    if (strcmp(type, "fonts") == 0) return safe_filename(name, ".bin");
    return 0;
}

static const char *directory_for_type(const char *type) {
    if (strcmp(type, "books") == 0) {
        return BOOK_DIRECTORY;
    }
    if (!strcmp(type, "screen")) return ESP_SD_MOUNT_POINT;
    if (strcmp(type, "fonts") == 0) {
        return FONT_DIRECTORY;
    }
    return NULL;
}

int esp_web_admin_reboot_due(void) {
    portENTER_CRITICAL(&admin_change_lock);
    int due = wifi_reboot_after && esp_timer_get_time() >= wifi_reboot_after && !transfer_active;
    if (due) wifi_reboot_after = 0;
    portEXIT_CRITICAL(&admin_change_lock);
    return due;
}

static void mark_books_changed(int queued) {
    portENTER_CRITICAL(&admin_change_lock);
    admin_books_changed = 1;
    refresh_after = esp_timer_get_time() + (queued ? 60000000 : 1500000);
    portEXIT_CRITICAL(&admin_change_lock);
}

int esp_web_admin_take_books_changed(void) {
    int changed;
    portENTER_CRITICAL(&admin_change_lock);
    changed = admin_books_changed && !transfer_active && esp_timer_get_time() >= refresh_after;
    if (changed) admin_books_changed = 0;
    portEXIT_CRITICAL(&admin_change_lock);
    return changed;
}

static void invalidate_book_cache(void) {
    (void)file_commit_recover(BOOK_CACHE);
    unlink(BOOK_CACHE);
    unlink(BOOK_CACHE_TEMP);
    unlink(BOOK_CACHE_BACKUP);
}

static esp_err_t root_handler(httpd_req_t *req) {
    size_t length = (size_t)(web_admin_html_end - web_admin_html_start);
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, (const char *)web_admin_html_start, length);
}

static esp_err_t status_handler(httpd_req_t *req) {
    char ssid[33] = "";
    char password[65] = "";
    char host[128] = "";
    char location[64] = "";
    char api_key[128] = "";
    char safe_ssid[80];
    char safe_host[180];
    char safe_location[100];
    char response[640];
    nvs_handle_t nvs;
    size_t size;
    esp_time_sync_load_credentials(ssid, sizeof(ssid), password, sizeof(password));
    if (nvs_open(WEATHER_NVS_NAMESPACE, NVS_READONLY, &nvs) == ESP_OK) {
        size = sizeof(host); nvs_get_str(nvs, "api_host", host, &size);
        size = sizeof(location); nvs_get_str(nvs, "location", location, &size);
        size = sizeof(api_key); nvs_get_str(nvs, "api_key", api_key, &size);
        nvs_close(nvs);
    }
    json_escape(ssid, safe_ssid, sizeof(safe_ssid));
    json_escape(host, safe_host, sizeof(safe_host));
    json_escape(location, safe_location, sizeof(safe_location));
    snprintf(response, sizeof(response),
             "{\"mode\":\"%s\",\"ap_ssid\":\"%s\",\"wifi_ssid\":\"%s\","
             "\"sd_mounted\":%s,\"weather_host\":\"%s\",\"weather_location\":\"%s\","
             "\"weather_key_configured\":%s}",
             admin_provisioning ? "provisioning" : "lan", ADMIN_AP_SSID, safe_ssid,
             admin_sd_mounted ? "true" : "false", safe_host, safe_location,
             api_key[0] ? "true" : "false");
    set_json(req);
    return httpd_resp_sendstr(req, response);
}

static esp_err_t wifi_scan_handler(httpd_req_t *req) {
    esp_wifi_scan_result_t networks[ESP_WIFI_SCAN_MAX];
    char item[220];
    char ssid[90];
    int count = esp_time_sync_scan_networks(networks, ESP_WIFI_SCAN_MAX);
    set_json(req);
    httpd_resp_send_chunk(req, "[", 1);
    for (int i = 0; i < count; i++) {
        json_escape(networks[i].ssid, ssid, sizeof(ssid));
        snprintf(item, sizeof(item), "%s{\"ssid\":\"%s\",\"rssi\":%d,\"secure\":%s}",
                 i ? "," : "", ssid, networks[i].rssi,
                 networks[i].secure ? "true" : "false");
        if (httpd_resp_sendstr_chunk(req, item) != ESP_OK) return ESP_FAIL;
    }
    if (httpd_resp_send_chunk(req, "]", 1) != ESP_OK) return ESP_FAIL;
    return httpd_resp_send_chunk(req, NULL, 0);
}

static esp_err_t wifi_save_handler(httpd_req_t *req) {
    char body[512];
    char ssid[33];
    char password[65];
    if (read_request_body(req, body, sizeof(body)) < 0 ||
        form_value(body, "ssid", ssid, sizeof(ssid)) != 0 || ssid[0] == '\0' ||
        form_value(body, "password", password, sizeof(password)) != 0) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid Wi-Fi settings");
    }
    if (esp_time_sync_save_credentials(ssid, password) != 0) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "save failed");
    }
    set_json(req);
    httpd_resp_sendstr(req, "{\"ok\":true,\"restarting\":true}");
    ESP_LOGI(TAG, "Wi-Fi settings saved from web admin; restarting");
    portENTER_CRITICAL(&admin_change_lock);
    wifi_reboot_after = esp_timer_get_time() + 700000;
    portEXIT_CRITICAL(&admin_change_lock);
    return ESP_OK;
}

static esp_err_t weather_save_handler(httpd_req_t *req) {
    char body[768];
    char host[128];
    char location[64];
    char api_key[128];
    nvs_handle_t nvs;
    if (read_request_body(req, body, sizeof(body)) < 0 ||
        form_value(body, "host", host, sizeof(host)) != 0 || host[0] == '\0' ||
        form_value(body, "location", location, sizeof(location)) != 0) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid weather settings");
    }
    form_value(body, "api_key", api_key, sizeof(api_key));
    if (nvs_open(WEATHER_NVS_NAMESPACE, NVS_READWRITE, &nvs) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "NVS open failed");
    }
    nvs_set_str(nvs, "api_host", host);
    nvs_set_str(nvs, "location", location);
    if (api_key[0] != '\0') nvs_set_str(nvs, "api_key", api_key);
    esp_err_t result = nvs_commit(nvs);
    nvs_close(nvs);
    if (result != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "save failed");
    }
    if (esp_time_sync_wifi_connected() && esp_weather_request_update() != 0) {
        ESP_LOGW(TAG, "weather update is already running or could not be started");
    }
    set_json(req);
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

static int request_file_parameters(httpd_req_t *req, char *type, size_t type_size,
                                   char *name, size_t name_size,
                                   const char **directory) {
    char query[1536];
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
        httpd_query_key_value(query, "type", type, type_size) != ESP_OK) return -1;
    *directory = directory_for_type(type);
    if (*directory == NULL) return -1;
    if (name != NULL) {
        if (httpd_query_key_value(query, "name", name, name_size) != ESP_OK) return -1;
        url_decode(name);
        if (!strcmp(type,"books") ? !book_relative_path(name,0) : !filename_matches_type(type,name)) return -1;
    }
    return 0;
}

static esp_err_t files_list_handler(httpd_req_t *req) {
    char type[16];
    const char *directory;
    DIR *dir;
    struct dirent *entry;
    if (request_file_parameters(req, type, sizeof(type), NULL, 0,
                                &directory) != 0) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid file type");
    }
    set_json(req);
    httpd_resp_send_chunk(req, "[", 1);
    if (!strcmp(type,"books")) {
        int emitted=0;
        for (int i=0;;i++) {
            char name[984],title[328],author[136],line[1680];
            storage_io_lock(STORAGE_IO_BACKGROUND);
            if (i>=published_count) { storage_io_unlock(); break; }
            web_book_t row=published[i];
            json_escape(row.name,name,sizeof(name));
            json_escape(row.title,title,sizeof(title));
            json_escape(row.author,author,sizeof(author));
            char path[544];
            struct stat st;
            int found=snprintf(path,sizeof(path),BOOK_DIRECTORY "/%s",row.name)<(int)sizeof(path) &&
                !stat(path,&st);
            storage_io_unlock();
            if (!found) continue;
            snprintf(line,sizeof(line),"%s{\"name\":\"%s\",\"title\":\"%s\",\"author\":\"%s\","
                "\"book\":\"%08x\",\"size\":%lu,\"percent\":%d,\"favorite\":%d}",
                emitted++?",":"",name,title,author,(unsigned)row.id,(unsigned long)st.st_size,row.percent,row.favorite);
            if (httpd_resp_sendstr_chunk(req,line)!=ESP_OK) return ESP_FAIL;
        }
        if (httpd_resp_sendstr_chunk(req,"]")!=ESP_OK) return ESP_FAIL;
        return httpd_resp_send_chunk(req,NULL,0);
    }
    storage_io_lock(STORAGE_IO_FOREGROUND);
    dir = admin_sd_mounted ? opendir(directory) : NULL;
    int first = 1;
    while (dir != NULL && (entry = readdir(dir)) != NULL) {
        char path[512];
        char escaped[500];
        char item[700];
        struct stat info;
        if (!filename_matches_type(type, entry->d_name)) continue;
        snprintf(path, sizeof(path), "%s/%s", directory, entry->d_name);
        if (stat(path, &info) != 0 || S_ISDIR(info.st_mode)) continue;
        json_escape(entry->d_name, escaped, sizeof(escaped));
        int percent = -1, favorite = 0;
        if (!strcmp(type, "books") && published_count) {
            web_book_t *row = bsearch(entry->d_name, published, published_count, sizeof(*published), compare_name);
            if (row) {
                percent = row->percent;
                favorite = row->favorite;
            }
        }
        snprintf(item, sizeof(item), "%s{\"name\":\"%s\",\"size\":%lu,\"percent\":%d,\"favorite\":%d}",
                 first ? "" : ",", escaped, (unsigned long)info.st_size, percent, favorite);
        first = 0;
        storage_io_unlock();
        esp_err_t sent = httpd_resp_sendstr_chunk(req, item);
        storage_io_lock(STORAGE_IO_FOREGROUND);
        if (sent != ESP_OK) {
            closedir(dir);
            storage_io_unlock();
            return ESP_FAIL;
        }
    }
    if (dir != NULL) closedir(dir);
    storage_io_unlock();
    if (httpd_resp_send_chunk(req, "]", 1) != ESP_OK) return ESP_FAIL;
    return httpd_resp_send_chunk(req, NULL, 0);
}

static int receive_upload(void *context, char *buffer, int length) {
    return httpd_req_recv(context, buffer, length);
}

static esp_err_t upload_file(httpd_req_t *req) {
    char type[16];
    char name[256];
    char path[512];
    char *buffer;
    const char *directory;
    file_commit_t tx;
    upload_stream_t stream = {
        .context = req, .receive = receive_upload, .now = esp_timer_get_time,
        .deadline = esp_timer_get_time() + 10LL * 60 * 1000000,
        .timeout_error = HTTPD_SOCK_ERR_TIMEOUT
    };
    int remaining = req->content_len;
    size_t max_size;
    unsigned char name_size_bytes[2];
    int name_length;
    if (req->content_len > 17U*1024*1024 || !admin_sd_mounted || request_file_parameters(req, type, sizeof(type), NULL, 0,
                                                     &directory) != 0 ||
        remaining < 3 ||
        upload_read(&stream, (char *)name_size_bytes, sizeof(name_size_bytes)) != 0) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid upload");
    }
    remaining -= (int)sizeof(name_size_bytes);
    name_length = name_size_bytes[0] | (name_size_bytes[1] << 8);
    if (name_length <= 0 || name_length >= (int)sizeof(name) ||
        name_length > remaining ||
        upload_read(&stream, name, name_length) != 0) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid filename");
    }
    name[name_length] = '\0';
    remaining -= name_length;
    if ((int)strlen(name) != name_length || !filename_matches_type(type, name)) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "unsupported filename");
    }
    snprintf(path, sizeof(path), "%s/%s", directory, name);
    if (!strcmp(type,"books")) {
        char value[96];
        unsigned total, crc, offset, replace;
        int end = 0;
        if (httpd_req_get_hdr_value_str(req, "X-Book-Range", value, sizeof(value)) != ESP_OK ||
            sscanf(value,"%9u,%8x,%9u,%1u%n",&total,&crc,&offset,&replace,&end) != 4 ||
            value[end] || replace > 1)
            return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"missing upload range");
        uint64_t capacity, available;
        storage_io_lock(STORAGE_IO_BACKGROUND);
        int error = esp_vfs_fat_info(ESP_SD_MOUNT_POINT,&capacity,&available);
        storage_io_unlock();
        if (error) return httpd_resp_send_err(req,HTTPD_500_INTERNAL_SERVER_ERROR,"SD unavailable");
        upload_reply_t reply;
        upload_request_t range = {total, crc, offset, (int)replace};
        int rc = resume_upload(path,range,&stream,remaining,available,&reply);
        if (rc) return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,
            rc == -2 ? "SD space insufficient" : rc == -3 ? "CRC mismatch" : "upload interrupted or offset changed");
        if (reply.published && remaining>0) {
            storage_io_lock(STORAGE_IO_BACKGROUND);
            reader_forget_fingerprint(path, total);
            invalidate_book_cache();
            storage_io_unlock();
            mark_books_changed(httpd_req_get_hdr_value_len(req,"X-Book-Queued") > 0);
        }
        snprintf(value,sizeof(value),"{\"offset\":%u,\"exists\":%d,\"published\":%d}",
                 (unsigned)reply.offset, reply.exists, reply.published);
        set_json(req);
        return httpd_resp_sendstr(req,value);
    }
    max_size = 16U * 1024U * 1024U;
    if (!strcmp(type, "screen")) max_size = 2U * 1024 * 1024;
    if (remaining <= 0 || (size_t)remaining > max_size) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "file size rejected");
    }
    buffer = malloc(HTTP_UPLOAD_BUFFER_SIZE);
    if (buffer == NULL) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "upload buffer unavailable");
    }
    storage_io_lock(STORAGE_IO_FOREGROUND);
    mkdir(directory, 0775);
    snprintf(path, sizeof(path), "%s/%s", directory, name);
    if (file_commit_begin(&tx, path) != 0) {
        storage_io_unlock();
        free(buffer);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "open failed");
    }
    storage_io_unlock();
    int result = upload_copy(&stream, tx.file, buffer, HTTP_UPLOAD_BUFFER_SIZE, remaining);
    free(buffer);
    storage_io_lock(STORAGE_IO_BACKGROUND);
    if (result) {
        file_commit_abort(&tx);
        storage_io_unlock();
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "upload interrupted");
    }
    if (file_commit_finish(&tx) != 0) {
        storage_io_unlock();
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "commit failed");
    }
    storage_io_unlock();
    ESP_LOGI(TAG, "uploaded %s", path);
    set_json(req);
    return httpd_resp_sendstr(req, "{\"ok\":true,\"library_refreshing\":true}");
}

static esp_err_t file_upload_handler(httpd_req_t *req) {
    portENTER_CRITICAL(&admin_change_lock);
    transfer_active = 1;
    portEXIT_CRITICAL(&admin_change_lock);
    esp_err_t result = upload_file(req);
    portENTER_CRITICAL(&admin_change_lock);
    transfer_active = 0;
    portEXIT_CRITICAL(&admin_change_lock);
    return result;
}

static esp_err_t file_delete_handler(httpd_req_t *req) {
    char type[16];
    char name[490];
    char path[544];
    const char *directory;
    if (!admin_sd_mounted || request_file_parameters(req, type, sizeof(type), name, sizeof(name),
                                                     &directory) != 0) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid delete");
    }
    snprintf(path, sizeof(path), "%s/%s", directory, name);
    storage_io_lock(STORAGE_IO_FOREGROUND);
    if (unlink(path) != 0) {
        storage_io_unlock();
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "file not found");
    }
    if (strcmp(type, "books") == 0) {
        (void)upload_discard(path);
        invalidate_book_cache();
        mark_books_changed(0);
    }
    storage_io_unlock();
    ESP_LOGI(TAG, "deleted %s", path);
    set_json(req);
    return httpd_resp_sendstr(req, "{\"ok\":true,\"restart_recommended\":true}");
}

static void dns_task(void *argument) {
    unsigned char request[512];
    unsigned char response[528];
    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    struct sockaddr_in address = {0};
    (void)argument;
    if (sock < 0) vTaskDelete(NULL);
    address.sin_family = AF_INET;
    address.sin_port = htons(53);
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(sock, (struct sockaddr *)&address, sizeof(address)) != 0) {
        close(sock);
        vTaskDelete(NULL);
    }
    while (1) {
        struct sockaddr_in client;
        socklen_t client_length = sizeof(client);
        int length = recvfrom(sock, request, sizeof(request), 0,
                              (struct sockaddr *)&client, &client_length);
        if (length < 12 || length + 16 > (int)sizeof(response)) continue;
        int end = 12;
        while (end < length && request[end] != 0) end += request[end] + 1;
        end += 5;
        if (end > length) continue;
        memcpy(response, request, (size_t)end);
        response[2] = 0x81; response[3] = 0x80;
        response[6] = 0; response[7] = 1;
        response[8] = response[9] = response[10] = response[11] = 0;
        unsigned char answer[] = {0xc0, 0x0c, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4,
                                  192, 168, 4, 1};
        memcpy(response + end, answer, sizeof(answer));
        sendto(sock, response, (size_t)end + sizeof(answer), 0,
               (struct sockaddr *)&client, client_length);
    }
}

/* A single local management session. Credentials rotate when the server stops. */
static char password[17], session[33];
static int64_t expires, next_login;
static int login_failures;

static void random_hex(char *dest, int digits) {
    unsigned char buf[16];
    esp_fill_random(buf, sizeof(buf));
    for (int i = 0; i < digits/2; i++) snprintf(dest + 2*i, 3, "%02x", buf[i]);
}

const char *esp_web_admin_password(void) { return password; }

int esp_web_admin_refresh_password(void) {
    if (rotate_password!=1) return 0;
    random_hex(password,16);
    rotate_password=0;
    return 1;
}

static esp_err_t logout_handler(httpd_req_t *req) {
    session[0]=0;
    expires=0;
    if (!strcmp(req->uri,"/api/rotate")) rotate_password=1;
    set_json(req);
    return httpd_resp_sendstr(req,"{}");
}

static esp_err_t login_handler(httpd_req_t *req) {
    char supplied[18];
    int64_t now = esp_timer_get_time();
    if (rotate_password || now < next_login || req->content_len != 16 ||
        read_request_body(req, supplied, sizeof(supplied)) != 16 || !password[0] ||
        memcmp(supplied,password,16)) {
        if (now >= next_login && ++login_failures >= 5) {
            next_login = now + 30000000;
            login_failures = 0;
        }
        return httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "login denied");
    }
    login_failures = 0;
    random_hex(session,32);
    expires = now + 900000000;
    char body[96];
    snprintf(body,sizeof(body),"{\"token\":\"%s\",\"provisioning\":%d}",session,admin_provisioning);
    set_json(req);
    return httpd_resp_sendstr(req,body);
}

static esp_err_t diagnostics_handler(httpd_req_t *req) {
    reader_info_t info;
    set_json(req);
    if (httpd_resp_sendstr_chunk(req,"[") != ESP_OK) return ESP_FAIL;
    int first = 1;
    for (int storage=0;storage<=1;storage++) {
        reader_info_read(&info,storage);
        for (int i=0;i<INFO_ROWS;i++) {
            if (!info.rows[i][0]) continue;
            char escaped[184], line[192];
            json_escape(info.rows[i],escaped,sizeof(escaped));
            snprintf(line,sizeof(line),"%s\"%s\"",first?"":",",escaped);
            if (httpd_resp_sendstr_chunk(req,line)!=ESP_OK) return ESP_FAIL;
            first=0;
        }
    }
    if (httpd_resp_sendstr_chunk(req,"]")!=ESP_OK) return ESP_FAIL;
    return httpd_resp_send_chunk(req,NULL,0);
}

static esp_err_t notes_handler(httpd_req_t *req) {
    if (!admin_sd_mounted) return httpd_resp_send_err(req,HTTPD_500_INTERNAL_SERVER_ERROR,"SD unavailable");
    if (req->method==HTTP_POST) {
        char body[1300],text[780],tags[200],index[16],book[16],extra,star[4],del[4];
        unsigned row,id;
        if (read_request_body(req,body,sizeof(body))<0 ||
            form_value(body,"id",index,sizeof(index)) || form_value(body,"book",book,sizeof(book)) ||
            form_value(body,"text",text,sizeof(text)) || form_value(body,"tags",tags,sizeof(tags)) ||
            form_value(body,"star",star,sizeof(star)) || form_value(body,"del",del,sizeof(del)) ||
            sscanf(index,"%7u%c",&row,&extra)!=1 || sscanf(book,"%8x%c",&id,&extra)!=1 ||
            notes_update(row,id,text,tags,!strcmp(star,"1"),!strcmp(del,"1")))
            return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"note update failed");
        set_json(req);
        return httpd_resp_sendstr(req,"{}");
    }
    char q[96],offset[16]={0};
    if (httpd_req_get_url_query_str(req,q,sizeof(q))==ESP_OK)
        (void)httpd_query_key_value(q,"start",offset,sizeof(offset));
    long from=strtol(offset,NULL,10);
    if (from<0 || from>65536) return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"bad offset");
    set_json(req);
    if (httpd_resp_sendstr_chunk(req,"[")!=ESP_OK) return ESP_FAIL;
    int start=0;
    note_t records[4];
    while (start<32) {
        int count=notes_batch(from+start,records,4);
        if (count<0) return ESP_FAIL;
        for (int i=0;i<count;i++) {
            note_t *n=&records[i];
            char title[196],chapter[196],excerpt[392],comment[520],tags[132],line[1792];
            json_escape(n->title,title,sizeof(title));
            json_escape(n->chapter,chapter,sizeof(chapter));
            json_escape(n->excerpt,excerpt,sizeof(excerpt));
            json_escape(n->comment,comment,sizeof(comment));
            json_escape(n->tags,tags,sizeof(tags));
            snprintf(line,sizeof(line),
                "%s{\"book\":\"%08x\",\"page\":%u,\"offset\":%u,\"time\":%u,"
                "\"title\":\"%s\",\"chapter\":\"%s\",\"excerpt\":\"%s\",\"text\":\"%s\","
                "\"tags\":\"%s\",\"id\":%u,\"star\":%u}",
                start+i?",":"",(unsigned)n->book,(unsigned)n->page,(unsigned)n->offset,
                (unsigned)n->timestamp,title,chapter,excerpt,comment,tags,(unsigned)n->id,(unsigned)n->favorite);
            if (httpd_resp_sendstr_chunk(req,line)!=ESP_OK) return ESP_FAIL;
        }
        start+=count;
        if (count<4) break;
    }
    if (httpd_resp_sendstr_chunk(req,"]")!=ESP_OK) return ESP_FAIL;
    return httpd_resp_send_chunk(req,NULL,0);
}

static esp_err_t maintenance_handler(httpd_req_t *req) {
    if (!admin_sd_mounted) return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"SD unavailable");
    portENTER_CRITICAL(&admin_change_lock);
    transfer_active=1;
    portEXIT_CRITICAL(&admin_change_lock);
    esp_err_t rc=maintenance_http(req);
    portENTER_CRITICAL(&admin_change_lock);
    transfer_active=0;
    portEXIT_CRITICAL(&admin_change_lock);
    return rc;
}

static esp_err_t task_handler(httpd_req_t *req) {
    esp_async_library_snapshot_t job=esp_async_library_snapshot();
    esp_async_pagination_snapshot_t paging=esp_async_pagination_snapshot();
    char line[768];
    uint64_t capacity=0,available=0;
    storage_io_lock(STORAGE_IO_BACKGROUND);
    if (admin_sd_mounted) esp_vfs_fat_info(ESP_SD_MOUNT_POINT,&capacity,&available);
    storage_io_unlock();
    portENTER_CRITICAL(&admin_change_lock);
    int waiting=admin_books_changed;
    unsigned n=turns,last=last_ms,peak=peak_ms,avg=n?(unsigned)(total_ms/n):0;
    portEXIT_CRITICAL(&admin_change_lock);
    snprintf(line,sizeof(line),"{\"rebuilding\":%d,\"waiting\":%d,\"indexing\":%d,\"progress\":%d,\"pagination\":%d,"
        "\"total\":%llu,\"free\":%llu,\"turns\":%u,\"last\":%u,\"peak\":%u,\"mean\":%u,\"pending\":[",
        reader_library_rebuilding(),waiting,job.phase==ESP_ASYNC_RUNNING,job.progress,paging.phase==ESP_ASYNC_RUNNING?reader_library_background_progress():-1,
        (unsigned long long)capacity,(unsigned long long)available,n,last,peak,avg);
    set_json(req);
    if (httpd_resp_sendstr_chunk(req,line)!=ESP_OK) return ESP_FAIL;
    storage_io_lock(STORAGE_IO_BACKGROUND);
    DIR *dir=admin_sd_mounted?opendir(BOOK_DIRECTORY):NULL;
    struct dirent *e;
    int first=1;
    esp_err_t rc=ESP_OK;
    while (dir && (e=readdir(dir))) {
        size_t len=strlen(e->d_name);
        if (len<=7 || len>247 || strcmp(e->d_name+len-7,".resume")) continue;
        char file[320],name[248],safe[500];
        struct stat st;
        memcpy(name,e->d_name,len-7);
        name[len-7]=0;
        if (!book_relative_path(name,0)) continue;
        snprintf(file,sizeof(file),BOOK_DIRECTORY "/%s.resume",name);
        if (stat(file,&st)) continue;
        json_escape(name,safe,sizeof(safe));
        snprintf(line,sizeof(line),"%s{\"name\":\"%s\",\"size\":%lu}",first?"":",",safe,(unsigned long)st.st_size);
        first=0;
        storage_io_unlock();
        rc=httpd_resp_sendstr_chunk(req,line);
        storage_io_lock(STORAGE_IO_BACKGROUND);
        if (rc!=ESP_OK) break;
    }
    if (dir) closedir(dir);
    storage_io_unlock();
    if (rc!=ESP_OK || httpd_resp_sendstr_chunk(req,"]}")!=ESP_OK) return ESP_FAIL;
    return httpd_resp_send_chunk(req,NULL,0);
}

static esp_err_t manage_handler(httpd_req_t *req) {
    char body[3300],name[1450],target[1450],action[32],src[544],dst[544];
    if (!admin_sd_mounted || read_request_body(req,body,sizeof(body))<0 ||
        form_value(body,"op",action,sizeof(action)))
        return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"invalid request");
    set_json(req);
    if (!strcmp(action,"cancel-index")) {
        if (!reader_library_rebuilding()) return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"no active rebuild");
        reader_library_cancel();
        return httpd_resp_sendstr(req,"{}");
    }
    int create=!strcmp(action,"mkdir"),folder=create || !strcmp(action,"rmdir");
    if (form_value(body,"name",name,sizeof(name)) || !book_relative_path(name,folder))
        return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"invalid relative path");
    snprintf(src,sizeof(src),BOOK_DIRECTORY "/%.480s",name);
    if (!strcmp(action,"download")) return send_file(req,src);
    int rc=-1,changed=0;
    storage_io_lock(STORAGE_IO_BACKGROUND);
    if (!strcmp(action,"discard")) rc=upload_discard(src);
    else if (folder) rc=create?mkdir(src,0777):rmdir(src);
    else if (!strcmp(action,"delete")) {
        rc=unlink(src);
        if (!rc) {
            (void)upload_discard(src);
            invalidate_book_cache();
            changed=1;
        }
    }
    else if (!strcmp(action,"move") && !form_value(body,"to",target,sizeof(target)) &&
             book_relative_path(target,0) && reader_path_has_epub_extension(name)==reader_path_has_epub_extension(target)) {
        snprintf(dst,sizeof(dst),BOOK_DIRECTORY "/%.480s",target);
        struct stat st;
        if (stat(dst,&st) && errno==ENOENT && !stat(src,&st) && S_ISREG(st.st_mode)) {
            rc=rename(src,dst);
            if (!rc) { reader_forget_fingerprint(dst,st.st_size); changed=1; }
        }
    } else if (!strcmp(action,"encoding") && reader_path_has_txt_extension(name) &&
               !form_value(body,"to",target,sizeof(target)) && strlen(target)==1 &&
               target[0]>='0' && target[0]<'0'+TEXT_MODES && published_count) {
        web_book_t *row=bsearch(name,published,published_count,sizeof(*published),compare_name);
        if (row && !(rc=codec_set(row->id,target[0]-'0'))) {
            reader_book_slot_t slot={.id=row->id,.legacy_id=0};
            struct stat st;
            if (!stat(src,&st)) slot.legacy_id=reader_path_identity(src,st.st_size);
            rc=reader_index_discard(&slot);
            changed=1;
        }
    }
    storage_io_unlock();
    if (changed) mark_books_changed(0);
    if (rc) return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"check destination, file or card");
    return httpd_resp_sendstr(req,"{}");
}

static esp_err_t authorized_handler(httpd_req_t *req) {
    const httpd_uri_t *route = req->user_ctx;
    char auth[33];
    int64_t now = esp_timer_get_time();
    if (!session[0] || now >= expires ||
        httpd_req_get_hdr_value_str(req,"X-Reader-Session",auth,sizeof(auth)) != ESP_OK ||
        strcmp(auth,session))
        return httpd_resp_send_err(req,HTTPD_401_UNAUTHORIZED,"login required");
    if (admin_provisioning && strcmp(route->uri,"/api/logout") && strcmp(route->uri,"/api/wifi") && strcmp(route->uri,"/api/wifi/scan"))
        return httpd_resp_send_err(req,HTTPD_403_FORBIDDEN,"Wi-Fi setup only");
    expires = now + 900000000;
    return route->handler(req);
}

int esp_web_admin_start(int sd_mounted, int provisioning_mode) {
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    static const httpd_uri_t routes[] = {
        {.uri = "/api/login", .method = HTTP_POST, .handler = login_handler},
        {.uri = "/api/logout", .method = HTTP_POST, .handler = logout_handler},
        {.uri = "/api/rotate", .method = HTTP_POST, .handler = logout_handler},
        {.uri = "/api/maintenance", .method = HTTP_POST, .handler = maintenance_handler},
        {.uri = "/api/tasks", .method = HTTP_GET, .handler = task_handler},
        {.uri = "/api/manage", .method = HTTP_POST, .handler = manage_handler},
        {.uri = "/api/diagnostics", .method = HTTP_GET, .handler = diagnostics_handler},
        {.uri = "/api/notes", .method = HTTP_GET, .handler = notes_handler},
        {.uri = "/api/notes", .method = HTTP_POST, .handler = notes_handler},
        {.uri = "/api/status", .method = HTTP_GET, .handler = status_handler},
        {.uri = "/api/wifi/scan", .method = HTTP_GET, .handler = wifi_scan_handler},
        {.uri = "/api/wifi", .method = HTTP_POST, .handler = wifi_save_handler},
        {.uri = "/api/weather", .method = HTTP_POST, .handler = weather_save_handler},
        {.uri = "/api/files", .method = HTTP_GET, .handler = files_list_handler},
        {.uri = "/api/upload", .method = HTTP_POST, .handler = file_upload_handler},
        {.uri = "/api/files", .method = HTTP_DELETE, .handler = file_delete_handler},
        {.uri = "/api/version", .method = HTTP_GET, .handler = esp_upgrade_version},
        {.uri = "/api/upgrade", .method = HTTP_POST, .handler = esp_upgrade_receive},
        {.uri = "/api/search", .method = HTTP_POST, .handler = search_handler},
        {.uri = "/*", .method = HTTP_GET, .handler = root_handler}
    };
    admin_sd_mounted = sd_mounted;
    admin_provisioning = provisioning_mode;
    if (admin_server != NULL) return 0;
    if (sd_mounted) {
        storage_io_lock(STORAGE_IO_BACKGROUND);
        file_commit_recover(ESP_SD_MOUNT_POINT "/sleep.jpg");
        storage_io_unlock();
        mkdir(BOOK_DIRECTORY, 0775);
        mkdir(FONT_DIRECTORY, 0775);
    }
    random_hex(password,16);
    session[0] = 0;
    config.stack_size = 20480;
    config.max_uri_handlers = 28;
    config.uri_match_fn = httpd_uri_match_wildcard;
    config.lru_purge_enable = true;
    if (httpd_start(&admin_server, &config) != ESP_OK) return -1;
    for (size_t i = 0; i < sizeof(routes) / sizeof(routes[0]); i++) {
        httpd_uri_t route = routes[i];
        if (route.handler != login_handler && route.handler != root_handler) {
            route.user_ctx = (void *)&routes[i];
            route.handler = authorized_handler;
        }
        if (httpd_register_uri_handler(admin_server, &route) != ESP_OK) {
            esp_web_admin_stop();
            return -1;
        }
    }
    if (provisioning_mode) {
        xTaskCreate(dns_task, "captive_dns", 4096, NULL, tskIDLE_PRIORITY + 1, NULL);
    }
    ESP_LOGI(TAG, "web admin started in %s mode", provisioning_mode ? "provisioning" : "LAN");
    return 0;
}

void esp_web_admin_stop(void) {
    if (admin_server != NULL) {
        if (httpd_stop(admin_server) != ESP_OK) {
            ESP_LOGW(TAG, "failed to stop web admin");
            return;
        }
        admin_server = NULL;
        password[0] = session[0] = 0;
        ESP_LOGI(TAG, "web admin stopped");
    }
}

int esp_web_admin_is_running(void) {
    return admin_server != NULL;
}
