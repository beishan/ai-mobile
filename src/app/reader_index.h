#ifndef READER_INDEX_H
#define READER_INDEX_H
#include "app/reader_library.h"

#define READER_BOOK_PATH_MAX 512
#define READER_META_TEXT_MAX 160
#define READER_CHAPTER_TITLE_MAX 96

typedef struct {
    int page;
    char title[READER_CHAPTER_TITLE_MAX];
} chapter_t;

typedef struct {
    reader_book_t info;
    char *path;
    char content_path[96]; /* Derived cache, or "-" for the original TXT. */
    int64_t change_stamp, bytes;
    char title[READER_META_TEXT_MAX];
    char author[64];
    char size_label[24];
    char file_type[8];
    uint32_t *page_offsets;
    chapter_t *chapters;
    int page_capacity, chapter_capacity;
    uint32_t id, legacy_id;
    uint64_t fingerprint;
    int64_t modified;
    int cache_enabled;
    int from_index;
    int page_count;
    int chapter_count;
    int truncated;
    int loaded;
    int layout_valid;
    int layout_complete;
} reader_book_slot_t;

static inline const char *slot_source(const reader_book_slot_t *s) {
    return s->content_path[0]=='-' && !s->content_path[1] ? s->path : s->content_path;
}

typedef struct {
    int font_size;
    int font_family;
    int content_width;
    int content_height;
    int line_height;
    int indent_enabled;
    int bold_enabled, paragraph_gap;
} reader_layout_t;

/* State at a page boundary, including a possibly wrapped chapter heading. */
typedef struct {
    int line_page, line_length, width;
    char line[READER_CHAPTER_TITLE_MAX];
} reader_checkpoint_t;

int reader_reserve_index(reader_book_slot_t *slot, int offsets, int chapters);
int reader_index_epub_info(reader_book_slot_t *slot);
int reader_index_load(reader_book_slot_t *slot, const reader_layout_t *layout,
                      reader_checkpoint_t *resume, int preview);
int reader_index_save(const reader_book_slot_t *slot, const reader_layout_t *layout,
                      const reader_checkpoint_t *resume);
int reader_index_discard(const reader_book_slot_t *slot);
int reader_index_cleanup(const reader_book_slot_t *slots, int count);
uint64_t reader_file_fingerprint(const char *path, uint32_t key, int cache);
void reader_forget_fingerprint(const char *path, long length);

#endif
