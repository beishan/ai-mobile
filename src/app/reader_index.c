#include <errno.h>
#include "app/reader_index.h"
#include "app/reader_library_path.h"
#include "font/font.h"
#include "platform/file_commit.h"
#include "platform/storage_io.h"

#include <dirent.h>
#include <inttypes.h>
#include <limits.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#define INDEX_ROOT "/sdcard/.ai_mobile/indexes"
#elif defined(READER_TEST_CACHE)
#define INDEX_ROOT "."
#else
#define INDEX_ROOT "out/indexes"
#endif

typedef struct {
    uint32_t version, id;
    uint64_t fingerprint;
    reader_layout_t layout;
    char family[64];
    uint32_t length, pages, chapters, complete;
    reader_checkpoint_t cursor;
    char title[READER_META_TEXT_MAX], author[64];
    uint32_t header_checksum, checksum;
} index_header_t;

static uint32_t digest(uint32_t h, const void *data, size_t n) {
    const unsigned char *p = data;
    while (n--) h = (h ^ *p++) * 16777619u;
    return h;
}

/* Read in bounded chunks, releasing the shared bus between requests. */
static uint64_t scan_fingerprint(const char *path) {
    unsigned char *buf = malloc(8192);
    if (!buf) return 0;
    uint32_t lo = 2166136261u, hi = reader_path_has_epub_extension(path) ? 1 : 2;
    storage_io_lock(STORAGE_IO_BACKGROUND);
    FILE *file = fopen(path, "rb");
    int ok = 0;
    if (file) {
        for (;;) {
            size_t n = fread(buf, 1, 8192, file);
            lo = digest(lo, buf, n);
            hi = (hi * 33u) + (lo >> 7) + (uint32_t)n;
            if (n < 8192) {
                ok = feof(file) && !ferror(file);
                break;
            }
            storage_io_unlock();
            storage_io_lock(STORAGE_IO_BACKGROUND);
        }
        fclose(file);
    }
    storage_io_unlock();
    free(buf);
    return ok ? ((uint64_t)hi << 32) | lo : 0;
}

typedef struct {
    int64_t size, modified;
    uint64_t fingerprint;
    uint32_t sample, checksum;
} identity_hint_t;

static void hint_path(char path[96], uint32_t key) {
    snprintf(path, 96, INDEX_ROOT "/book-%08" PRIx32 ".fid", key);
}

void reader_forget_fingerprint(const char *path, long length) {
    char name[96];
    hint_path(name, reader_path_identity(path, length));
    (void)file_commit_recover(name);
    (void)unlink(name);
}

/* Avoid rescanning an unchanged novel on every boot. Sample the beginning,
 * middle and end, and invalidate explicitly when the web server replaces it. */
uint64_t reader_file_fingerprint(const char *path, uint32_t key, int cache) {
    struct stat st;
    if (!cache || stat(path, &st) || st.st_size < 32768 || st.st_size > LONG_MAX)
        return scan_fingerprint(path);
    identity_hint_t hint = {0}, saved = {0};
    hint.size = st.st_size;
    hint.modified = st.st_mtime;
#ifdef __APPLE__
    hint.modified = hint.modified * 1000000000LL + st.st_mtimespec.tv_nsec;
#endif
    hint.sample = 2166136261u;
    char name[96];
    hint_path(name, key);
    storage_io_lock(STORAGE_IO_BACKGROUND);
    FILE *book = fopen(path, "rb");
    if (!book) {
        storage_io_unlock();
        return 0;
    }
    unsigned char sample[512];
    int valid = 1;
    for (int i = 0; i < 3; i++) {
        long offset = (long)((hint.size - sizeof(sample)) * (uint64_t)i / 2);
        if (fseek(book, offset, SEEK_SET) || fread(sample, 1, sizeof(sample), book) != sizeof(sample)) {
            valid = 0;
            break;
        }
        hint.sample = digest(hint.sample, sample, sizeof(sample));
    }
    fclose(book);
    (void)file_commit_recover(name);
    FILE *file = fopen(name, "rb");
    if (file) {
        if (fread(&saved, sizeof(saved), 1, file) != 1) saved.fingerprint = 0;
        fclose(file);
    }
    storage_io_unlock();
    if (!valid) return 0;
    if (saved.fingerprint && saved.sample == hint.sample && saved.modified == hint.modified &&
        saved.size == hint.size && saved.checksum == digest(0, &saved, offsetof(identity_hint_t, checksum)))
        return saved.fingerprint;
    hint.fingerprint = scan_fingerprint(path);
    if (!hint.fingerprint) return 0;
    hint.checksum = digest(0, &hint, offsetof(identity_hint_t, checksum));
    storage_io_lock(STORAGE_IO_BACKGROUND);
#ifdef ESP_PLATFORM
    (void)mkdir("/sdcard/.ai_mobile", 0777);
#elif defined(READER_SIM_CACHE)
    (void)mkdir("out", 0777);
#endif
    (void)mkdir(INDEX_ROOT, 0777);
    file_commit_t tx;
    if (!file_commit_begin(&tx, name)) {
        if (fwrite(&hint, sizeof(hint), 1, tx.file) == 1) (void)file_commit_finish(&tx);
        else file_commit_abort(&tx);
    }
    storage_io_unlock();
    return hint.fingerprint;
}

static void index_path(char path[96], uint32_t id) {
    snprintf(path, 96, INDEX_ROOT "/book-%08" PRIx32 ".idx", id);
}

/* A validated header lets EPUB opens reuse the extracted UTF-8 file even
 * when a layout change requires rebuilding only the page offsets. */
int reader_index_epub_info(reader_book_slot_t *s) {
    if (!s->cache_enabled) return 0;
    char path[96];
    index_path(path, s->id);
    storage_io_lock(STORAGE_IO_BACKGROUND);
    (void)file_commit_recover(path);
    FILE *file = fopen(path, "rb");
    index_header_t h;
    struct stat st;
    int ok = file && fread(&h, sizeof(h), 1, file) == 1 &&
             h.version == 7 && h.id == s->id && h.fingerprint == s->fingerprint &&
             h.header_checksum == digest(0, &h, offsetof(index_header_t, header_checksum)) &&
             !stat(slot_source(s), &st) && (uint64_t)st.st_size == h.length &&
             !h.title[sizeof(h.title)-1] && !h.author[sizeof(h.author)-1];
    if (file) fclose(file);
    if (ok) {
        memcpy(s->title, h.title, sizeof(s->title));
        memcpy(s->author, h.author, sizeof(s->author));
    }
    storage_io_unlock();
    return ok;
}

static uint32_t checksum(const index_header_t *h, const reader_book_slot_t *s) {
    uint32_t sum = digest(2166136261u, h, offsetof(index_header_t, checksum));
    sum = digest(sum, s->page_offsets, (h->pages + 1) * sizeof(uint32_t));
    return digest(sum, s->chapters, h->chapters * sizeof(chapter_t));
}

/* Called with storage ownership, only at page boundaries or after EOF. */
int reader_index_save(const reader_book_slot_t *s, const reader_layout_t *layout,
                      const reader_checkpoint_t *resume) {
    if (!s->cache_enabled) return 0;
    struct stat st;
    if (stat(slot_source(s), &st)) return -1;
    index_header_t h = {0};
    h.version = 7;
    h.id = s->id;
    h.fingerprint = s->fingerprint;
    h.layout = *layout;
    snprintf(h.family, sizeof(h.family), "%s", font_manager_family_name(layout->font_family));
    h.length = (uint32_t)st.st_size;
    h.pages = s->page_count;
    h.chapters = s->chapter_count;
    h.complete = !resume;
    if (resume) h.cursor = *resume;
    memcpy(h.title, s->title, sizeof(h.title));
    memcpy(h.author, s->author, sizeof(h.author));
    h.header_checksum = digest(0, &h, offsetof(index_header_t, header_checksum));
    h.checksum = checksum(&h, s);
#ifdef ESP_PLATFORM
    (void)mkdir("/sdcard/.ai_mobile", 0777);
#endif
    (void)mkdir(INDEX_ROOT, 0777);
    char path[96];
    index_path(path, s->id);
    file_commit_t tx;
    if (file_commit_begin(&tx, path)) return -1;
    if (fwrite(&h, sizeof(h), 1, tx.file) != 1 ||
        fwrite(s->page_offsets, sizeof(uint32_t), h.pages + 1, tx.file) != h.pages + 1 ||
        (h.chapters && fwrite(s->chapters, sizeof(chapter_t), h.chapters, tx.file) != h.chapters)) {
        file_commit_abort(&tx);
        return -1;
    }
    return file_commit_finish(&tx);
}

static int load_index(reader_book_slot_t *s, const reader_layout_t *layout,
                      reader_checkpoint_t *resume, int preview) {
    struct stat text, index;
    char path[96];
    index_path(path, s->id);
    if (file_commit_recover(path) || stat(path, &index) || stat(slot_source(s), &text)) return 0;
    FILE *file = fopen(path, "rb");
    if (!file) return 0;
    index_header_t h;
    int ok = 0;
    reader_book_slot_t *temp = calloc(1, sizeof(*temp));
    if (!temp || fread(&h, sizeof(h), 1, file) != 1 ||
        h.version != 7 || h.id != s->id || h.fingerprint != s->fingerprint ||
        h.header_checksum != digest(0, &h, offsetof(index_header_t, header_checksum)) ||
        h.length != (uint64_t)text.st_size || memcmp(&h.layout, layout, sizeof(*layout)) ||
        strncmp(h.family, font_manager_family_name(layout->font_family), sizeof(h.family)) ||
        h.complete > 1 || (!h.complete && !resume) || !h.pages || h.pages > h.length ||
        h.pages > INT_MAX - 2 || h.chapters > INT_MAX - 2 || (h.complete && !h.chapters) ||
        h.cursor.line_length < 0 || h.cursor.line_length >= READER_CHAPTER_TITLE_MAX ||
        h.cursor.line_page < 0 || (uint32_t)h.cursor.line_page > h.pages ||
        (preview && (h.pages > 2048 || h.chapters > 128)) ||
        sizeof(h) + (h.pages + 1ULL) * 4 + (uint64_t)h.chapters * sizeof(chapter_t) != (uint64_t)index.st_size ||
        reader_reserve_index(temp, (int)h.pages + 1, (int)h.chapters) ||
        fread(temp->page_offsets, sizeof(uint32_t), h.pages + 1, file) != h.pages + 1 ||
        (h.chapters && fread(temp->chapters, sizeof(chapter_t), h.chapters, file) != h.chapters) ||
        checksum(&h, temp) != h.checksum) goto done;
    if (temp->page_offsets[h.pages] > h.length ||
        (h.complete && temp->page_offsets[h.pages] != h.length)) goto done;
    for (uint32_t i = 0; i < h.pages; i++)
        if (temp->page_offsets[i] >= temp->page_offsets[i+1]) goto done;
    for (uint32_t i = 0; i < h.chapters; i++) {
        chapter_t *c = &temp->chapters[i];
        if (c->page < 0 || c->page >= (int)h.pages || c->title[sizeof(c->title)-1] ||
            (i && c->page < temp->chapters[i-1].page)) goto done;
    }
    free(s->page_offsets);
    free(s->chapters);
    s->page_offsets = temp->page_offsets;
    s->chapters = temp->chapters;
    s->page_capacity = temp->page_capacity;
    s->chapter_capacity = temp->chapter_capacity;
    s->page_count = (int)h.pages;
    s->chapter_count = (int)h.chapters;
    s->info.chapter_title = h.chapters ? s->chapters[0].title : s->title;
    s->layout_valid = 1;
    s->layout_complete = h.complete;
    s->truncated = !h.complete;
    s->from_index = h.complete ? 1 : 2;
    if (resume) *resume = h.cursor;
    ok = 1;
done:
    if (temp && !ok) {
        free(temp->page_offsets);
        free(temp->chapters);
    }
    free(temp);
    fclose(file);
    return ok;
}

int reader_index_load(reader_book_slot_t *s, const reader_layout_t *layout,
                      reader_checkpoint_t *resume, int preview) {
    if (!s->cache_enabled) return 0;
    storage_io_lock(STORAGE_IO_BACKGROUND);
    int result = load_index(s, layout, resume, preview);
    storage_io_unlock();
    return result;
}

int reader_index_discard(const reader_book_slot_t *slot) {
    char path[96];
    index_path(path,slot->id);
    if (file_commit_recover(path) || (unlink(path) && errno != ENOENT)) return -1;
    hint_path(path,slot->legacy_id);
    return file_commit_recover(path) || (unlink(path) && errno != ENOENT) ? -1 : 0;
}

static int compare_id(const void *a,const void *b) {
    uint32_t x=*(const uint32_t *)a,y=*(const uint32_t *)b;
    return (x>y)-(x<y);
}

int reader_index_cleanup(const reader_book_slot_t *slots, int count) {
    storage_io_lock(STORAGE_IO_BACKGROUND);
    uint32_t *ids=malloc(2*(size_t)(count?count:1)*sizeof(*ids));
    if (!ids) { storage_io_unlock(); return -1; }
    uint32_t *legacy=ids+count;
    for (int i=0;i<count;i++) { ids[i]=slots[i].id; legacy[i]=slots[i].legacy_id; }
    qsort(ids,count,sizeof(*ids),compare_id);
    qsort(legacy,count,sizeof(*ids),compare_id);
    DIR *dir = opendir(INDEX_ROOT);
    int rc = !dir && errno != ENOENT ? -1 : 0;
    if (dir) {
        struct dirent *entry;
        while ((entry = readdir(dir))) {
            uint32_t id;
            int n = 0;
            if (sscanf(entry->d_name, "book-%8" SCNx32 "%n", &id, &n) != 1 || n != 13)
                continue;
            int hint = !strcmp(entry->d_name + n, ".fid");
            if (!hint && strcmp(entry->d_name + n, ".idx")) continue;
            if (!bsearch(&id,hint?legacy:ids,count,sizeof(id),compare_id)) {
                char path[96];
                if (hint) hint_path(path, id);
                else index_path(path, id);
                if (unlink(path)) rc = -1;
            }
        }
        closedir(dir);
    }
#ifdef ESP_PLATFORM
    const char *root = "/sdcard/.ai_epub_cache";
#else
    const char *root = "out/.epub_cache";
#endif
    dir = opendir(root);
    if (dir) {
        struct dirent *entry;
        while ((entry = readdir(dir))) {
            const char *name = entry->d_name;
            if (strspn(name,"0123456789abcdefABCDEF") != 8 ||
                (strcmp(name+8,".txt") && strcmp(name+8,".txt.toc") &&
                 !(name[8]=='.' && name[9]=='u' && name[10]>='1' && name[10]<='4' && !name[11]))) continue;
            uint32_t id = (uint32_t)strtoul(name,NULL,16);
            if (!bsearch(&id,ids,count,sizeof(id),compare_id)) {
                char path[96];
                snprintf(path,sizeof(path),"%s/%.16s",root,name);
                if (unlink(path)) rc = -1;
            }
        }
        closedir(dir);
    } else if (errno != ENOENT) rc = -1;
    free(ids);
    storage_io_unlock();
    return rc;
}
