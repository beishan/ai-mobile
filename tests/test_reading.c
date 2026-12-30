#define _DARWIN_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#include "platform/firmware_policy.h"
#include "ui/reader_image.h"
#include "app/reading_stats.h"
#include "platform/resume.h"
#include "app/notes.h"
#include "app/epub_reader.h"
#include "app/app_persistence.h"
#include "app/file_browser.h"
#include "app/shelf.h"
#include "app/reader_metrics.h"
#include "app/reader_index.h"
#include "platform/reading_refresh.h"
#include "platform/upload_stream.h"
#include "app/reader_library.h"
#include "app/reading_position.h"
#include "platform/file_commit.h"
#include "ui/pages.h"

#include <assert.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static font_t font;
static gfx_framebuffer_t frame;

static void write_text(const char *path, const char *text) {
    FILE *file = fopen(path, "wb");
    assert(file && fputs(text, file) >= 0);
    assert(fclose(file) == 0);
}

static void check_text(const char *path, const char *text) {
    char buffer[64] = {0};
    FILE *file = fopen(path, "rb");
    assert(file && fread(buffer, 1, sizeof(buffer), file) == strlen(text));
    assert(!strcmp(text, buffer));
    fclose(file);
}

static void test_recovery(void) {
    const char *path = "upload.txt";
    file_commit_t tx;
    write_text(path, "original");
    assert(!file_commit_begin(&tx, path));
    fputs("partial", tx.file);
    check_text(path, "original");
    file_commit_abort(&tx);
    check_text(path, "original");
    write_text("unrelated.ai-part", "keep");
    write_text(tx.staging, "partial");
    file_commit_recover_directory(".");
    check_text("unrelated.ai-part", "keep");
    check_text(path, "original");
    assert(access(tx.staging, F_OK) != 0);
    write_text(tx.staging, "replacement");
    assert(!rename(path, tx.backup));
    file_commit_recover_directory(".");
    check_text(path, "original");
    assert(access(tx.staging, F_OK) != 0);
    assert(!rename(path, tx.backup));
    write_text(path, "committed");
    file_commit_recover_directory(".");
    check_text(path, "committed");
    assert(access(tx.backup, F_OK) != 0);
    assert(!file_commit_begin(&tx, path));
    fputs("new", tx.file);
    assert(!file_commit_finish(&tx));
    check_text(path, "new");
    /* Simulate a lost staging file during publish. Rename must roll back. */
    assert(!file_commit_begin(&tx, path));
    fputs("other", tx.file);
    assert(!unlink(tx.staging));
    assert(file_commit_finish(&tx) != 0);
    check_text(path, "new");
    assert(!unlink(path));
}

static void menu(app_state_t *app, int item) {
    app_handle_button(app, APP_BUTTON_HOME);
    assert(app->reader_menu_open);
    for (int i = 0; i < item; i++) app_handle_button(app, APP_BUTTON_DOWN);
    app_handle_button(app, APP_BUTTON_HOME);
}

static void open_book(app_state_t *app, int index) {
    app->page = APP_PAGE_BOOKSHELF;
    app->bookshelf_selection = index;
    app_handle_button(app, APP_BUTTON_HOME);
    assert(app->page == APP_PAGE_READER && app->current_book == index);
}

static void test_large_library(void) {
    app_state_t app;
    app_persisted_state_t snapshot;
    for (int i = 0; i < 100; i++) {
        char path[32];
        snprintf(path, sizeof(path), "book-%03d.txt", i);
        write_text(path, "短篇\f结束");
    }
    FILE *file = fopen("novel.txt", "wb");
    assert(file);
    for (int i = 1; i <= 2500; i++) fprintf(file, "第%d章\n正文 %d\f", i, i);
    assert(!fclose(file));
    assert(reader_library_count_directory(".") == 101);
    assert(reader_library_load_directory(".") == 101);
    char idx[80], old[96], part[96];
    snprintf(idx, sizeof(idx), "book-%08x.idx", reader_library_book_id(0));
    snprintf(old, sizeof(old), "%s.ai-old", idx);
    snprintf(part, sizeof(part), "%s.ai-part", idx);
    assert(!rename(idx, old));
    write_text(part, "incomplete");
    assert(reader_library_load_directory(".") == 101);
    assert(!access(idx, F_OK) && reader_library_index_hit(0));
    assert(access(old, F_OK) != 0 && access(part, F_OK) != 0);
    app_init(&app);
    assert(reader_library_page_count(100) == 0);
    app.page = APP_PAGE_BOOKSHELF;
    app_handle_button(&app, APP_BUTTON_UP);
    assert(app.bookshelf_selection == 100);
    for (int i = 0; i <= 1; i++) {
        app.bookshelf_layout = i;
        ui_render_page(&frame, &app, &font);
    }
    open_book(&app, 100);
    assert(reader_library_page_count(100) == 16);
    reading_complete_simulator_work(&app);
    assert(reader_library_page_count(100) == 2500);
    assert(reader_library_chapter_count(100) == 2500);
    assert(reader_library_chapter_page(100, 2499) == 2499);
    assert(strstr(reader_library_page_text(100, 2499), "正文 2500"));
    reading_move(&app, 2050);
    menu(&app, 1);
    reading_move(&app, 2400);
    menu(&app, 1);
    assert(app.reading.mark_count == 2);
    assert(!app_persistence_save_app_file("state.cfg", &app));
    assert(!rename("state.cfg", "state.cfg.ai-old"));
    write_text("state.cfg.ai-part", "incomplete");
    write_text("aaa.txt", "插入新书");
    assert(reader_library_load_directory(".") == 102);
    app_init(&app);
    assert(!app_persistence_load_app_file("state.cfg", &app));
    assert(app.current_book == 101 && app.reader_resume_pending);
    open_book(&app, 101);
    app_persistence_capture(&app, &snapshot);
    assert(snapshot.reading.page == 2400 && snapshot.reading.mark_count == 2);
    reading_complete_simulator_work(&app);
    assert(app.reader_page == 2400 && !app.reader_resume_pending);
    menu(&app, 3);
    assert(app.bookmark_list_open);
    ui_render_page(&frame, &app, &font);
    app_handle_button(&app, APP_BUTTON_HOME);
    assert(app.reader_page == 2050);
    menu(&app, 3);
    app_handle_button(&app, APP_BUTTON_POWER);
    assert(app.reading.mark_count == 1 && reading_mark_page(&app, 0) == 2400);
    app_handle_button(&app, APP_BUTTON_BACK);
    open_book(&app, 45);
    assert(app.reading.mark_count == 0 && reader_library_page_count(101) == 0);
    open_book(&app, 101);
    reading_complete_simulator_work(&app);
    assert(app.reader_page == 2050 && app.reading.mark_count == 1);
    for (int i = 0; i < APP_BOOKMARK_LIMIT; i++) {
        reading_move(&app, i);
        menu(&app, 1);
    }
    assert(app.bookmark_full && app.reading.mark_count == APP_BOOKMARK_LIMIT);
    assert(reading_mark_page(&app, 0) == 2400);
    assert(!app_persistence_save_app_file("full.cfg", &app));
    assert(!app_persistence_load_file("full.cfg", &snapshot));
    assert(snapshot.reading.mark_count == APP_BOOKMARK_LIMIT);
    assert(snapshot.reading.marks[0].page == 2400);
    assert(snapshot.reading.marks[APP_BOOKMARK_LIMIT - 1].page == APP_BOOKMARK_LIMIT - 2);
}

static void test_old_snapshot_and_reflow(void) {
    app_state_t app;
    app_persisted_state_t snapshot;
    char text[APP_PERSISTENCE_TEXT_MAX];
    FILE *file = fopen("000.txt", "wb");
    assert(file);
    for (int i = 0; i < 3000; i++) fprintf(file, "第 %d 行文字\n", i);
    assert(!fclose(file));
    assert(reader_library_load_directory(".") == 103);
    app_init(&app);
    app_persistence_capture(&app, &snapshot);
    /* One book drops out of the nine slots when another title sorts ahead. */
    snapshot.current_book = 8;
    snapshot.book_current_pages[8] = 1;
    snapshot.book_bookmark_pages[8] = 1;
    write_text("001.txt", "new book");
    assert(reader_library_load_directory(".") == 104);
    assert(!app_persistence_apply(&app, &snapshot));
    assert(app.current_book == 9);
    open_book(&app, 9);
    assert(app.reader_page == 1 && reading_mark_page(&app, 0) == 1);
    app_init(&app);
    app_persistence_capture(&app, &snapshot);
    snapshot.book_current_pages[0] = 90;
    snapshot.book_bookmark_pages[0] = 70;
    assert(!app_persistence_encode(&snapshot, text, sizeof(text)));
    *strstr(text, "reading=") = 0;
    assert(app_persistence_decode(text, &snapshot) != 0);
    text[strlen("AIPERSIST ")] = '3';
    assert(!app_persistence_decode(text, &snapshot));
    assert(!app_persistence_apply(&app, &snapshot));
    open_book(&app, 0);
    assert(app.reader_resume_pending && app.reading.page == 90);
    reading_complete_simulator_work(&app);
    assert(app.reader_page == 90 && reading_mark_page(&app, 0) == 70);
    uint32_t anchor = app.reading.offset;
    uint32_t mark = app.reading.marks[0].offset;
    app.font_size_index = 4;
    app.line_spacing_index = 3;
    app.reader_layout_apply_requested = 1;
    reading_complete_simulator_work(&app);
    assert(app.reader_page != 90 && app.reading.offset == anchor);
    assert(reader_library_anchor(0, app.reader_page) <= anchor);
    assert(reader_library_anchor(0, app.reader_page + 1) > anchor);
    int page = reading_mark_page(&app, 0);
    assert(reader_library_anchor(0, page) <= mark && reader_library_anchor(0, page + 1) > mark);
    app_persistence_capture(&app, &snapshot);
    assert(reader_library_load_directory(".") == 104);
    app_init(&app);
    assert(!app_persistence_apply(&app, &snapshot));
    open_book(&app, 0);
    assert(!app.reader_resume_pending && reader_library_index_hit(0));
    reading_complete_simulator_work(&app);
    assert(app.reader_page == snapshot.reading.page && app.reading.offset == anchor);
    assert(reading_mark_page(&app, 0) == page);
    app.font_size_index = 1;
    app.reader_layout_apply_requested = 1;
    assert(app_apply_pending_reader_layout(&app));
    assert(reader_library_build_book_layout_background(0) == 1);
    open_book(&app, 55);
    int completed = -1;
    assert(reader_library_commit_background_layout(&completed) == 1);
    app_finish_background_pagination(&app, completed);
    assert(app.current_book == 55 && app.reading.id == reader_library_book_id(55));
}

static void test_navigation_and_cache(void) {
    app_state_t app;
    app_init(&app);
    FILE *file = fopen("zz-long.txt", "wb");
    assert(file);
    for (int i = 0; i < 200000; i++) {
        if (!(i % 10)) fprintf(file, "Chapter %d\n", i / 10 + 1);
        fprintf(file, "Page %d\f", i);
    }
    assert(!fclose(file));
    for (int i = 105; i < 5000; i++) {
        char path[48], body[80];
        snprintf(path, sizeof(path), "lib-%04d.txt", i);
        snprintf(body, sizeof(body), "Volume %04d\fend", i);
        write_text(path, body);
        if (i == 499) assert(reader_library_load_directory(".") == 500);
    }
    assert(reader_library_load_directory(".") == 5000);
    assert(file_browser_open(".") >= 5000);
    app_init(&app);
    app.page = APP_PAGE_FILE_BROWSER;
    int found = -1;
    for (int i = 0; i < file_browser_count(); i++)
        if (!strcmp(file_browser_entry(i)->name, "zz-long.txt")) found = i;
    assert(found > 32);
    app.file_browser_selection = found - 8;
    app_handle_button(&app, APP_BUTTON_DOWN_HOLD);
    assert(app.file_browser_selection == found);
    ui_render_page(&frame, &app, &font);
    app_handle_button(&app, APP_BUTTON_HOME);
    assert(app.page == APP_PAGE_READER && app.current_book == 4999);
    reading_complete_simulator_work(&app);
    assert(reader_library_book_count() == 5000);
    assert(reader_library_chapter_count(4999) == 20000 && reader_library_page_count(4999) == 200000);
    for (int turn=0;turn<10000;turn++) {
        reading_move(&app,turn);
        char expected[44];
        if (turn%10) snprintf(expected,sizeof(expected),"Page %d",turn);
        else snprintf(expected,sizeof(expected),"Chapter %d\nPage %d",turn/10+1,turn);
        assert(app.reader_page==turn && !strcmp(reader_library_page_text(4999,turn),expected));
    }
    puts("10000 sequential page reads passed");
    reading_move(&app, 40523);
    menu(&app, 0);
    assert(app.reader_catalog_selection == 4052);
    app_handle_button(&app, APP_BUTTON_DOWN_HOLD);
    assert(app.reader_catalog_selection == 4066);
    app_handle_button(&app, APP_BUTTON_HOME);
    assert(app.reader_page == 40660);
    menu(&app, 5);
    assert(app.reader_page == 40523);
    menu(&app, 4);
    ui_render_page(&frame, &app, &font);
    app_handle_button(&app, APP_BUTTON_UP_HOLD);
    assert(app.jump_digit == 10);
    for (int i = 0; i < 5; i++) app_handle_button(&app, APP_BUTTON_UP);
    app_handle_button(&app, APP_BUTTON_HOME);
    assert(app.reader_page == 99999);
    for (int mode = 1; mode <= 2; mode++) {
        menu(&app, 4);
        for (int i = 0; i < mode; i++) app_handle_button(&app, APP_BUTTON_POWER);
        app_handle_button(&app, APP_BUTTON_UP);
        app_handle_button(&app, APP_BUTTON_HOME);
        assert(app.reader_page == (mode == 1 ? 1 : 10));
    }
    menu(&app, 6);
    assert(app.manual_refresh && !app.reader_menu_open);
    assert(reading_refresh_limit(0) == 5 && reading_refresh_limit(1) == 12 &&
           reading_refresh_limit(2) == 24);
    app.reader_page_turn_mode = 1;
    app_handle_button(&app, APP_BUTTON_DOWN_HOLD);
    assert(app.reader_page == 15);
    app.reader_page_turn_mode = 2;
    app_handle_button(&app, APP_BUTTON_UP_HOLD);
    assert(app.reader_page == 15);
    reading_move(&app, 199996);
    menu(&app, 1);
    uint32_t id = app.reading.id;
    app_handle_button(&app, APP_BUTTON_BACK);
    assert(app.page == APP_PAGE_FILE_BROWSER && app.file_browser_selection == found);
    assert(reader_library_open_book_file(4999, "./missing.txt") < 0);
    assert(reader_library_book_count() == 5000 && reader_library_book_id(4999) == id);
    write_text("outside.txt", "x\fy\fz");
    int external = reader_library_open_book_file(4999, "./outside.txt");
    assert(external == 5000 && reader_library_book_count() == 5000);
    assert(!reading_select(&app, external));
    reading_move(&app, 2);
    assert(!reading_select(&app, 4999));
    assert(app.reader_page == 199996 && reader_library_index_hit(4999) == 1);
    assert(!unlink("outside.txt"));
    assert(!rename("zz-long.txt", "zz-moved.txt"));
    assert(reader_library_load_directory(".") == 5000);
    app_init(&app);
    assert(reader_library_book_id(4999) == id);
    open_book(&app, 4999);
    assert(reader_library_index_hit(4999) == 1 && app.reader_page == 199996);
    assert(reading_mark_page(&app, 0) == 199996);
    char path[80];
    snprintf(path, sizeof(path), "book-%08x.idx", id);
    write_text(path, "truncated");
    assert(reader_library_load_directory(".") == 5000);
    app_init(&app);
    open_book(&app, 4999);
    assert(app.reader_resume_pending && !reader_library_index_hit(4999));
    reading_complete_simulator_work(&app);
    assert(app.reader_page == 199996 && reader_library_chapter_count(4999) == 20000);

    /* Recreate the on-disk state immediately after saving a page boundary. */
    reader_metrics_t m = reader_metrics(&app);
    reader_layout_t layout = {m.size, app.reader_font_index, m.width, m.height, m.line_height,
                              app.reader_indent_enabled, app.reader_bold_enabled, 0};
    reader_book_slot_t partial = {.cache_enabled = 1, .id = id, .page_count = 2048,
                                  .chapter_count = 205};
    strcpy(partial.content_path, "./zz-moved.txt");
    partial.fingerprint = reader_file_fingerprint(partial.content_path, 0, 0);
    assert(!reader_reserve_index(&partial, 2049, 205));
    for (int i = 0; i <= 2048; i++)
        partial.page_offsets[i] = reader_library_anchor(4999, i) - 1;
    memset(partial.chapters, 0, sizeof(chapter_t) * 205);
    for (int i = 0; i < 205; i++) {
        partial.chapters[i].page = i * 10;
        snprintf(partial.chapters[i].title, READER_CHAPTER_TITLE_MAX, "Chapter %d", i + 1);
    }
    reader_checkpoint_t cursor = {2048, 0, 2 * m.size, {0}};
    assert(!reader_index_save(&partial, &layout, &cursor));
    free(partial.page_offsets);
    free(partial.chapters);
    assert(reader_library_load_directory(".") == 5000);
    app_init(&app);
    open_book(&app, 4999);
    reading_complete_simulator_work(&app);
    assert(reader_library_index_hit(4999) == 2);
    assert(reader_library_chapter_count(4999) == 20000 && reader_library_page_count(4999) == 200000);
    assert(strstr(reader_library_page_text(4999, 199999), "Page 199999"));
    assert(!unlink("zz-moved.txt"));
    assert(reader_library_load_directory(".") == 4999 && access(path, F_OK));
    assert(shelf_latest() != 4999);
    puts("5000 books, 200000 pages, 20000 chapters, index resume and navigation passed");
}

static void test_shelf_and_identity(void) {
    app_state_t app;
    app_init(&app);
    write_text("00-one.txt", "abc\fdef");
    assert(reader_library_load_directory(".") == 5000);
    int book = -1;
    for (int i = 0; i < 5000; i++)
        if (!strcmp(reader_library_book_path(i), "./00-one.txt")) book = i;
    assert(book >= 0);
    open_book(&app, book);
    uint32_t old_id = app.reading.id;
    app_handle_button(&app, APP_BUTTON_DOWN);
    menu(&app, 1);
    app_handle_button(&app, APP_BUTTON_BACK);
    assert(app.reader_page == 1 && shelf_percent(book) == 100);
    app_handle_button(&app, APP_BUTTON_POWER);
    assert(app.shelf_menu_open);
    app_handle_button(&app, APP_BUTTON_HOME);
    assert(shelf_favorite(book));
    app_handle_button(&app, APP_BUTTON_DOWN);
    app_handle_button(&app, APP_BUTTON_HOME);
    assert(shelf_book(0) == 4999);
    app_handle_button(&app, APP_BUTTON_DOWN);
    app_handle_button(&app, APP_BUTTON_HOME);
    assert(shelf_book(0) == book);
    app_handle_button(&app, APP_BUTTON_HOME);
    assert(shelf_count() == 1 && shelf_book(0) == book);
    ui_render_page(&frame, &app, &font);
    app_handle_button(&app, APP_BUTTON_DOWN);
    app_handle_button(&app, APP_BUTTON_HOME);
    assert(shelf_auto_resume());
    app_handle_button(&app, APP_BUTTON_BACK);
    app_handle_button(&app, APP_BUTTON_BACK);
    assert(app.page == APP_PAGE_HOME);
    ui_render_page(&frame, &app, &font);
    char path[100];
    snprintf(path, sizeof(path), "reading-%08x.dat", old_id);
    write_text(path, "broken");
    assert(reader_library_load_directory(".") == 5000);
    app_init(&app);
    assert(shelf_auto_resume() && shelf_favorite(book));
    app_handle_button(&app, APP_BUTTON_POWER);
    assert(app.page == APP_PAGE_READER && app.current_book == book);
    assert(app.reader_page == 1 && app.reading.mark_count == 1);
    app_persisted_state_t saved;
    app_persistence_capture(&app, &saved);
    saved.reading.id = reader_library_legacy_id(book);
    app_init(&app);
    assert(!app_persistence_apply(&app, &saved));
    assert(app.reading.id == old_id && app.reader_page == 1);
    app_persistence_capture(&app, &saved);
    write_text("00-one.txt", "xyz\fuvw");
    assert(reader_library_load_directory(".") == 5000);
    app_init(&app);
    assert(!app_persistence_apply(&app, &saved) && !app.reading.id);
    assert(reader_library_book_id(book) != old_id && !shelf_favorite(book));
    app_init(&app);
    open_book(&app, book);
    assert(app.reader_page == 0 && !app.reading.mark_count);
    for (int i = 80; i < 92; i++) open_book(&app, i);
    app.shelf_filter = SHELF_RECENT;
    shelf_rebuild(&app, 91);
    assert(shelf_count() == 10 && shelf_book(0) == 91 && shelf_book(9) == 82);
    app.shelf_filter = SHELF_EPUB;
    shelf_rebuild(&app, -1);
    assert(shelf_count() == 0);
    app.shelf_filter = SHELF_TXT;
    shelf_rebuild(&app, -1);
    assert(shelf_count() == 5000);
    for (int i=0;i<1000;i++) {
        assert(reader_library_ensure_book_layout(500)>=0 && reader_library_page_count(500)>0);
        assert(*reader_library_page_text(500,0));
        reader_library_release_layout(500);
        assert(!reader_library_page_count(500));
    }
    puts("1000 open/release cycles, identity, history recovery, favorites, sorting and recent books passed");
}

typedef struct { int calls, timeouts, disconnect, book; } test_stream_t;
static int64_t ticks;
static int64_t stream_time(void) { return ticks; }

static int receive_chunk(void *ctx, char *dst, int n) {
    test_stream_t *state = ctx;
    state->calls++;
    ticks++;
    if (state->timeouts-- > 0) return -2;
    if (state->disconnect == state->calls) return 0;
    /* Simulate a foreground turn while the upload is awaiting more bytes. */
    assert(*reader_library_page_text(state->book, state->calls % 2));
    if (n > 7) n = 7;
    memset(dst, 'x', (size_t)n);
    return n;
}

static void test_upload_while_reading(void) {
    int book = shelf_latest();
    assert(book >= 0 && reader_library_ensure_book_layout(book) >= 0);
    char buffer[16];
    for (int failure = 0; failure < 4; failure++) {
        file_commit_t tx;
        write_text("upload.txt", "original");
        assert(!file_commit_begin(&tx, "upload.txt"));
        test_stream_t state = {0, failure == 1 ? 3 : 2, failure == 2 ? 7 : 0, book};
        ticks = 0;
        upload_stream_t stream = {&state, receive_chunk, stream_time, failure == 3 ? 7 : 100, -2};
        int result = upload_copy(&stream, tx.file, buffer, sizeof(buffer), 50);
        if (failure) {
            assert(result < 0);
            if (failure == 1) assert(state.calls == 3);
            file_commit_abort(&tx);
            check_text("upload.txt", "original");
        } else {
            assert(result == 0 && !file_commit_finish(&tx));
            check_text("upload.txt", "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx");
        }
    }
    puts("Upload interleaving, retries, timeout and disconnect rollback passed");
}

static void test_stats_and_firmware(void) {
    struct tm start = {.tm_year=126, .tm_mon=2, .tm_mday=1, .tm_hour=23, .tm_min=59,
                       .tm_sec=57, .tm_isdst=-1};
    time_t t = mktime(&start);
    reading_stats_init(".");
    reading_stats_select(123);
    reading_stats_tick(t, 1, 1, 0);
    reading_stats_battery(t,3880,62);
    reading_stats_tick(t+9, 1, 1, 3);
    reading_stats_tick(t+119, 1, 0, 0);
    reading_stats_tick(t+135, 0, 0, 0);
    reading_stats_t s = reading_stats_get(t+135);
    assert(s.seconds == 129 && s.today == 126 && s.streak == 2 && s.pages == 3);
    reading_stats_init(".");
    s = reading_stats_get(t+135);
    assert(s.seconds == 129 && s.today == 126 && s.streak == 2 && s.pages == 3);
    assert(!reading_stats_get(t+86400*3).streak);
    assert(reading_stats_day(t+135,1).seconds==3 && reading_stats_day(t+135,1).mv==3880);
    assert(reading_stats_day(t+135,0).seconds==126 && reading_stats_day(t+135,0).percent==0);
    assert(reading_stats_book(123).seconds==129 && reading_stats_book(123).pages==3);
    assert(!firmware_power_allowed(0,80) && !firmware_power_allowed(1,29));
    assert(firmware_power_allowed(1,30) && firmware_power_allowed(1,100));
    assert(firmware_upgrade_allowed("1.3.0-ssd1677", "1.3.1-ssd1677"));
    assert(firmware_upgrade_allowed("1.9.0-hink", "1.10.0-hink"));
    assert(!firmware_upgrade_allowed("1.3.0-hink", "2.0.0-ssd1677"));
    assert(!firmware_upgrade_allowed("1.3.0-hink", "1.3.0-hink"));
    assert(!firmware_upgrade_allowed("1.3.0-hink", "1.2.9-hink"));
    assert(!firmware_upgrade_allowed("1.3.0-hink", "1..9-hink"));
    assert(!firmware_upgrade_allowed("1.3.0-hink", "1.4.0-hink-bad"));
    puts("Reading statistics, midnight rollover, persistence and firmware policy passed");
}

static void test_tools(void) {
    FILE *f = fopen("search.txt","wb");
    assert(f);
    for (int i = 0; i < 16446; i++) fputc('a', f);
    fputs("跨块匹配\f", f);
    for (int i = 0; i < 68; i++) fputs("文字 检索 检索\f", f);
    assert(!fclose(f));
    app_state_t app;
    app_init(&app);
    assert(!reader_library_load_book_file(0, "search.txt"));
    app.current_book = 0;
    app.page = APP_PAGE_READER;
    reading_move(&app, 0);
    reading_complete_simulator_work(&app);
    book_search_t s;
    search_begin(&s, "跨块匹配");
    assert(!search_step(&s, 0));
    assert(search_step(&s, 0) == 1 && s.count == 1 && s.pages[0] > 0);
    search_begin(&s, "找不到");
    while (!search_step(&s, 0)) {}
    assert(!s.count && s.completed == 1);
    int page = reader_library_page_count(0) - 68;
    reading_move(&app, page);
    menu(&app, 7);
    assert(app.tool == TOOL_WORD && !strcmp(app.search.keyword, "文字"));
    for (int i = 0; i < 3; ++i) app_handle_button(&app, APP_BUTTON_DOWN);
    assert(!strcmp(app.search.keyword,"检索"));
    app_handle_button(&app, APP_BUTTON_HOME);
    assert(app.tool == TOOL_SCAN);
    app_handle_button(&app, APP_BUTTON_BACK);
    assert(app.tool == TOOL_WORD);
    app_handle_button(&app, APP_BUTTON_HOME);
    while (app.tool == TOOL_SCAN) app_tool_poll(&app);
    assert(app.tool == TOOL_RESULTS && app.search.count == 64 && app.search.more);
    app_handle_button(&app,APP_BUTTON_HOME);
    assert(app.search_jump && app.reader_page==page);
    app_handle_button(&app,APP_BUTTON_DOWN_HOLD);
    assert(app.reader_page==page+1);
    app_handle_button(&app,APP_BUTTON_UP_HOLD);
    assert(app.reader_page==page);
    app_handle_button(&app,APP_BUTTON_POWER);
    assert(app.tool==TOOL_RESULTS && !app.search_jump);
    ui_render_page(&frame, &app, &font);
    app_handle_button(&app, APP_BUTTON_UP);
    app_handle_button(&app, APP_BUTTON_HOME);
    while (app.tool == TOOL_SCAN) app_tool_poll(&app);
    assert(app.search.count == 4 && !app.search.more);
    app_handle_button(&app, APP_BUTTON_HOME);
    assert(!app.tool && app.reader_page == page+64);
    menu(&app, 5);
    assert(app.reader_page == page);
    menu(&app, 8);
    assert(app.tool == TOOL_STATS);
    search_history_init(".");
    assert(!strcmp(search_history(0),"检索"));
    app_handle_button(&app,APP_BUTTON_HOME);
    assert(app.goal_index==1);
    for (int i=0;i<4;i++) {
        app_handle_button(&app,APP_BUTTON_DOWN);
        ui_render_page(&frame,&app,&font);
    }
    ui_render_page(&frame, &app, &font);
    app_handle_button(&app, APP_BUTTON_BACK);
    menu(&app, 9);
    for (int i=0; i<4; i++) {
        app_handle_button(&app, APP_BUTTON_HOME);
        app_handle_button(&app, APP_BUTTON_DOWN);
    }
    assert(app.paragraph_gap && app.hide_header && app.hide_footer && app.progress_bar);
    app_handle_button(&app, APP_BUTTON_BACK);
    reading_complete_simulator_work(&app);
    ui_render_page(&frame, &app, &font);
    assert(app.reader_page == page && !app.reader_resume_pending);
    app.page = APP_PAGE_SETTINGS;
    assert(app_idle_seconds(&app)==30);
    app.settings_selection = 4;
    app_handle_button(&app,APP_BUTTON_DOWN_HOLD);
    assert(app_idle_seconds(&app)==60);
    app_handle_button(&app, APP_BUTTON_POWER);
    app.settings_selection = 10;
    app_handle_button(&app, APP_BUTTON_POWER);
    reader_screensaver(&frame, &app);
    assert(!app_persistence_save_app_file("options.dat", &app));
    app_init(&app);
    assert(!app_persistence_load_app_file("options.dat", &app));
    assert(app.paragraph_gap && app.hide_header && app.hide_footer && app.progress_bar);
    assert(app.screensaver == 1 && app.deep_sleep == 1);
    assert(app.goal_index==1 && app.sleep_index==1);
    puts("Cross-block UTF-8 search, cancellation, result paging, jump and layout settings passed");
}

static void test_notes_and_storage(void) {
    app_state_t a;
    app_init(&a);
    FILE *f = fopen("00-notes.txt","wb");
    assert(f);
    for (int i=0;i<550;i++) fprintf(f,"%d 摘录文字 test line\n",i);
    assert(!fclose(f));
    assert(reader_library_load_directory(".")>0);
    int book=0;
    while (book<reader_library_shelf_count() && strcmp(reader_library_book_path(book),"./00-notes.txt")) book++;
    assert(book<reader_library_shelf_count());
    open_book(&a,book);
    reading_complete_simulator_work(&a);
    reading_move(&a,4);
    assert(app_idle_seconds(&a)>=120);
    menu(&a,11);
    app_handle_button(&a,APP_BUTTON_UP);
    int pos=a.word_start;
    app_handle_button(&a,APP_BUTTON_POWER);
    app_handle_button(&a,APP_BUTTON_DOWN_HOLD);
    assert(a.word_length==30 && a.word_start==pos);
    size_t remaining=strlen(reader_library_page_text(book,4)+pos);
    assert(strlen(a.excerpt)>remaining);
    assert(!strncmp(a.excerpt+remaining,reader_library_page_text(book,5),strlen(a.excerpt)-remaining));
    ui_render_page(&frame,&a,&font);
    app_handle_button(&a,APP_BUTTON_HOME);
    assert(a.note_status==1);
    uint32_t id=reader_library_book_id(book);
    note_t n;
    assert(notes_get(id,0,&n)==1 && n.offset==reader_library_anchor(book,4)+pos);
    assert(n.page==5 && !strcmp(n.excerpt,a.excerpt));
    unsigned char marked[8];
    notes_marks(id,reader_library_anchor(book,5),marked,64);
    assert(marked[0]&1);
    ui_render_page(&frame,&a,&font);
    assert(notes_edit(0,id+1,"wrong")<0 && !notes_edit(0,id,"我的笔记"));
    assert(notes_batch(0,&n,1)==1 && !strcmp(n.comment,"我的笔记"));
    app_handle_button(&a,APP_BUTTON_BACK);
    a.font_size_index = a.font_size_index==4 ? 0 : 4;
    a.reader_layout_apply_requested = 1;
    reading_complete_simulator_work(&a);
    reading_move(&a,0);
    menu(&a,12);
    ui_render_page(&frame,&a,&font);
    app_handle_button(&a,APP_BUTTON_HOME);
    assert(!a.tool && a.reader_page==reader_library_locate(book,n.offset,4,-1) && a.reader_page>0);
    menu(&a,13);
    app_handle_button(&a,APP_BUTTON_HOME);
    assert(a.note_status==1);
    char name[64], exported[1500]={0};
    for (int i=0;i<2;i++) {
        snprintf(name,sizeof(name),"notes-%08x.%s",id,i?"md":"txt");
        FILE *exported_file=fopen(name,"rb");
        assert(exported_file && fread(exported,1,sizeof(exported)-1,exported_file)>0 && !fclose(exported_file));
        assert(strstr(exported,"我的笔记") && strstr(exported,n.excerpt));
        if (i) assert(!strncmp(exported,"## ",3));
        assert(!unlink(name));
    }
    app_handle_button(&a,APP_BUTTON_BACK);
    menu(&a,1);
    app_handle_button(&a,APP_BUTTON_BACK);
    a.page=APP_PAGE_SETTINGS;
    a.settings_selection=5;
    app_handle_button(&a,APP_BUTTON_HOME);
    assert(a.page==APP_PAGE_ABOUT && a.storage_view);
    ui_render_page(&frame,&a,&font);
    write_text("book-00000000.idx","orphan");
    app_handle_button(&a,APP_BUTTON_DOWN);
    app_handle_button(&a,APP_BUTTON_HOME);
    assert(a.storage_status==1 && access("book-00000000.idx",F_OK));
    a.storage_book=book;
    app_handle_button(&a,APP_BUTTON_DOWN);
    app_handle_button(&a,APP_BUTTON_HOME);
    assert(a.storage_status==1 && reader_library_book_id(book)==id);
    reader_library_test_fail_growth();
    assert(reader_library_rebuild(book)<0 && reader_library_book_id(book)==id);
    assert(reader_library_page_count(book)>4 && *reader_library_page_text(book,4));
    reader_library_cancel();
    assert(reader_library_rebuild(-1)<0);
    reader_library_reset_cancel();
    assert(!reader_library_rebuild(-1));
    assert(reader_library_load_directory(".")>0 && notes_get(id,0,&n)==1);
    assert(!strcmp(n.comment,"我的笔记"));
    app_init(&a);
    open_book(&a,book);
    assert(a.reading.mark_count==1);
    a.page=APP_PAGE_BOOKSHELF;
    a.shelf_filter=SHELF_ALL;
    shelf_rebuild(&a,book);
    a.shelf_menu_open=1;
    a.shelf_menu_row=4;
    app_handle_button(&a,APP_BUTTON_HOME);
    assert(a.book_details);
    ui_render_page(&frame,&a,&font);
    app_handle_button(&a,APP_BUTTON_BACK);
    assert(!a.book_details);
    puts("Cross-page excerpts, allocation failure, reflow, edits, export, cleanup, index rebuild and bookmark preservation passed");
}

static int synthetic_read(void *context,char *buffer,int size) {
    int *remaining=context;
    if (*remaining<size) return -1;
    memset(buffer,0x51,(size_t)size);
    *remaining-=size;
    return size;
}

static void test_chunks(void) {
    static unsigned char block[BOOK_UPLOAD_CHUNK];
    memset(block,0x51,sizeof(block));
    const char *path="transfer.txt";
    const int sizes[]={50,100,200};
    int remaining=0;
    upload_stream_t input={&remaining,synthetic_read,stream_time,INT64_MAX,-2};
    upload_reply_t response;
    for (int i=0;i<3;i++) {
        upload_request_t r={.total=sizes[i]*1048576U};
        for (unsigned n=0;n<r.total;n+=sizeof(block)) r.crc=upload_crc(r.crc,block,sizeof(block));
        assert(resume_upload(path,r,NULL,0,100,&response)==-2);
        assert(!resume_upload(path,r,NULL,0,UINT64_MAX,&response));
        if (i) {
            assert(response.exists && resume_upload(path,r,&input,sizeof(block),UINT64_MAX,&response)<0);
            r.replace=1;
        }
        while (r.offset<r.total) {
            if (r.offset==sizeof(block)) {
                remaining=32768;
                assert(resume_upload(path,r,&input,sizeof(block),UINT64_MAX,&response)<0);
                assert(!resume_upload(path,r,NULL,0,UINT64_MAX,&response) && response.offset==r.offset);
            }
            remaining=sizeof(block);
            assert(!resume_upload(path,r,&input,sizeof(block),UINT64_MAX,&response));
            assert(response.offset==r.offset+sizeof(block));
            r.offset=response.offset;
        }
        assert(response.published);
        FILE *f=fopen(path,"rb");
        assert(f);
        uint32_t crc=0;
        for (unsigned n=0;n<r.total;n+=sizeof(block)) {
            assert(fread(block,1,sizeof(block),f)==sizeof(block));
            crc=upload_crc(crc,block,sizeof(block));
        }
        assert(fgetc(f)==EOF && !fclose(f) && crc==r.crc);
        printf("%d MiB upload, disconnect, resume and checksum passed\n",sizes[i]);
    }
    upload_request_t bad={.total=16,.replace=1};
    remaining=16;
    assert(resume_upload(path,bad,&input,16,UINT64_MAX,&response)==-3);
    FILE *f=fopen(path,"rb");
    assert(f && !fseek(f,0,SEEK_END) && ftell(f)==BOOK_UPLOAD_LIMIT && !fclose(f));
    assert(!unlink(path));
}

static void test_epub_long(void) {
    const char *book="../../assets/books/realbook/百世求仙 (黑茄酿啤酒).epub";
    assert(!access(book,R_OK));
    epub_metadata_t metadata={0};
    assert(!epub_extract_text(book,"long.cache",&metadata) && metadata.sections==727);
    uint32_t offsets[2]={0,UINT32_MAX};
    reader_book_slot_t slot={.page_count=1,.page_offsets=offsets};
    strcpy(slot.content_path,"long.cache");
    int count=epub_catalog(&slot);
    assert(count>700 && strstr(slot.chapters[count-2].title,"终章") &&
           strstr(slot.chapters[count-1].title,"完本感言"));
    free(slot.chapters);
    /* A broken central directory must never replace an existing extraction. */
    write_text("damaged.epub","bad archive");
    write_text("original.cache","preserve");
    assert(epub_extract_text("damaged.epub","original.cache",&metadata)<0);
    FILE *previous=fopen("original.cache","rb");
    char check[10]={0};
    assert(previous && fread(check,1,8,previous)==8 && !fclose(previous) && !strcmp(check,"preserve"));
    puts("EPUB 727 spine sections including final chapter and afterword passed");
}

int main(void) {
    char directory[] = "out/reader-XXXXXX";
    assert(font_load_default(&font));
    gfx_init(&frame);
    assert(mkdtemp(directory) && !chdir(directory));
    reading_history_init(".");
    test_stats_and_firmware();
    test_recovery();
    test_large_library();
    test_old_snapshot_and_reflow();
    test_navigation_and_cache();
    test_shelf_and_identity();
    test_upload_while_reading();
    test_tools();
    test_notes_and_storage();
    test_epub_long();
    test_chunks();
    DIR *dir = opendir(".");
    assert(dir);
    struct dirent *entry;
    while ((entry = readdir(dir))) {
        if (strcmp(entry->d_name, ".") && strcmp(entry->d_name, ".."))
            assert(!unlink(entry->d_name));
    }
    closedir(dir);
    assert(!chdir("../..") && !rmdir(directory));
    puts("Reading, bookmarks and recovery tests passed");
    return 0;
}
