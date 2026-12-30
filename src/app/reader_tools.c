#include "platform/storage_io.h"
#include "app/epub_reader.h"
#include "app/app_state.h"
#include "app/reader_library.h"
#include "app/reading_position.h"
#include "app/reading_stats.h"

static void select_word(app_state_t *app, int delta) {
    const char *source = reader_library_page_text(app->current_book, app->reader_page);
    search_select_word(app->search.keyword, source ? source : "", &app->word_start,
                       app->word_length, delta);
}

void app_tool_open(app_state_t *app, int tool) {
    app->tool = tool;
    app->reader_menu_open = app->tool_row = 0;
    app->word_start = 0;
    app->word_length = 2;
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
    if (app->page != APP_PAGE_READER || app->tool != TOOL_SCAN) return 0;
    if (!search_step(&app->search, app->current_book)) return 0;
    app->tool = TOOL_RESULTS;
    app->tool_row = 0;
    return 1;
}

void app_tool_button(app_state_t *a, app_button_t b) {
    int d = b == APP_BUTTON_UP ? -1 : b == APP_BUTTON_DOWN ? 1 :
            b == APP_BUTTON_UP_HOLD ? -10 : b == APP_BUTTON_DOWN_HOLD ? 10 : 0;
    book_search_t *s = &a->search;
    if (b == APP_BUTTON_BACK) {
        a->tool = (a->tool == TOOL_RESULTS || a->tool == TOOL_SCAN) ? TOOL_WORD : TOOL_NONE;
        a->tool_row = 0;
    } else if (a->tool == TOOL_WORD) {
        if (b == APP_BUTTON_POWER) a->word_length = a->word_length % 12 + 1;
        if (d || b == APP_BUTTON_POWER) select_word(a, d);
        if (b == APP_BUTTON_HOME && s->keyword[0] &&
            reader_library_book_layout_complete(a->current_book)) {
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
            a->tool = TOOL_NONE;
        }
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
