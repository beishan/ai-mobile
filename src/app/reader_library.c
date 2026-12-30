#if defined(__linux__) && !defined(_DEFAULT_SOURCE)
#define _DEFAULT_SOURCE
#endif
#include "app/text_codec.h"
#include "app/reader_library.h"
#include "app/shelf.h"
#include "app/reader_library_path.h"

#include "app/app_state.h"
#include "app/epub_reader.h"
#include "font/font.h"
#include "platform/storage_io.h"
#include "app/reader_index.h"

#include <ctype.h>
#include <limits.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdatomic.h>
#include <string.h>
#include <sys/stat.h>

#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif

#define READER_PAGE_TEXT_MAX 4096
#define READER_INITIAL_READY_PAGES 16
#define READER_PAGE_CACHE_SIZE 3

static reader_book_slot_t *slots;
static int slot_capacity;
static atomic_int loaded_count, library_size, rebuilding;
typedef struct { uint32_t id; int book; } id_row_t;
static id_row_t *lookup;
static int lookup_size;

static int compare_lookup(const void *left,const void *right) {
    const id_row_t *a=left,*b=right;
    if (a->id!=b->id) return a->id>b->id?1:-1;
    return a->book-b->book;
}

/* Index both content and pre-migration path IDs. Temporary browser
 * books outside the shelf are checked separately. Allocation failure falls
 * back to a linear scan, without preventing reading or recovery. */
int reader_library_find_id(uint32_t id) {
    if (!id) return -1;
    int lo=0,hi=lookup_size;
    while (lo<hi) {
        int mid=lo+(hi-lo)/2;
        if (lookup[mid].id<id) lo=mid+1;
        else hi=mid;
    }
    if (lo<lookup_size && lookup[lo].id==id) {
        int book=lookup[lo].book;
        if (book<loaded_count && (slots[book].id==id || slots[book].legacy_id==id)) return book;
    }
    for (int i=lookup_size?library_size:0;i<loaded_count;i++)
        if (slots[i].id==id || slots[i].legacy_id==id) return i;
    return -1;
}
static void fix_slot_info_pointers(reader_book_slot_t *slot);
static char page_text[READER_PAGE_TEXT_MAX];
static FILE *page_text_stream;
static uint32_t page_text_stream_book_id;
typedef struct {
    uint32_t book_id;
    int page_index;
    unsigned int used_at;
    char text[READER_PAGE_TEXT_MAX];
} reader_page_cache_entry_t;
static reader_page_cache_entry_t page_cache[READER_PAGE_CACHE_SIZE];
static unsigned int page_cache_clock;
static void invalidate_page_cache(void);
static reader_layout_t layout = {20, 0, 424, 690, 36, 1, 0, 0};
static int cache_enabled, complete_scan;
static size_t root_length;

const char *reader_library_relative_path(int book) {
    const char *path=reader_library_book_path(book);
    if (!path) return "";
    return book<library_size && strlen(path)>root_length ? path+root_length : path;
}
static atomic_int extraction_error;
int reader_library_open_error(void) {
    int reason = atomic_exchange(&extraction_error,0);
    return reason == EPUB_MISSING_SECTION ? 3 : reason == EPUB_INVALID_SECTION ? 4 : 1;
}
static reader_library_progress_callback_t progress_callback;
static void *progress_context;
static reader_book_slot_t *background_result;
static reader_layout_t background_result_layout;
static uint32_t background_result_book_id;
static int background_result_book_index = -1;
static atomic_int background_result_ready;
static atomic_int background_progress;

static void *reader_large_calloc(size_t count, size_t size) {
#ifdef ESP_PLATFORM
    return heap_caps_calloc(count, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    return calloc(count, size);
#endif
}

static void *reader_large_malloc(size_t size) {
#ifdef ESP_PLATFORM
    return heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    return malloc(size);
#endif
}

static void reader_large_free(void *memory) {
#ifdef ESP_PLATFORM
    heap_caps_free(memory);
#else
    free(memory);
#endif
}

static void free_index(reader_book_slot_t *slot) {
    reader_large_free(slot->page_offsets);
    reader_large_free(slot->chapters);
    slot->page_offsets = NULL;
    slot->chapters = NULL;
    slot->page_capacity = slot->chapter_capacity = 0;
    slot->page_count = slot->chapter_count = 0;
    slot->layout_valid = slot->layout_complete = 0;
    slot->info.chapter_title = slot->title;
}

static int ensure_slots(int count) {
    if (count <= slot_capacity) return 0;
    if (count < APP_BOOK_COUNT) count = APP_BOOK_COUNT;
    reader_book_slot_t *next = reader_large_calloc(count, sizeof(*next));
    if (!next) return -1;
    storage_io_lock(STORAGE_IO_BACKGROUND);
    if (slots) {
        memcpy(next, slots, slot_capacity * sizeof(*slots));
        for (int i = 0; i < slot_capacity; i++) {
            if (next[i].loaded) fix_slot_info_pointers(&next[i]);
        }
        reader_large_free(slots);
    }
    slots = next;
    slot_capacity = count;
    storage_io_unlock();
    return 0;
}

#ifdef READER_TEST_CACHE
static int fail_growth;
void reader_library_test_fail_growth(void) { fail_growth=1; }
#endif

static void *grow_table(void *data, int *capacity, int needed, size_t size) {
#ifdef READER_TEST_CACHE
    if (fail_growth) { fail_growth=0; return NULL; }
#endif
    int n = *capacity ? *capacity : 8;
    while (n < needed) {
        if (n > INT_MAX / 2) return NULL;
        n += n < 4096 ? n : n/4;
    }
    if ((size_t)n > SIZE_MAX / size) return NULL;
#ifdef ESP_PLATFORM
    void *next = heap_caps_realloc(data, n * size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    void *next = realloc(data, n * size);
#endif
    if (next) *capacity = n;
    return next;
}

int reader_reserve_index(reader_book_slot_t *slot, int offsets, int chapters) {
    if (offsets > slot->page_capacity) {
        void *next = grow_table(slot->page_offsets, &slot->page_capacity, offsets, sizeof(uint32_t));
        if (!next) return -1;
        slot->page_offsets = next;
    }
    if (chapters > slot->chapter_capacity) {
        void *next = grow_table(slot->chapters, &slot->chapter_capacity, chapters, sizeof(chapter_t));
        if (!next) return -1;
        slot->chapters = next;
    }
    return 0;
}

void reader_library_set_progress_callback(reader_library_progress_callback_t callback,
                                          void *context) {
    progress_callback = callback;
    progress_context = context;
}

static void report_index_progress(reader_book_slot_t *slot, int percent) {
    int book_index;
    if (progress_callback == NULL || slot == NULL || slots == NULL) return;
    book_index = (int)(slot - slots);
    progress_callback(book_index, percent, progress_context);
}

static const char *content_root(int create) {
#ifdef ESP_PLATFORM
    const char *root = "/sdcard/.ai_epub_cache";
    if (create) (void)mkdir(root, 0777);
#else
    const char *root = "out/.epub_cache";
    if (create) (void)mkdir("out", 0777);
    if (create) (void)mkdir(root, 0777);
#endif
    return root;
}

static int epub_content_path(uint32_t id, char *path, size_t path_size) {
    return snprintf(path, path_size, "%s/%08x.txt", content_root(1), (unsigned int)id) < (int)path_size
               ? 0 : -1;
}

static int read_utf8_character(FILE *file, char bytes[5], uint32_t *codepoint) {
    int first = fgetc(file);
    int length = 1;
    if (first == EOF) return 0;
    bytes[0] = (char)first;
    if ((first & 0xe0) == 0xc0) length = 2;
    else if ((first & 0xf0) == 0xe0) length = 3;
    else if ((first & 0xf8) == 0xf0) length = 4;
    for (int i = 1; i < length; i++) {
        int next = fgetc(file);
        if (next == EOF || (next & 0xc0) != 0x80) {
            if (next != EOF) ungetc(next, file);
            length = i;
            break;
        }
        bytes[i] = (char)next;
    }
    bytes[length] = '\0';
    {
        const unsigned char *cursor = (const unsigned char *)bytes;
        if (!font_decode_utf8(&cursor, codepoint)) *codepoint = (unsigned char)bytes[0];
    }
    return length;
}

static int line_is_chapter(const char *line) {
    const unsigned char *p = (const unsigned char *)line;
    while (*p != '\0' && isspace(*p)) p++;
    if (strncmp((const char *)p, "Chapter ", 8) == 0 ||
        strncmp((const char *)p, "CHAPTER ", 8) == 0) return 1;
    if (strncmp((const char *)p, "序章", strlen("序章")) == 0 ||
        strncmp((const char *)p, "楔子", strlen("楔子")) == 0 ||
        strncmp((const char *)p, "前言", strlen("前言")) == 0 ||
        strncmp((const char *)p, "后记", strlen("后记")) == 0 ||
        strncmp((const char *)p, "尾声", strlen("尾声")) == 0) return 1;
    if (strncmp((const char *)p, "第", strlen("第")) == 0 &&
        (strstr((const char *)p, "章") != NULL || strstr((const char *)p, "节") != NULL ||
         strstr((const char *)p, "卷") != NULL || strstr((const char *)p, "部") != NULL)) return 1;
    return 0;
}

static void add_chapter(reader_book_slot_t *slot, const char *line, int page) {
    size_t len;
    int depth = epub_heading_depth((unsigned char)*line);
    if (depth && reader_path_has_epub_extension(slot->path)) line++;
    else if (!line_is_chapter(line)) return;
    if (!*line) return;
    if (slot->chapter_count == 0 && page > 0) {
        slot->chapters[0] = (chapter_t){0};
        snprintf(slot->chapters[0].title, READER_CHAPTER_TITLE_MAX, "正文");
        slot->chapters[0].page = 0;
        slot->chapter_count = 1;
    }
    len = strlen(line);
    while (len > 0 && (line[len - 1] == '\r' || line[len - 1] == '\n' ||
                       line[len - 1] == ' ' || line[len - 1] == '\t')) len--;
    if (len >= READER_CHAPTER_TITLE_MAX) len = READER_CHAPTER_TITLE_MAX - 1;
    memset(&slot->chapters[slot->chapter_count], 0, sizeof(chapter_t));
    char *title = slot->chapters[slot->chapter_count].title;
    size_t indent = depth > 1 ? (size_t)(depth - 1) * 2 : 0;
    if (len + indent >= READER_CHAPTER_TITLE_MAX) {
        len = READER_CHAPTER_TITLE_MAX - indent - 1;
        while (len && ((unsigned char)line[len] & 0xc0) == 0x80) len--;
    }
    memset(title, ' ', indent);
    memcpy(title + indent, line, len);
    slot->chapters[slot->chapter_count].page = page;
    slot->chapter_count++;
}

static int index_book_with_layout(reader_book_slot_t *slot,
                                  const reader_layout_t *active_layout,
                                  int page_limit, int report_progress) {
    FILE *file;
    struct stat info;
    char line[READER_CHAPTER_TITLE_MAX] = {0};
    int line_len = 0;
    int line_page = 0;
    int page = 0;
    int line_number = 0;
    int line_width = active_layout->indent_enabled ? active_layout->font_size * 2 : 0;
    int max_lines = active_layout->line_height > 0
                        ? active_layout->content_height / active_layout->line_height : 1;
    long next_progress_offset;
    int next_progress_percent = 20;
    long page_start = 0;
    long byte_offset = 0;
    int64_t next_io_yield = 4096;
    storage_io_lock(STORAGE_IO_BACKGROUND);
    file = fopen(slot_source(slot), "rb");
    if (file == NULL || stat(slot_source(slot), &info) != 0) {
        if (file != NULL) fclose(file);
        storage_io_unlock();
        return -1;
    }
    slot->from_index = 0;
    slot->page_count = 0;
    slot->chapter_count = 0;
    slot->truncated = 0;
    slot->layout_valid = 0;
    slot->info.chapter_title = slot->title;
    if (info.st_size > LONG_MAX || info.st_size > UINT32_MAX ||
        reader_reserve_index(slot, 2, 2) != 0) goto failed;
    next_progress_offset = info.st_size > 0 ? info.st_size / 5 : 1;
    if (next_progress_offset < 1) next_progress_offset = 1;
    if (report_progress) {
        storage_io_unlock();
        report_index_progress(slot, 0);
        storage_io_lock(STORAGE_IO_BACKGROUND);
    }
    if (max_lines < 1) max_lines = 1;
    {
        unsigned char bom[3];
        size_t read = fread(bom, 1, sizeof(bom), file);
        if (read == 3 && bom[0] == 0xef && bom[1] == 0xbb && bom[2] == 0xbf) {
            page_start = 3;
            byte_offset = 3;
        } else {
            fseek(file, 0, SEEK_SET);
        }
    }
    slot->page_offsets[0] = page_start;
    int checkpoint_page = 2048;
    if (page_limit < 1) {
        page_limit = INT_MAX - 2;
        reader_checkpoint_t resume;
        if (!report_progress && reader_index_load(slot, active_layout, &resume, 0)) {
            if (slot->layout_complete) {
                fclose(file);
                storage_io_unlock();
                return 0;
            }
            page = slot->page_count;
            page_start = byte_offset = slot->page_offsets[page];
            line_page = resume.line_page;
            line_len = resume.line_length;
            line_width = resume.width;
            memcpy(line, resume.line, sizeof(line));
            if (fseek(file, byte_offset, SEEK_SET) != 0) goto failed;
            checkpoint_page = page > INT_MAX / 2 ? INT_MAX : page * 2;
        }
    }
    while (page < page_limit) {
        if (slot->cache_enabled && page == checkpoint_page) {
            reader_checkpoint_t cursor = {line_page, line_len, line_width, {0}};
            memcpy(cursor.line, line, sizeof(line));
            slot->page_count = page;
            (void)reader_index_save(slot, active_layout, &cursor);
            checkpoint_page = page > INT_MAX / 2 ? INT_MAX : page * 2;
        }
        if (reader_reserve_index(slot, page + 2, slot->chapter_count + 2) != 0) goto failed;
        long character_offset = byte_offset;
        char bytes[5];
        uint32_t cp;
        int byte_count = read_utf8_character(file, bytes, &cp);
        int advance;
        if (byte_count == 0) break;
        byte_offset += byte_count;
        if (byte_offset >= next_io_yield) {
            storage_io_unlock();
            storage_io_lock(STORAGE_IO_BACKGROUND);
            if (reader_library_cancelled()) goto failed;
            next_io_yield = (int64_t)byte_offset + 4096;
        }
        if (byte_offset >= next_progress_offset && next_progress_percent < 100) {
            if (report_progress) {
                storage_io_unlock();
                report_index_progress(slot, next_progress_percent);
                storage_io_lock(STORAGE_IO_BACKGROUND);
            } else {
                atomic_store_explicit(&background_progress, next_progress_percent,
                                      memory_order_relaxed);
            }
            next_progress_percent += 20;
            next_progress_offset = (int64_t)info.st_size * next_progress_percent / 100;
        }
        if (cp == '\f') {
            line[line_len] = '\0';
            add_chapter(slot, line, line_page);
            line_len = 0;
            page++;
            slot->page_offsets[page] = byte_offset;
            page_start = byte_offset;
            line_number = 0;
            line_width = active_layout->indent_enabled ? active_layout->font_size * 2 : 0;
            line_page = page;
            continue;
        }
        if (cp == '\r') continue;
        if (cp == '\n') {
            line[line_len] = '\0';
            add_chapter(slot, line, line_page);
            line_len = 0;
            line_number += 1 + active_layout->paragraph_gap;
            line_width = active_layout->indent_enabled ? active_layout->font_size * 2 : 0;
            if (line_number >= max_lines) {
                page++;
                slot->page_offsets[page] = byte_offset;
                page_start = byte_offset;
                line_number = 0;
            }
            line_page = page;
            continue;
        }
        if (!line_len && epub_heading_depth(cp) && reader_path_has_epub_extension(slot->path)) {
            line[line_len++] = bytes[0];
            continue;
        }
        advance = font_measure_text_family(active_layout->font_size,
                                           active_layout->font_family, bytes);
        if (active_layout->bold_enabled) advance++;
        if (line_width > 0 && line_width + advance > active_layout->content_width) {
            line_number++;
            line_width = 0;
            if (line_number >= max_lines) {
                page++;
                slot->page_offsets[page] = character_offset;
                page_start = character_offset;
                line_number = 0;
                if (fseek(file, character_offset, SEEK_SET) != 0) goto failed;
                byte_offset = character_offset;
                continue;
            }
        }
        line_width += advance;
        if (line_len + byte_count < (int)sizeof(line)) {
            memcpy(line + line_len, bytes, (size_t)byte_count);
            line_len += byte_count;
        }
    }
    if (ferror(file)) goto failed;
    if (line_len > 0) {
        line[line_len] = '\0';
        add_chapter(slot, line, line_page);
    }
    {
        long end = byte_offset;
        slot->truncated = end < info.st_size;
        if (end > page_start && page < page_limit) {
            page++;
            slot->page_offsets[page] = end;
        }
    }
    fclose(file);
    slot->page_count = page;
    if (page && byte_offset >= info.st_size && reader_path_has_epub_extension(slot->path) &&
        epub_catalog(slot) < 0) {
        storage_io_unlock();
        return -1;
    }
    if (slot->chapter_count == 0) {
        slot->chapters[0] = (chapter_t){0};
        snprintf(slot->chapters[0].title, READER_CHAPTER_TITLE_MAX, "%.*s",
                 READER_CHAPTER_TITLE_MAX - 1, slot->title);
        slot->chapters[0].page = 0;
        slot->chapter_count = 1;
    }
    slot->info.chapter_title = slot->chapters[0].title;
    slot->layout_valid = page > 0;
    slot->layout_complete = byte_offset >= info.st_size;
    if (slot->layout_complete && page && reader_index_save(slot,active_layout,NULL) && rebuilding) {
        storage_io_unlock();
        return -1;
    }
    storage_io_unlock();
    if (report_progress) report_index_progress(slot, 100);
    else atomic_store_explicit(&background_progress, 100, memory_order_relaxed);
    return page > 0 ? 0 : -1;
failed:
    fclose(file);
    storage_io_unlock();
    return -1;
}

static int index_book(reader_book_slot_t *slot) {
    return index_book_with_layout(slot, &layout, 0, 1);
}

static int index_book_initial(reader_book_slot_t *slot) {
    return index_book_with_layout(slot, &layout, READER_INITIAL_READY_PAGES, 1);
}

static void clear_slot(reader_book_slot_t *slot) {
    free_index(slot);
    reader_large_free(slot->path);
    memset(slot, 0, sizeof(*slot));
}

typedef enum { LOAD_FULL, LOAD_PREVIEW, LOAD_METADATA } load_mode_t;

static char *copy_path(const char *p) {
    size_t n=strlen(p)+1;
    if (n>READER_BOOK_PATH_MAX) return NULL;
    char *s=reader_large_malloc(n);
    if (s) memcpy(s,p,n);
    return s;
}

static int64_t stamp(const struct stat *s) {
#ifdef __APPLE__
    return (int64_t)s->st_mtime*1000000000+s->st_mtimespec.tv_nsec;
#elif defined(__linux__) && defined(__USE_XOPEN2K8)
    return (int64_t)s->st_mtime*1000000000+s->st_mtim.tv_nsec;
#else
    return s->st_mtime;
#endif
}

static uint32_t *seen;
static unsigned mask;
static int duplicate(uint32_t id,int index) {
    if (seen && id) {
        unsigned pos=(id*2654435761u)&mask;
        while (seen[pos] && seen[pos]!=id) pos=(pos+1)&mask;
        if (seen[pos]) return 1;
        seen[pos]=id;
        return 0;
    }
    for (int i=0;i<index && i<library_size;i++) if (slots[i].id==id) return 1;
    return 0;
}

static int load_known(int book_index,const char *path,load_mode_t mode,uint64_t known);
static int load_slot_mode(int i,const char *path,load_mode_t mode) {
    return load_known(i,path,mode,0);
}

static int load_known(int book_index, const char *path, load_mode_t mode,uint64_t known) {
    reader_book_slot_t *slot;
    struct stat info;
    if (book_index < 0 || book_index == INT_MAX || ensure_slots(book_index + 1) != 0 || path == NULL ||
        !reader_path_has_book_extension(path) || stat(path, &info) != 0 || !S_ISREG(info.st_mode)) return -1;
    slot = &slots[book_index];
    char *saved=copy_path(path);
    if (!saved) return -1;
    clear_slot(slot);
    path=slot->path=saved;
    slot->bytes=info.st_size;
    slot->change_stamp=stamp(&info);
    slot->legacy_id = reader_path_identity(slot->path, (long)info.st_size);
    slot->modified = info.st_mtime;
    slot->cache_enabled = cache_enabled;
    slot->fingerprint = known ? known : reader_file_fingerprint(path, slot->legacy_id, cache_enabled);
    if (!slot->fingerprint) { clear_slot(slot); return -1; }
    uint32_t id = (uint32_t)(slot->fingerprint ^ (slot->fingerprint >> 32));
    /* Identical copies in the same directory must remain independently selectable. */
    if (seen && mode==LOAD_PREVIEW) {
        for (int i=0;i<book_index;i++) if (slots[i].id==id) { id^=slot->legacy_id; break; }
    } else if (duplicate(id,book_index)) id ^= slot->legacy_id;
    slot->id = id ? id : 1;
    reader_path_copy_title(slot->title, sizeof(slot->title), path);
    snprintf(slot->author, sizeof(slot->author), "SD 卡文件");
    if (info.st_size >= 1024 * 1024) snprintf(slot->size_label, sizeof(slot->size_label), "%.1f MB", (double)info.st_size / (1024.0 * 1024.0));
    else snprintf(slot->size_label, sizeof(slot->size_label), "%u KB", (unsigned int)((info.st_size + 1023) / 1024));
    if (mode == LOAD_METADATA) {
        if (reader_path_has_epub_extension(path) &&
            (epub_content_path(slot->id,slot->content_path,sizeof(slot->content_path)) ||
             !reader_index_epub_info(slot))) {
            epub_metadata_t metadata={0};
            epub_read_metadata(path,&metadata);
            if (*metadata.title) snprintf(slot->title,sizeof(slot->title),"%s",metadata.title);
            if (*metadata.author) snprintf(slot->author,sizeof(slot->author),"%s",metadata.author);
        }
        slot->content_path[0]=0;
        snprintf(slot->file_type, sizeof(slot->file_type), "%s",
                 reader_path_has_epub_extension(path) ? "EPUB" : "TXT");
        fix_slot_info_pointers(slot);
        slot->loaded = 1;
        return 0;
    }
    if (reader_path_has_epub_extension(path)) {
        epub_metadata_t metadata = {0};
        int rc = 0;
        if (epub_content_path(slot->id, slot->content_path, sizeof(slot->content_path)) != 0 ||
            (!reader_index_epub_info(slot) && (rc = epub_extract_text(path, slot->content_path, &metadata)) != 0)) {
            extraction_error = rc;
            clear_slot(slot);
            return -1;
        }
        if (metadata.title[0] != '\0') snprintf(slot->title, sizeof(slot->title), "%s", metadata.title);
        if (metadata.author[0] != '\0') snprintf(slot->author, sizeof(slot->author), "%s", metadata.author);
        snprintf(slot->file_type, sizeof(slot->file_type), "EPUB");
    } else {
        if (codec_prepare(path,slot->id,content_root(0),slot->content_path,sizeof(slot->content_path))) {
            clear_slot(slot);
            return -1;
        }
        if (!slot->content_path[0]) strcpy(slot->content_path,"-");
        snprintf(slot->file_type, sizeof(slot->file_type), "TXT");
    }
    slot->info.title = slot->title;
    slot->info.author = slot->author;
    slot->info.size_label = slot->size_label;
    slot->info.file_type = slot->file_type;
    slot->info.chapter_title = slot->title;
    if (!reader_index_load(slot, &layout, NULL, mode == LOAD_PREVIEW) &&
        (mode == LOAD_PREVIEW ? index_book_initial(slot) : index_book(slot)) != 0) {
        clear_slot(slot);
        return -1;
    }
    slot->loaded = 1;
    slot->layout_valid = 1;
    return 0;
}

static int load_slot(int book_index, const char *path) {
    return load_slot_mode(book_index, path, LOAD_FULL);
}

static int load_slot_initial(int book_index, const char *path) {
    return load_slot_mode(book_index, path, LOAD_PREVIEW);
}

static int cache_is_enabled_for(const char *directory) {
#ifdef READER_TEST_CACHE
    if (directory && strcmp(directory, ".") == 0) return 1;
#elif defined(READER_SIM_CACHE)
    if (directory && !strcmp(directory, "assets/books/realbook")) return 1;
#endif
    return directory != NULL &&
           (strcmp(directory, "/sdcard") == 0 || strncmp(directory, "/sdcard/", 8) == 0);
}

static int clear_library(void) {
    if (ensure_slots(APP_BOOK_COUNT) != 0) return -1;
    storage_io_lock(STORAGE_IO_BACKGROUND);
    if (page_text_stream != NULL) {
        fclose(page_text_stream);
        page_text_stream = NULL;
        page_text_stream_book_id = 0;
    }
    memset(page_cache, 0, sizeof(page_cache));
    reader_large_free(lookup);
    lookup=NULL;
    lookup_size=0;
    for (int i = 0; i < slot_capacity; i++) clear_slot(&slots[i]);
    loaded_count = 0;
    cache_enabled = complete_scan = 0;
    library_size = 0;
    storage_io_unlock();
    return 0;
}

typedef struct { char *path; uint64_t fingerprint; } book_path_t;
typedef struct { book_path_t *items; int count,capacity; } scan_t;
static atomic_int invalidate_scan, cancel_requested;
void reader_library_changed(void) { invalidate_scan=1; }
int reader_library_rebuilding(void) { return rebuilding; }
void reader_library_cancel(void) {
#ifdef ESP_PLATFORM
    if (!rebuilding) return;
#endif
    cancel_requested=1;
}
void reader_library_reset_cancel(void) { cancel_requested=0; }
int reader_library_cancelled(void) { return cancel_requested; }

static int compare_paths(const void *a,const void *b) {
    return strcmp(((const book_path_t *)a)->path,((const book_path_t *)b)->path);
}

static int collect(scan_t *scan,char path[READER_BOOK_PATH_MAX],int depth,int count_only) {
    DIR *dir=opendir(path);
    if (!dir) return -1;
    size_t prefix=strlen(path);
    struct dirent *entry;
    int rc=0;
    while ((entry=readdir(dir))) {
        const char *name=entry->d_name;
        if (*name=='.') continue;
        size_t len=strlen(name);
        if (prefix+len+2>READER_BOOK_PATH_MAX) { rc=-1; break; }
        path[prefix]='/';
        memcpy(path+prefix+1,name,len+1);
#ifdef ESP_PLATFORM
        int folder=entry->d_type==DT_DIR;
#else
        struct stat st;
        if (entry->d_type==DT_LNK) continue;
        int folder=entry->d_type==DT_DIR ||
            (entry->d_type==DT_UNKNOWN && !stat(path,&st) && S_ISDIR(st.st_mode));
#endif
        if (folder) {
            if (depth>=8 || collect(scan,path,depth+1,count_only)) { rc=-1; break; }
            continue;
        }
        if (!reader_path_has_book_extension(name)) continue;
        if (count_only) { scan->count++; continue; }
        if (scan->count==scan->capacity) {
            void *next=grow_table(scan->items,&scan->capacity,scan->count+1,sizeof(book_path_t));
            if (!next) { rc=-1; break; }
            scan->items=next;
        }
        book_path_t *item=&scan->items[scan->count++];
        item->path=copy_path(path);
        item->fingerprint=0;
        if (!item->path) { rc=-1; break; }
    }
    path[prefix]=0;
    closedir(dir);
    return rc;
}

static int collect_book_paths(const char *directory,book_path_t **out) {
    if (!directory || strlen(directory)>=READER_BOOK_PATH_MAX) return -1;
    char path[READER_BOOK_PATH_MAX];
    strcpy(path,directory);
    scan_t scan={0};
    if (collect(&scan,path,0,!out)) {
        if (out) for (int i=0;i<scan.count;i++) free(scan.items[i].path);
        free(scan.items);
        return -1;
    }
    if (!out) return scan.count;
    *out=scan.items;
    if (scan.count>1) qsort(scan.items,scan.count,sizeof(book_path_t),compare_paths);
    /* Merge the sorted old and new manifests. Never reuse a fingerprint after
     * a web replacement, including same-size writes inside one FAT clock tick. */
    int old=0,refresh=atomic_exchange(&invalidate_scan,0);
    for (int i=0;!refresh && i<scan.count;i++) {
        book_path_t *p=scan.items+i;
        while (old<library_size && (!slots[old].path || strcmp(slots[old].path,p->path)<0)) old++;
        if (old>=library_size || strcmp(slots[old].path,p->path)) continue;
        struct stat st;
        if (!stat(p->path,&st) && st.st_size==slots[old].bytes && stamp(&st)==slots[old].change_stamp)
            p->fingerprint=slots[old].fingerprint;
    }
    return scan.count;
}

int reader_library_count_directory(const char *directory) {
    return collect_book_paths(directory,NULL);
}

int reader_library_book_count(void) {
    return library_size;
}

static void update_count(void) {
    int count = 0;
    while (count < slot_capacity && slots[count].loaded) count++;
    loaded_count = count;
}

uint32_t reader_library_book_id(int book_index) {
    return book_index >= 0 && book_index < loaded_count ? slots[book_index].id : 0;
}

const char *reader_library_book_path(int book_index) {
    return book_index >= 0 && book_index < loaded_count ? slots[book_index].path : "";
}

const reader_book_t *reader_library_book(int book_index) {
    return book_index >= 0 && book_index < loaded_count ? &slots[book_index].info : NULL;
}

uint32_t reader_library_anchor(int book, int page) {
    if (book < 0 || book >= loaded_count || !slots[book].layout_valid ||
        page < 0 || page >= slots[book].page_count) return 0;
    return slots[book].page_offsets[page] + 1;
}

/* A negative result means the preview has not reached this position yet. */
int reader_library_locate(int book, uint32_t offset, int page, int chapter) {
    if (book < 0 || book >= loaded_count) return -1;
    const reader_book_slot_t *slot = &slots[book];
    if (!slot->layout_valid || !slot->page_count) return -1;
    int lo = 0, hi = slot->page_count;
    if (offset && offset - 1 < slot->page_offsets[hi]) {
        while (lo + 1 < hi) {
            int mid = lo + (hi - lo) / 2;
            if (slot->page_offsets[mid] <= offset - 1) lo = mid;
            else hi = mid;
        }
        return lo;
    }
    if (!slot->layout_complete && (offset || page >= hi)) return -1;
    if (offset && chapter >= 0 && chapter < slot->chapter_count)
        return slot->chapters[chapter].page;
    return page < 0 ? 0 : (page >= hi ? hi - 1 : page);
}

void reader_library_release_layout(int book) {
    if (book < 0 || book >= loaded_count ||
        (book < library_size && book < APP_BOOK_COUNT && slots[book].page_count <= 2048 && slots[book].chapter_count <= 128)) return;
    storage_io_lock(STORAGE_IO_FOREGROUND);
    free_index(&slots[book]);
    storage_io_unlock();
}

int reader_library_page_count(int book_index) {
    return book_index >= 0 && book_index < loaded_count ? slots[book_index].page_count : 0;
}

const char *reader_library_source_text(int book_index) { return reader_library_book_path(book_index); }

int reader_library_load_book_file(int book_index, const char *path) {
    lookup_size=0;
    root_length=0;
    int result = load_slot(book_index, path);
    update_count();
    library_size = loaded_count;
    return result;
}

int reader_library_shelf_count(void) { return library_size; }

uint32_t reader_library_legacy_id(int book) {
    return book >= 0 && book < loaded_count ? slots[book].legacy_id : 0;
}

int64_t reader_library_modified(int book) {
    return book >= 0 && book < loaded_count ? slots[book].modified : 0;
}

int reader_library_index_hit(int book) {
    return book >= 0 && book < loaded_count ? slots[book].from_index : 0;
}

/* Reserve a temporary slot outside the shelf. Never discard a live book on error. */
int reader_library_open_book_file(int current, const char *path) {
    extraction_error = 0;
    if (!path) return -1;
    for (int i = 0; i < library_size; i++) {
        if (!strcmp(path, slots[i].path)) return reader_library_ensure_book_layout(i) < 0 ? -1 : i;
    }
    int target = library_size + (current == library_size && current < loaded_count);
    if (ensure_slots(target + 1) != 0) return -1;
    storage_io_lock(STORAGE_IO_FOREGROUND);
    int result = load_slot_initial(target, path);
    if (!result && target >= loaded_count) loaded_count = target + 1;
    storage_io_unlock();
    return result == 0 ? target : -1;
}

int reader_library_load_directory(const char *directory) {
    book_path_t *paths = NULL;
    int count = collect_book_paths(directory, &paths);
    int loaded = 0;
    if (count < 0 || ensure_slots(count+2) != 0 || clear_library() != 0) {
        for (int i=0;i<count;i++) free(paths[i].path);
        reader_large_free(paths);
        return -1;
    }
    root_length=strlen(directory)+1;
    cache_enabled = cache_is_enabled_for(directory);
    unsigned buckets=16;
    while (buckets<(unsigned)count*2) buckets*=2;
    mask=buckets-1;
    seen=reader_large_calloc(buckets,sizeof(*seen));
    for (int i = 0; i < count; i++) {
        load_mode_t mode = loaded < APP_BOOK_COUNT ? LOAD_PREVIEW : LOAD_METADATA;
        if (!load_known(loaded, paths[i].path, mode,paths[i].fingerprint) ||
            (mode == LOAD_PREVIEW &&
             !load_known(loaded, paths[i].path, LOAD_METADATA,paths[i].fingerprint))) {
            if (mode==LOAD_PREVIEW) (void)duplicate(slots[loaded].id,loaded);
            report_index_progress(&slots[loaded], 100);
            loaded++;
            library_size = loaded;
        }
    }
    free(seen);
    seen=NULL;
    for (int i=0;i<count;i++) free(paths[i].path);
    library_size = loaded;
    loaded_count = loaded;
    if (loaded) lookup=reader_large_malloc(2*(size_t)loaded*sizeof(*lookup));
    if (lookup) {
        for (int i=0;i<loaded;i++) {
            lookup[2*i]=(id_row_t){slots[i].id,i};
            lookup[2*i+1]=(id_row_t){slots[i].legacy_id,i};
        }
        qsort(lookup,2*loaded,sizeof(*lookup),compare_lookup);
        lookup_size=2*loaded;
    }
    extraction_error = 0;
    shelf_reload();
    complete_scan = cache_enabled && loaded == count;
    if (complete_scan) reader_index_cleanup(slots, loaded);
    reader_large_free(paths);
    return loaded;
}

int reader_library_load_external_books(void) { return reader_library_load_directory("assets/books/realbook"); }

int reader_library_configure_layout(int font_size, int font_family, int content_width,
                                    int content_height, int line_height,
                                    int indent_enabled, int bold_enabled) {
    reader_layout_t next = {font_size, font_family, content_width, content_height, line_height,
                            indent_enabled ? 1 : 0, bold_enabled ? 1 : 0, 0};
    if (memcmp(&layout, &next, sizeof(layout)) == 0) return 0;
    storage_io_lock(STORAGE_IO_BACKGROUND);
    layout = next;
    invalidate_page_cache();
    storage_io_unlock();
    for (int i = 0; i < loaded_count; i++) {
        if (slots[i].page_count && index_book(&slots[i]) != 0) return -1;
    }
    return 1;
}

int reader_library_ensure_book_layout(int book_index) {
    extraction_error = 0;
    if (book_index < 0 || book_index >= loaded_count) return -1;
    if (slots[book_index].layout_valid) {
        if (!slots[book_index].layout_complete &&
            reader_index_load(&slots[book_index], &layout, NULL, 0)) return 1;
        return 0;
    }
    if (!slots[book_index].content_path[0]) {
        char path[READER_BOOK_PATH_MAX];
        strcpy(path, slots[book_index].path);
        if (load_slot_initial(book_index, path) != 0) {
            (void)load_slot_mode(book_index, path, LOAD_METADATA);
            return -1;
        }
        if (!slots[book_index].layout_complete)
            (void)reader_index_load(&slots[book_index], &layout, NULL, 0);
        return 1;
    }
    printf("reader_library: updating layout for %s\n", slots[book_index].path);
    fflush(stdout);
    if (!reader_index_load(&slots[book_index], &layout, NULL, 0) &&
        index_book_initial(&slots[book_index]) != 0) return -1;
    return 1;
}

int reader_library_book_layout_complete(int book_index) {
    return book_index >= 0 && book_index < loaded_count
               ? slots[book_index].layout_complete : 1;
}

static void fix_slot_info_pointers(reader_book_slot_t *slot) {
    slot->info.title = slot->title;
    slot->info.author = slot->author;
    slot->info.size_label = slot->size_label;
    slot->info.file_type = slot->file_type;
    slot->info.chapter_title = slot->chapter_count ? slot->chapters[0].title : slot->title;
}

int reader_library_build_book_layout_background(int book_index) {
    reader_book_slot_t *result;
    reader_layout_t result_layout;
    uint32_t result_id;
    /* Copy only while the foreground cannot release or move the slot. */
    storage_io_lock(STORAGE_IO_BACKGROUND);
    if (book_index < 0 || book_index >= loaded_count ||
        !slots[book_index].layout_valid || slots[book_index].layout_complete ||
        atomic_load_explicit(&background_result_ready, memory_order_acquire)) {
        storage_io_unlock();
        return 0;
    }
    result = reader_large_malloc(sizeof(*result));
    if (result == NULL) {
        storage_io_unlock();
        return -1;
    }
    *result = slots[book_index];
    result->page_offsets = NULL;
    result->chapters = NULL;
    result->page_capacity = result->chapter_capacity = 0;
    result_layout = layout;
    result_id = slots[book_index].id;
    storage_io_unlock();
    atomic_store_explicit(&background_progress, 0, memory_order_relaxed);
    if (index_book_with_layout(result, &result_layout, 0, 0) != 0) {
        free_index(result);
        reader_large_free(result);
        return -1;
    }
    background_result_layout = result_layout;
    background_result_book_id = result_id;
    background_result_book_index = book_index;
    background_result = result;
    atomic_store_explicit(&background_result_ready, 1, memory_order_release);
    return 1;
}

int reader_library_background_progress(void) {
    return atomic_load_explicit(&background_progress, memory_order_relaxed);
}

int reader_library_commit_background_layout(int *book_index) {
    reader_book_slot_t *result;
    int index;
    if (!atomic_load_explicit(&background_result_ready, memory_order_acquire)) return 0;
    result = background_result;
    index = background_result_book_index;
    atomic_store_explicit(&background_result_ready, 0, memory_order_release);
    background_result = NULL;
    background_result_book_index = -1;
    if (result == NULL || index < 0 || index >= loaded_count ||
        slots[index].id != background_result_book_id ||
        memcmp(&layout, &background_result_layout, sizeof(layout)) != 0) {
        if (result) free_index(result);
        reader_large_free(result);
        return -1;
    }
    storage_io_lock(STORAGE_IO_BACKGROUND);
    free_index(&slots[index]);
    slots[index] = *result;
    fix_slot_info_pointers(&slots[index]);
    invalidate_page_cache();
    storage_io_unlock();
    reader_large_free(result);
    if (book_index != NULL) *book_index = index;
    return 1;
}

int reader_library_configure_layout_for_book(int font_size, int font_family, int content_width,
                                             int content_height, int line_height,
                                             int indent_enabled, int bold_enabled, int paragraph_gap,
                                             int book_index) {
    reader_layout_t next = {font_size, font_family, content_width, content_height, line_height,
                            indent_enabled ? 1 : 0, bold_enabled ? 1 : 0, paragraph_gap};
    int changed = memcmp(&layout, &next, sizeof(layout)) != 0;
    if (changed) {
        storage_io_lock(STORAGE_IO_BACKGROUND);
        layout = next;
        invalidate_page_cache();
        for (int i = 0; i < loaded_count; i++) {
            slots[i].layout_valid = 0;
            slots[i].layout_complete = 0;
        }
        storage_io_unlock();
    }
    if (reader_library_ensure_book_layout(book_index) < 0) return -1;
    return changed ? 1 : 0;
}

int reader_library_is_truncated(int book_index) {
    return book_index >= 0 && book_index < loaded_count ? slots[book_index].truncated : 0;
}

static void invalidate_page_cache(void) {
    memset(page_cache, 0, sizeof(page_cache));
    page_cache_clock = 0;
}

static reader_page_cache_entry_t *load_page_cache_entry(int book_index,
                                                        int page_index) {
    reader_book_slot_t *slot;
    reader_page_cache_entry_t *entry;
    int replacement = 0;
    long length;
    size_t read;
    if (book_index < 0 || book_index >= loaded_count) return NULL;
    slot = &slots[book_index];
    if (!slot->layout_valid || page_index < 0 || page_index >= slot->page_count) return NULL;
    for (int i = 0; i < READER_PAGE_CACHE_SIZE; i++) {
        if (page_cache[i].book_id == slot->id &&
            page_cache[i].page_index == page_index) {
            page_cache[i].used_at = ++page_cache_clock;
            return &page_cache[i];
        }
        if (page_cache[i].book_id == 0 ||
            page_cache[i].used_at < page_cache[replacement].used_at) {
            replacement = i;
        }
    }
    if (page_text_stream == NULL || page_text_stream_book_id != slot->id) {
        if (page_text_stream != NULL) fclose(page_text_stream);
        page_text_stream = fopen(slot_source(slot), "rb");
        page_text_stream_book_id = page_text_stream != NULL ? slot->id : 0;
    }
    length = slot->page_offsets[page_index + 1] - slot->page_offsets[page_index];
    if (length <= 0 || length >= READER_PAGE_TEXT_MAX ||
        page_text_stream == NULL ||
        fseek(page_text_stream, slot->page_offsets[page_index], SEEK_SET) != 0) {
        if (page_text_stream != NULL) fclose(page_text_stream);
        page_text_stream = NULL;
        page_text_stream_book_id = 0;
        return NULL;
    }
    entry = &page_cache[replacement];
    read = fread(entry->text, 1, (size_t)length, page_text_stream);
    while (read > 0 && entry->text[read - 1] == '\f') read--;
    entry->text[read] = '\0';
    entry->book_id = slot->id;
    entry->page_index = page_index;
    entry->used_at = ++page_cache_clock;
    return entry;
}

static const char *page_content(int book_index,int page_index,int raw) {
    reader_page_cache_entry_t *entry;
    storage_io_lock(STORAGE_IO_FOREGROUND);
    entry = load_page_cache_entry(book_index, page_index);
    if (entry == NULL) {
        page_text[0] = '\0';
    } else {
        if (!raw && reader_path_has_epub_extension(slots[book_index].path)) {
            size_t visible=0;
            for (size_t i=0;entry->text[i];i++)
                if (!epub_heading_depth((unsigned char)entry->text[i])) page_text[visible++]=entry->text[i];
            page_text[visible]=0;
        } else snprintf(page_text,sizeof(page_text),"%s",entry->text);
        /*
         * Cache the next already-indexed page while this foreground request
         * owns the SD bus. Otherwise the background full-book paginator can
         * win the bus immediately after the current page is rendered and make
         * an ordinary turn within the first 16 ready pages appear unresponsive.
         */
        (void)load_page_cache_entry(book_index, page_index + 1);
    }
    storage_io_unlock();
    return page_text;
}

const char *reader_library_page_text(int book,int page) { return page_content(book,page,0); }
const char *reader_library_raw_page(int book,int page) { return page_content(book,page,1); }

void reader_library_prefetch_adjacent_pages(int book_index, int page_index) {
    const int adjacent[] = {page_index - 1, page_index + 1};
    for (int i = 0; i < 2; i++) {
        storage_io_lock(STORAGE_IO_BACKGROUND);
        (void)load_page_cache_entry(book_index, adjacent[i]);
        storage_io_unlock();
    }
}

const char *reader_library_chapter_title(int book_index, int chapter_index) {
    return book_index >= 0 && book_index < loaded_count &&
           chapter_index >= 0 && chapter_index < slots[book_index].chapter_count
               ? slots[book_index].chapters[chapter_index].title : "";
}

int reader_library_chapter_page(int book_index, int chapter_index) {
    return book_index >= 0 && book_index < loaded_count &&
           chapter_index >= 0 && chapter_index < slots[book_index].chapter_count
               ? slots[book_index].chapters[chapter_index].page : 0;
}

int reader_library_chapter_count(int book_index) {
    return book_index >= 0 && book_index < loaded_count ? slots[book_index].chapter_count : 0;
}

const char *reader_library_text_path(int book) {
    return book >= 0 && book < loaded_count ? slot_source(&slots[book]) : NULL;
}

uint32_t reader_library_text_length(int book) {
    int pages = reader_library_page_count(book);
    return pages ? slots[book].page_offsets[pages] : 0;
}

int reader_library_cleanup(void) {
    return complete_scan ? reader_index_cleanup(slots,loaded_count) : -1;
}

/* Keep the previous entry alive until its replacement is usable. Release each
 * completed layout before moving on so memory does not scale with total pages. */
int reader_library_rebuild(int book) {
    if (!cache_enabled || book < -1 || book >= library_size) return -1;
    storage_io_lock(STORAGE_IO_FOREGROUND);
    int rc = 0;
    if (page_text_stream) {
        fclose(page_text_stream);
        page_text_stream = NULL;
        page_text_stream_book_id = 0;
    }
    invalidate_page_cache();
    rebuilding=1;
    for (int i = book < 0 ? 0 : book; i < (book < 0 ? library_size : book+1); i++) {
        if (reader_library_cancelled() || reader_index_discard(&slots[i])) { rc=-1; break; }
        reader_book_slot_t previous=slots[i];
        memset(&slots[i],0,sizeof(slots[i]));
        storage_io_unlock();
        rc=load_known(i,previous.path,LOAD_FULL,previous.fingerprint);
        storage_io_lock(STORAGE_IO_BACKGROUND);
        if (rc) {
            clear_slot(&slots[i]);
            slots[i]=previous;
            fix_slot_info_pointers(&slots[i]);
            break;
        }
        clear_slot(&previous);
        if (i>=APP_BOOK_COUNT || slots[i].page_count>2048 || slots[i].chapter_count>128)
            free_index(&slots[i]);
    }
    rebuilding=0;
    storage_io_unlock();
    return rc;
}
