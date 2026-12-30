#include "platform/file_commit.h"
#include "app/book_search.h"
#include "app/reader_library.h"
#include "platform/storage_io.h"
#include <stdio.h>
#include <string.h>

/* The foreground reader has one scan. Keep the stream out of app_state_t,
 * which is copied to other tasks. Release it on every terminal path. */
static FILE *source;
static uint32_t source_id;
static size_t carry;
static char history[5][65];
static char history_path[320];

void search_history_init(const char *dir) {
    memset(history,0,sizeof(history));
    history_path[0] = 0;
    if (!dir || snprintf(history_path,sizeof(history_path),"%s/search.dat",dir) >= (int)sizeof(history_path)) {
        history_path[0] = 0;
        return;
    }
    storage_io_lock(STORAGE_IO_BACKGROUND);
    file_commit_recover(history_path);
    FILE *f = fopen(history_path,"rb");
    if (f) {
        if (fread(history,sizeof(history),1,f) != 1) memset(history,0,sizeof(history));
        fclose(f);
        for (int i=0; i<5; i++) history[i][64] = 0;
    }
    storage_io_unlock();
}

const char *search_history(int index) { return history[index % 5]; }

void search_cancel(void) {
    if (source) {
        storage_io_lock(STORAGE_IO_BACKGROUND);
        fclose(source);
        storage_io_unlock();
    }
    source = NULL;
    carry = 0;
}

void search_begin(book_search_t *s, const char *keyword) {
    search_cancel();
    char copy[65] = {0};
    snprintf(copy,sizeof(copy),"%.64s",keyword);
    *s = (book_search_t){0};
    strcpy(s->keyword,copy);
    if (!copy[0] || !strcmp(history[0],copy)) return;
    int i = 0;
    while (i<4 && strcmp(history[i],copy)) i++;
    memmove(history+1,history,(size_t)i*sizeof(*history));
    memcpy(history[0],copy,sizeof(copy));
    if (history_path[0]) {
        storage_io_lock(STORAGE_IO_BACKGROUND);
        file_commit_t tx;
        if (!file_commit_begin(&tx,history_path)) {
            if (fwrite(history,sizeof(history),1,tx.file)==1) file_commit_finish(&tx);
            else file_commit_abort(&tx);
        }
        storage_io_unlock();
    }
}

static int finish(book_search_t *s, int result) {
    search_cancel();
    s->completed = result;
    return result;
}

int search_step(book_search_t *s, int book) {
    static char bytes[16384+64];
    size_t n = strlen(s->keyword);
    if (s->completed) return s->completed;
    if (!n || !reader_library_book_layout_complete(book)) return finish(s,-1);
    storage_io_lock(STORAGE_IO_BACKGROUND);
    if (!source) {
        const char *path = reader_library_text_path(book);
        source = path ? fopen(path,"rb") : NULL;
        source_id = reader_library_book_id(book);
        if (source && fseek(source,s->next,SEEK_SET)) { fclose(source); source = NULL; }
    }
    int ok = source && source_id == reader_library_book_id(book);
    size_t size = ok ? carry + fread(bytes+carry,1,sizeof(bytes)-carry,source) : 0;
    ok = ok && !ferror(source);
    storage_io_unlock();
    if (!ok) return finish(s,-1);
    size_t limit = size >= n ? size-n+1 : 0;
    for (size_t i=0; i<limit; i++) {
        const char *hit = memchr(bytes+i,(unsigned char)s->keyword[0],limit-i);
        if (!hit) break;
        i = (size_t)(hit-bytes);
        if (memcmp(hit,s->keyword,n)) continue;
        int page = reader_library_locate(book,s->next+(uint32_t)i+1,0,-1);
        if (page < 0 || (s->count && s->pages[s->count-1]==page)) continue;
        if (s->count==SEARCH_LIMIT) {
            s->more = 1;
            s->next += (uint32_t)i;
            return finish(s,1);
        }
        s->pages[s->count++] = page;
    }
    s->next += (uint32_t)limit;
    if (size < sizeof(bytes)) return finish(s,1);
    carry = n-1;
    memmove(bytes,bytes+limit,carry);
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
