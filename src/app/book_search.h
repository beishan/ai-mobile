#ifndef BOOK_SEARCH_H
#define BOOK_SEARCH_H
#include <stdint.h>
#define SEARCH_LIMIT 64
typedef struct {
    char keyword[65];
    uint32_t next;
    int pages[SEARCH_LIMIT];
    int count, more, completed;
} book_search_t;
void search_history_init(const char *dir);
const char *search_history(int index);
void search_cancel(void);
void search_begin(book_search_t *s, const char *keyword);
int search_step(book_search_t *s, int book);
void search_select_word(char word[65], const char *source, int *start, int length, int delta);
#endif
