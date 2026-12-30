#define _DARWIN_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#include "app/app_persistence.h"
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
    assert(!rename(".ai_mobile_index.bin", ".ai_mobile_index.bin.ai-old"));
    write_text(".ai_mobile_index.bin.ai-part", "incomplete");
    assert(reader_library_load_directory(".") == 101);
    assert(!access(".ai_mobile_index.bin", F_OK));
    assert(access(".ai_mobile_index.bin.ai-old", F_OK) != 0);
    assert(access(".ai_mobile_index.bin.ai-part", F_OK) != 0);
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
    assert(app.reader_resume_pending);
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

int main(void) {
    char directory[] = "out/reader-XXXXXX";
    assert(font_load_default(&font));
    gfx_init(&frame);
    assert(mkdtemp(directory) && !chdir(directory));
    reading_history_init(".");
    test_recovery();
    test_large_library();
    test_old_snapshot_and_reflow();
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
