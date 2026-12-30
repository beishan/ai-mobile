#include "app/text_codec.h"
#include "app/notes.h"
#include "app/reading_stats.h"
#include "app/reading_position.h"
#include "app/shelf.h"
#include "app/reader_library.h"
#include "platform/file_commit.h"
#include "platform/storage_io.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

static const char *history_dir;

void reading_history_init(const char *directory) {
    history_dir = directory;
    shelf_init(directory);
    reading_stats_init(directory);
    notes_init(directory);
    codec_init(directory);
    search_history_init(directory);
}

int reading_encode(const reading_record_t *r, char *buffer, size_t size) {
    if (r->mark_count < 0 || r->mark_count > APP_BOOKMARK_LIMIT) return -1;
    int n = snprintf(buffer, size, "reading=%08" PRIx32 ",%d,%" PRIu32 ",%d,%d\n",
                     r->id, r->page, r->offset, r->chapter, r->mark_count);
    if (n < 0 || (size_t)n >= size) return -1;
    for (int i = 0; i < r->mark_count; i++) {
        int extra = snprintf(buffer + n, size - n, "mark=%d,%" PRIu32 "\n",
                             r->marks[i].page, r->marks[i].offset);
        if (extra < 0 || (size_t)extra >= size - n) return -1;
        n += extra;
    }
    return 0;
}

int reading_decode(reading_record_t *r, const char *buffer) {
    int consumed = 0;
    *r = (reading_record_t){0};
    if (sscanf(buffer, "reading=%" SCNx32 ",%d,%" SCNu32 ",%d,%d\n%n",
               &r->id, &r->page, &r->offset, &r->chapter, &r->mark_count, &consumed) != 5 ||
        r->page < 0 || r->mark_count < 0 || r->mark_count > APP_BOOKMARK_LIMIT) return -1;
    for (int i = 0; i < r->mark_count; i++) {
        int extra = 0;
        if (sscanf(buffer + consumed, "mark=%d,%" SCNu32 "\n%n",
                   &r->marks[i].page, &r->marks[i].offset, &extra) != 2 ||
            r->marks[i].page < 0) return -1;
        consumed += extra;
    }
    return buffer[consumed] ? -1 : 0;
}

/* The active record lives in the main snapshot. Archive it on book changes. */
static int history_copy(reading_record_t *record, uint32_t id, int save, const char *suffix) {
    char path[256], buffer[384];
    int result = -1;
    if (!history_dir || !id ||
        snprintf(path, sizeof(path), "%s/reading-%08" PRIx32 "%s", history_dir, id, suffix)
            >= (int)sizeof(path)) return -1;
    storage_io_lock(STORAGE_IO_FOREGROUND);
    if (save) {
        file_commit_t tx;
        (void)mkdir(history_dir, 0777);
        if (!reading_encode(record, buffer, sizeof(buffer)) && !file_commit_begin(&tx, path)) {
            if (fputs(buffer, tx.file) < 0) file_commit_abort(&tx);
            else result = file_commit_finish(&tx);
        }
    } else {
        (void)file_commit_recover(path);
        FILE *file = fopen(path, "rb");
        if (file) {
            size_t n = fread(buffer, 1, sizeof(buffer) - 1, file);
            buffer[n] = 0;
            reading_record_t saved;
            if (feof(file) && !ferror(file) && !reading_decode(&saved, buffer) && saved.id == id) {
                *record = saved;
                result = 0;
            }
            fclose(file);
        }
    }
    storage_io_unlock();
    return result;
}

static int history_file(reading_record_t *record, uint32_t id, int save) {
    if (save) {
        if (history_copy(record, id, 1, ".dat")) return -1;
        (void)history_copy(record, id, 1, ".bak");
        return 0;
    }
    if (!history_copy(record, id, 0, ".dat")) return 0;
    if (history_copy(record, id, 0, ".bak")) return -1;
    (void)history_copy(record, id, 1, ".dat");
    return 0;
}

int reading_backup(const reading_record_t *r) {
    reading_record_t copy = *r;
    return history_dir && r->id ? history_file(&copy, r->id, 1) : 0;
}

void reading_import_legacy(uint32_t id, int page, int bookmark) {
    reading_record_t record = {.id = id, .page = page > 0 ? page : 0};
    if (!history_dir || !id || (page <= 0 && bookmark < 0)) return;
    if (!history_file(&record, id, 0)) return;
    if (bookmark >= 0) record.marks[record.mark_count++].page = bookmark;
    (void)history_file(&record, id, 1);
}

int reading_mark_page(const app_state_t *app, int index) {
    if (index < 0 || index >= app->reading.mark_count) return -1;
    reading_mark_t mark = app->reading.marks[index];
    return reader_library_locate(app->current_book, mark.offset, mark.page, -1);
}

static void mirror(app_state_t *app) {
    int book = app->current_book;
    if (book < 0 || book >= APP_BOOK_COUNT) return;
    int last = app->reading.mark_count - 1;
    app->book_current_pages[book] = app->reading.page;
    app->book_bookmark_pages[book] = last < 0 ? -1 : app->reading.marks[last].page;
}

void reading_move(app_state_t *app, int page) {
    int book = app->current_book;
    reading_record_t *r = &app->reading;
    r->id = reader_library_book_id(book);
    app->reader_page = r->page = page;
    app->reader_resume_pending = 0;
    r->offset = reader_library_anchor(book, page);
    r->chapter = -1;
    int hi = reader_library_chapter_count(book);
    while (r->chapter + 1 < hi) {
        int mid = r->chapter + (hi - r->chapter) / 2;
        if (reader_library_chapter_page(book, mid) <= page) r->chapter = mid;
        else hi = mid;
    }
    mirror(app);
}

void reading_resume(app_state_t *app) {
    reading_record_t *r = &app->reading;
    int book = app->current_book;
    for (int i = 0; i < r->mark_count; i++) {
        int page = reading_mark_page(app, i);
        if (page < 0) continue;
        r->marks[i].page = page;
        if (!r->marks[i].offset) r->marks[i].offset = reader_library_anchor(book, page);
    }
    int page = reader_library_locate(book, r->offset, r->page, r->chapter);
    if (page < 0) {
        app->reader_resume_pending = 1;
        app->reader_page = 0;
        mirror(app);
        return;
    }
    uint32_t anchor = r->offset;
    reading_move(app, page);
    if (anchor) r->offset = anchor;
}

int reading_select(app_state_t *app, int book) {
    if (reader_library_ensure_book_layout(book) < 0) return -1;
    uint32_t id = reader_library_book_id(book);
    if (app->reading.id != id) {
        if (history_dir && app->reading.id && history_file(&app->reading, app->reading.id, 1))
            return -1;
        if (app->current_book != book) reader_library_release_layout(app->current_book);
        app->reading = (reading_record_t){.id = id};
        int missing = history_file(&app->reading, id, 0);
        uint32_t old = reader_library_legacy_id(book);
        if (missing && old && old != id && !history_file(&app->reading, old, 0)) {
            app->reading.id = id;
            missing = 0;
            if (!reading_backup(&app->reading)) {
                char path[256];
                storage_io_lock(STORAGE_IO_FOREGROUND);
                snprintf(path, sizeof(path), "%s/reading-%08" PRIx32 ".dat", history_dir, old);
                remove(path);
                snprintf(path, sizeof(path), "%s/reading-%08" PRIx32 ".bak", history_dir, old);
                remove(path);
                storage_io_unlock();
            }
        }
        if (missing && book < APP_BOOK_COUNT) {
            app->reading.page = app->book_current_pages[book];
            int mark = app->book_bookmark_pages[book];
            if (mark >= 0) app->reading.marks[app->reading.mark_count++].page = mark;
        }
    }
    app->reader_pagination_failed = 0;
    app->current_book = book;
    if (book < APP_BOOK_COUNT) app->book_pages[book] = reader_library_page_count(book);
    reading_resume(app);
    return 0;
}

int reading_current_mark(const app_state_t *app) {
    for (int i = 0; i < app->reading.mark_count; i++)
        if (reading_mark_page(app, i) == app->reader_page) return i;
    return -1;
}

void reading_remove_mark(app_state_t *app, int index) {
    reading_record_t *r = &app->reading;
    if (index < 0 || index >= r->mark_count) return;
    r->mark_count--;
    memmove(&r->marks[index], &r->marks[index + 1], (r->mark_count - index) * sizeof(*r->marks));
    r->marks[r->mark_count] = (reading_mark_t){0};
    if (app->bookmark_selection >= r->mark_count && app->bookmark_selection > 0)
        app->bookmark_selection--;
    app->bookmark_added = 0;
    app->bookmark_full = 0;
    mirror(app);
}

void reading_toggle_mark(app_state_t *app) {
    int index = reading_current_mark(app);
    if (index >= 0) {
        reading_remove_mark(app, index);
        return;
    }
    reading_record_t *r = &app->reading;
    if (r->mark_count == APP_BOOKMARK_LIMIT) {
        app->bookmark_full = 1;
        return;
    }
    r->marks[r->mark_count++] = (reading_mark_t){app->reader_page,
        reader_library_anchor(app->current_book, app->reader_page)};
    app->bookmark_added = 1;
    mirror(app);
}

void reading_complete_simulator_work(app_state_t *app) {
    if (app->page != APP_PAGE_READER) return;
    app_apply_pending_reader_layout(app);
    int book = app->current_book;
    if (app->reader_pagination_failed) return;
    int result = reader_library_build_book_layout_background(book);
    if (result < 0) app->reader_pagination_failed = 1;
    if (result > 0 && reader_library_commit_background_layout(&book) > 0)
        app_finish_background_pagination(app, book);
}
