#ifndef EPUB_READER_H
#define EPUB_READER_H

#include <stddef.h>

/* Cache-only, zero-width markers for h1 through h6. */
#define EPUB_HEADING_BASE 0x10
static inline int epub_heading_depth(unsigned cp) {
    return cp > EPUB_HEADING_BASE && cp <= EPUB_HEADING_BASE + 6 ?
           (int)cp - EPUB_HEADING_BASE : 0;
}

typedef struct {
    char title[160];
    char author[64];
} epub_metadata_t;

/* JPEG resources in manifest order, with a declared cover first.
 * Pass NULL for data to count entries without decompressing images. */
int epub_images(const char *path, int index, unsigned char **data, size_t *length);
int epub_extract_text(const char *epub_path, const char *text_path,
                      epub_metadata_t *metadata);

#endif
