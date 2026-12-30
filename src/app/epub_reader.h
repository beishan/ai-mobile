#ifndef EPUB_READER_H
#define EPUB_READER_H

#include <stddef.h>
#include "app/reader_index.h"
enum { EPUB_MISSING_SECTION = -2, EPUB_INVALID_SECTION = -3 };
int epub_catalog(reader_book_slot_t *slot);

/* Cache-only, zero-width markers for h1 through h6. */
#define EPUB_HEADING_BASE 0x10
static inline int epub_heading_depth(unsigned cp) {
    return cp > EPUB_HEADING_BASE && cp <= EPUB_HEADING_BASE + 6 ?
           (int)cp - EPUB_HEADING_BASE : 0;
}

typedef struct {
    char title[160];
    char author[64];
    int sections;
} epub_metadata_t;

/* JPEG resources in manifest order, with a declared cover first.
 * Pass NULL for data to count entries without decompressing images. */
void epub_read_metadata(const char *path, epub_metadata_t *metadata);
int epub_images(const char *path, int index, unsigned char **data, size_t *length);
int epub_extract_text(const char *epub_path, const char *text_path,
                      epub_metadata_t *metadata);

#endif
