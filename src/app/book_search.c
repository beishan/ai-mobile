#include "app/book_search.h"
#include "app/reader_library.h"
#include "platform/storage_io.h"
#include <stdio.h>
#include <string.h>

void search_begin(book_search_t *s, const char *keyword) {
    char copy[65];
    snprintf(copy, sizeof(copy), "%.64s", keyword);
    *s = (book_search_t){0};
    strcpy(s->keyword, copy);
}

/* Re-read the trailing partial match at the next slice. Never retain an open
 * SD handle between UI events. Report only one match per page. */
int search_step(book_search_t *s, int book) {
    static char bytes[16384 + 64];
    const char *path = reader_library_text_path(book);
    size_t n = strlen(s->keyword);
    if (s->completed) return s->completed;
    if (!n || !path || !reader_library_book_layout_complete(book)) return s->completed = -1;
    storage_io_lock(STORAGE_IO_BACKGROUND);
    FILE *f = fopen(path, "rb");
    size_t size = 0;
    int ok = f && !fseek(f, s->next, SEEK_SET);
    if (ok) {
        size = fread(bytes, 1, sizeof(bytes), f);
        ok = !ferror(f);
    }
    if (f) fclose(f);
    storage_io_unlock();
    if (!ok) return s->completed = -1;
    for (size_t i = 0; i + n <= size; i++) {
        if (bytes[i] != s->keyword[0] || memcmp(bytes + i, s->keyword, n)) continue;
        int page = reader_library_locate(book, s->next + (uint32_t)i + 1, 0, -1);
        if (page < 0 || (s->count && s->pages[s->count-1] == page)) continue;
        if (s->count == SEARCH_LIMIT) {
            s->more = 1;
            s->next += (uint32_t)i;
            return s->completed = 1;
        }
        s->pages[s->count++] = page;
    }
    if (size < sizeof(bytes)) return s->completed = 1;
    s->next += (uint32_t)(size - n + 1);
    return 0;
}

static int next_char(const char *p, int i) {
    if (p[i]) {
        i++;
        while (((unsigned char)p[i] & 0xc0) == 0x80) i++;
    }
    return i;
}

void search_select_word(char word[65], const char *p, int *start, int length, int delta) {
    int end = (int)strlen(p);
    int i = *start >= 0 && *start < end ? *start : 0;
    while (delta > 0 && p[i]) {
        i = next_char(p, i);
        if (i == end) i = 0;
        delta--;
    }
    while (delta < 0 && end) {
        if (!i) i = end;
        do { i--; } while (i && ((unsigned char)p[i] & 0xc0) == 0x80);
        delta++;
    }
    *start = i;
    int j = i;
    while (length-- > 0 && p[j]) {
        int after = next_char(p, j);
        if (after - i > 64) break;
        j = after;
    }
    memcpy(word, p + i, (size_t)(j-i));
    word[j-i] = 0;
}
