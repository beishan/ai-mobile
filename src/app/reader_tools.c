#include <stdio.h>
#include "app/reader_library_path.h"
#include "app/notes.h"
#include <string.h>
#include "platform/storage_io.h"
#include "app/epub_reader.h"
#include "app/app_state.h"
#include "app/reader_library.h"
#include "app/reading_position.h"
#include "app/reading_stats.h"

static void select_excerpt(app_state_t *a, int delta) {
    const char *text = reader_library_page_text(a->current_book,a->reader_page);
    if (!text) { a->excerpt[0] = 0; return; }
    char word[65];
    search_select_word(word,text,&a->word_start,1,delta);
    char nearby[sizeof(a->excerpt)+4];
    size_t bytes=strlen(text+a->word_start);
    if (bytes>sizeof(nearby)-1) bytes=sizeof(nearby)-1;
    memcpy(nearby,text+a->word_start,bytes);
    for (int page=a->reader_page+1;bytes<sizeof(nearby)-1 && page<reader_library_page_count(a->current_book);page++) {
        const char *next=reader_library_page_text(a->current_book,page);
        if (!next || !*next) break;
        size_t more=strlen(next);
        if (more>sizeof(nearby)-1-bytes) more=sizeof(nearby)-1-bytes;
        memcpy(nearby+bytes,next,more);
        bytes+=more;
    }
    nearby[bytes]=0;
    const char *start=nearby,*end=start;
    for (int i=0; i<a->word_length && *end; i++) {
        const char *next = end+1;
        while (((unsigned char)*next & 0xc0)==0x80) next++;
        if ((size_t)(next-start) >= sizeof(a->excerpt)) break;
        end = next;
    }
    memcpy(a->excerpt,start,(size_t)(end-start));
    a->excerpt[end-start] = 0;
}

/* EPUB heading markers are stored in the text but hidden by the renderer. */
static uint32_t excerpt_anchor(const app_state_t *a,uint16_t *span) {
    int book = a->current_book;
    uint32_t offset = reader_library_anchor(book,a->reader_page);
    if (!offset) return 0;
    if (!reader_path_has_epub_extension(reader_library_book_path(book)))
        return offset + a->word_start;
    storage_io_lock(STORAGE_IO_FOREGROUND);
    FILE *f = fopen(reader_library_text_path(book),"rb");
    if (!f || fseek(f,(long)(offset-1),SEEK_SET)) offset = 0;
    for (int i=0;offset;) {
        int ch = fgetc(f);
        if (ch == EOF) { offset = 0; break; }
        if (!epub_heading_depth((unsigned char)ch) && i++ == a->word_start) break;
        offset++;
    }
    if (offset) {
        size_t left=strlen(a->excerpt)-1;
        unsigned bytes=1;
        while (left && bytes<UINT16_MAX) {
            int ch=fgetc(f);
            if (ch==EOF) break;
            if (ch!='\f' && !epub_heading_depth((unsigned char)ch)) left--;
            bytes++;
        }
        if (!left) *span=bytes;
    }
    if (f) fclose(f);
    storage_io_unlock();
    return offset;
}

static void copy_label(char *dest, size_t size, const char *text) {
    if (!text) return;
    size_t n = strlen(text);
    if (n >= size) {
        n = size-1;
        while (n && ((unsigned char)text[n]&0xc0)==0x80) n--;
    }
    memcpy(dest,text,n);
    dest[n] = 0;
}

static int save_excerpt(const app_state_t *a) {
    const reader_book_t *book = reader_library_book(a->current_book);
    if (!book || !*a->excerpt) return -1;
    time_t now = time(NULL);
    note_t n = {.book=reader_library_book_id(a->current_book),
                .page=a->reader_page+1,.timestamp=now>1577836800 ? (uint32_t)now : 0};
    n.offset=excerpt_anchor(a,&n.source_bytes);
    copy_label(n.title,sizeof(n.title),book->title);
    if (a->reading.chapter>=0)
        copy_label(n.chapter,sizeof(n.chapter),reader_library_chapter_title(a->current_book,a->reading.chapter));
    strcpy(n.excerpt,a->excerpt);
    return notes_add(&n);
}

static void select_word(app_state_t *app, int delta) {
    const char *source = reader_library_page_text(app->current_book, app->reader_page);
    search_select_word(app->search.keyword, source ? source : "", &app->word_start,
                       app->word_length, delta);
}

void app_tool_open(app_state_t *app, int tool) {
    app->search_jump = 0;
    app->tool = tool;
    app->reader_menu_open = app->tool_row = 0;
    app->search_history_row = app->search_progress = 0;
    app->word_start = 0;
    app->word_length = 2;
    app->note_status = 0;
    if (tool == TOOL_EXCERPT) {
        app->word_length = 20;
        select_excerpt(app,0);
    }
    if (tool == TOOL_IMAGES) {
        storage_io_lock(STORAGE_IO_FOREGROUND);
        app->image_count = epub_images(reader_library_book_path(app->current_book), 0, NULL, NULL);
        storage_io_unlock();
    }
    if (tool == TOOL_WORD) select_word(app, 0);
}

int app_tool_poll(app_state_t *app) {
    int reading = app->page == APP_PAGE_READER && !app->reader_menu_open &&
        !app->tool && !app->jump_open && !app->bookmark_list_open && !app->reader_resume_pending;
    reading_stats_tick(time(NULL), reading, 0, 0);
    reading_stats_select(app->reading.id);
    if (app->page != APP_PAGE_READER || app->tool != TOOL_SCAN) return 0;
    if (!search_step(&app->search, app->current_book)) {
        uint32_t size = reader_library_text_length(app->current_book);
        int percent = size ? (int)((uint64_t)app->search.next*100/size) : 0;
        if (percent < app->search_progress + 20) return 0;
        app->search_progress = percent;
        return 1;
    }
    app->tool = TOOL_RESULTS;
    app->tool_row = 0;
    return 1;
}

void app_tool_button(app_state_t *a, app_button_t b) {
    int d = b == APP_BUTTON_UP ? -1 : b == APP_BUTTON_DOWN ? 1 :
            b == APP_BUTTON_UP_HOLD ? -10 : b == APP_BUTTON_DOWN_HOLD ? 10 : 0;
    book_search_t *s = &a->search;
    if (b == APP_BUTTON_BACK) {
        if (a->tool == TOOL_SCAN) search_cancel();
        a->tool = (a->tool == TOOL_RESULTS || a->tool == TOOL_SCAN) ? TOOL_WORD : TOOL_NONE;
        a->tool_row = 0;
    } else if (a->tool == TOOL_WORD) {
        if (b == APP_BUTTON_UP_HOLD && *search_history(0)) {
            if (!*search_history(a->search_history_row)) a->search_history_row = 0;
            strcpy(s->keyword,search_history(a->search_history_row++));
            return;
        }
        if (b == APP_BUTTON_POWER) a->word_length = a->word_length % 12 + 1;
        if (d || b == APP_BUTTON_POWER) select_word(a, d);
        if (b == APP_BUTTON_HOME && s->keyword[0] &&
            reader_library_book_layout_complete(a->current_book)) {
            a->search_progress = 0;
            search_begin(s, s->keyword);
            a->tool = TOOL_SCAN;
        }
    } else if (a->tool == TOOL_RESULTS) {
        int count = s->count + s->more;
        if (count && d) a->tool_row = (a->tool_row + d % count + count) % count;
        if (count && b == APP_BUTTON_HOME && a->tool_row == s->count) {
            s->completed = s->count = s->more = 0;
            a->tool = TOOL_SCAN;
        } else if (count && b == APP_BUTTON_HOME) {
            a->return_position = (reading_mark_t){a->reader_page, a->reading.offset};
            a->return_valid = 1;
            reading_move(a, s->pages[a->tool_row]);
            a->search_jump = 1;
            a->tool = TOOL_NONE;
        }
    } else if (a->tool == TOOL_STATS) {
        if (d) a->tool_row = (a->tool_row + d % 4 + 4) % 4;
        if (b == APP_BUTTON_HOME) a->goal_index = (a->goal_index + 1) % 4;
    } else if (a->tool == TOOL_EXCERPT) {
        if (b == APP_BUTTON_POWER) a->tool_row ^= 1;
        if (d) {
            a->note_status = 0;
            if (a->tool_row) {
                a->word_length += d;
                if (a->word_length < 1) a->word_length = 1;
                if (a->word_length > 64) a->word_length = 64;
            }
            select_excerpt(a,a->tool_row ? 0 : d);
        }
        if (b == APP_BUTTON_HOME && a->note_status != 1)
            a->note_status = save_excerpt(a) ? -1 : 1;
    } else if (a->tool == TOOL_NOTES) {
        note_t n;
        int count = notes_get(reader_library_book_id(a->current_book),a->tool_row,&n);
        a->note_status = 0;
        if (count>0 && d) a->tool_row = (a->tool_row + d%count + count)%count;
        if (count>0 && n.book && b==APP_BUTTON_HOME) {
            int page = reader_library_locate(a->current_book,n.offset,(int)n.page-1,-1);
            if (page<0) { a->note_status = -1; return; }
            a->return_position = (reading_mark_t){a->reader_page,a->reading.offset};
            a->return_valid = 1;
            reading_move(a,page);
            a->tool = TOOL_NONE;
        }
    } else if (a->tool == TOOL_EXPORT) {
        if (b==APP_BUTTON_HOME)
            a->note_status = notes_export(reader_library_book_id(a->current_book)) ? -1 : 1;
    } else if (a->tool == TOOL_STYLE) {
        if (d) a->tool_row = (a->tool_row + d % 4 + 4) % 4;
        if (b == APP_BUTTON_HOME) {
            int *options[] = {&a->paragraph_gap, &a->hide_header, &a->hide_footer, &a->progress_bar};
            *options[a->tool_row] ^= 1;
            if (!a->tool_row) a->reader_layout_apply_requested = 1;
        }
    } else if (a->tool == TOOL_IMAGES) {
        if (a->tool_row + d >= 0 && a->tool_row + d < a->image_count) a->tool_row += d;
    }
}
