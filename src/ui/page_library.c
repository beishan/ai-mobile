#include <string.h>
#include "app/text_codec.h"
#include "ui/reader_image.h"
#include "app/reading_stats.h"
#include "app/notes.h"
#include "ui/page_internal.h"
#include "app/reader_library.h"
#include "app/file_browser.h"
#include "app/shelf.h"
#include <time.h>
#include <string.h>

#include <stdio.h>

typedef enum {
    BOOKSHELF_COVER_INK = 0,
    BOOKSHELF_COVER_MOON,
    BOOKSHELF_COVER_FLOWER,
    BOOKSHELF_COVER_FILE,
    BOOKSHELF_COVER_RIVER
} bookshelf_cover_style_t;

typedef struct {
    char title[96];
    char author[64];
    char file_type[12];
    bookshelf_cover_style_t style;
} bookshelf_display_book_t;

static void file_browser_draw_icon(gfx_framebuffer_t *fb, int x, int y, int directory, gfx_color_t color) {
    if (directory) {
        gfx_draw_rect(fb, x, y + 8, 38, 28, color);
        gfx_fill_rect(fb, x, y + 3, 17, 6, color);
    } else {
        gfx_draw_rect(fb, x + 5, y, 28, 38, color);
        ui_draw_line(fb, x + 24, y, x + 33, y + 9, 1, color);
        gfx_fill_rect(fb, x + 11, y + 16, 16, 1, color);
        gfx_fill_rect(fb, x + 11, y + 23, 16, 1, color);
        gfx_fill_rect(fb, x + 11, y + 30, 12, 1, color);
    }
}

static const char *open_error(int code) {
    if (code==3) return "EPUB 章节文件缺失";
    if (code==4) return "EPUB 章节解压或校验失败";
    return "打开失败，请检查存储卡";
}

void ui_page_file_browser(gfx_framebuffer_t *fb, const app_state_t *app, const font_t *font) {
    const int visible_rows = 8;
    const int row_height = 78;
    const int list_top = 92;
    int count = file_browser_count();
    int selection = app->file_browser_selection;
    int start = selection / visible_rows * visible_rows;
    char current_path[FILE_BROWSER_PATH_MAX];

    ui_draw_status_bar(fb, app, font);
    ui_copy_short_text(current_path, sizeof(current_path), file_browser_current_path(), 48);
    font_draw_text_builtin(20, fb, 24, 47, "SD 文件浏览器", GFX_BLACK);
    font_draw_text_aligned_builtin(14, fb, 190, 51, 266, current_path, FONT_ALIGN_RIGHT, GFX_BLACK);
    gfx_fill_rect(fb, 20, 78, 440, 1, GFX_BLACK);

    if (count <= 0) {
        font_draw_text_aligned_builtin(20, fb, 24, 280, 432,
                                       "SD 卡不可用或目录为空", FONT_ALIGN_CENTER, GFX_BLACK);
        font_draw_text_aligned_builtin(14, fb, 24, 330, 432,
                                       "检查卡、供电和 SPI 接线", FONT_ALIGN_CENTER, GFX_BLACK);
    }

    for (int row = 0; row < visible_rows; row++) {
        int index = start + row;
        int y = list_top + row * row_height;
        const file_browser_entry_t *entry;
        char name[FILE_BROWSER_NAME_MAX];
        char detail[48];
        gfx_color_t color = GFX_BLACK;
        if (index >= count) {
            break;
        }
        entry = file_browser_entry(index);
        if (entry == NULL) {
            continue;
        }
        if (index == selection) {
            gfx_fill_rounded_rect(fb, 20, y - 4, 440, row_height - 6, 8, GFX_BLACK);
            color = GFX_WHITE;
        }
        file_browser_draw_icon(fb, 34, y + 12, entry->is_directory, color);
        ui_copy_short_text(name, sizeof(name), entry->name, 42);
        font_draw_text_builtin(18, fb, 88, y + 9, name, color);
        if (entry->is_directory) {
            snprintf(detail, sizeof(detail), "目录");
        } else if (entry->is_epub) {
            snprintf(detail, sizeof(detail), "EPUB  %u bytes", (unsigned int)entry->size);
        } else if (entry->is_text) {
            snprintf(detail, sizeof(detail), "TXT  %u bytes", (unsigned int)entry->size);
        } else {
            snprintf(detail, sizeof(detail), "不支持  %u bytes", (unsigned int)entry->size);
        }
        font_draw_text_builtin(14, fb, 88, y + 41, detail, color);
    }

    gfx_fill_rect(fb, 0, 752, GFX_WIDTH, 1, GFX_BLACK);
    if (app->file_browser_error == 2) {
        font_draw_text_aligned_builtin(14, fb, 12, 768, 456,
                                       "当前只支持打开 TXT / EPUB 文件", FONT_ALIGN_CENTER, GFX_BLACK);
    } else {
        char footer[96];
        snprintf(footer, sizeof(footer), "HOME 打开   BACK 返回    %d / %d",
                 count ? start / visible_rows + 1 : 0, (count + visible_rows - 1) / visible_rows);
        font_draw_text_aligned_builtin(14, fb, 12, 768, 456,
                                       app->file_browser_error ? open_error(app->file_browser_error) : footer, FONT_ALIGN_CENTER, GFX_BLACK);
    }
}

static bookshelf_display_book_t bookshelf_book_for_index(int index) {
    bookshelf_display_book_t display = {{0}, {0}, "TXT", BOOKSHELF_COVER_FILE};
    const reader_book_t *book = reader_library_book(index);
    if (book != NULL) {
        ui_copy_short_text(display.title, sizeof(display.title), book->title, 24);
        ui_copy_short_text(display.author, sizeof(display.author), book->author, 18);
        ui_copy_short_text(display.file_type, sizeof(display.file_type), book->file_type, 8);
    }
    return display;
}

static void draw_bookshelf_file_cover(gfx_framebuffer_t *fb, int x, int y, int w, int h, const char *type) {
    int doc_x = x + 34;
    int doc_y = y + 32;
    int doc_w = 56;
    int doc_h = 88;
    (void)h;
    gfx_draw_rect(fb, doc_x, doc_y, doc_w, doc_h, GFX_BLACK);
    ui_draw_line(fb, doc_x + doc_w - 18, doc_y, doc_x + doc_w, doc_y + 18, 1, GFX_BLACK);
    gfx_fill_rect(fb, doc_x + doc_w - 17, doc_y + 18, 17, 1, GFX_BLACK);
    font_draw_text_aligned_builtin(18, fb, x, y + 72, w, type, FONT_ALIGN_CENTER, GFX_BLACK);
    gfx_fill_rect(fb, doc_x + 22, doc_y + 112, 34, 1, GFX_BLACK);
    gfx_fill_rect(fb, doc_x + 22, doc_y + 121, 26, 1, GFX_BLACK);
}

static void draw_bookshelf_landscape(gfx_framebuffer_t *fb, int x, int y, int w, int h, int dense) {
    int base = y + h - 48;
    for (int i = 0; i < 7; i++) {
        int yy = base + i * 6;
        ui_draw_line(fb, x + 8, yy, x + 34 + i * 7, yy - 12, 1, GFX_BLACK);
        ui_draw_line(fb, x + 34 + i * 7, yy - 12, x + w - 8, yy - 5 + (i % 3) * 4, 1, GFX_BLACK);
    }
    if (dense) {
        for (int i = 0; i < 18; i++) {
            int px = x + 10 + (i * 17) % (w - 20);
            int py = y + h - 76 + (i * 11) % 60;
            gfx_fill_rect(fb, px, py, 2, 2, GFX_BLACK);
        }
    }
}

static void draw_bookshelf_cover_art(gfx_framebuffer_t *fb, const bookshelf_display_book_t *book,
                                     int x, int y, int w, int h, int index) {
    switch (book->style) {
        case BOOKSHELF_COVER_MOON:
            gfx_fill_rect(fb, x + 4, y + 4, w - 8, h - 8, GFX_BLACK);
            ui_draw_circle(fb, x + 46, y + 50, 16, 1, GFX_WHITE);
            ui_fill_circle(fb, x + 54, y + 45, 15, GFX_BLACK);
            for (int i = 0; i < 11; i++) {
                gfx_fill_rect(fb, x + 8, y + 122 + i * 3, w - 16, 1, GFX_WHITE);
            }
            font_draw_text_builtin(18, fb, x + 88, y + 22, "月亮", GFX_WHITE);
            font_draw_text_builtin(18, fb, x + 88, y + 47, "六便士", GFX_WHITE);
            break;
        case BOOKSHELF_COVER_FLOWER:
            ui_draw_line(fb, x + 30, y + 139, x + 66, y + 76, 2, GFX_BLACK);
            ui_draw_circle(fb, x + 70, y + 70, 8, 1, GFX_BLACK);
            ui_draw_circle(fb, x + 61, y + 74, 7, 1, GFX_BLACK);
            ui_draw_circle(fb, x + 75, y + 80, 7, 1, GFX_BLACK);
            font_draw_text_builtin(24, fb, x + 82, y + 36, "我与", GFX_BLACK);
            font_draw_text_builtin(24, fb, x + 82, y + 72, "地坛", GFX_BLACK);
            font_draw_text_builtin(14, fb, x + 92, y + 118, "史铁生", GFX_BLACK);
            break;
        case BOOKSHELF_COVER_FILE:
            draw_bookshelf_file_cover(fb, x, y, w, h, book->file_type);
            break;
        case BOOKSHELF_COVER_RIVER:
            draw_bookshelf_landscape(fb, x, y, w, h, 1);
            font_draw_text_aligned_builtin(24, fb, x, y + 28, w, "三体", FONT_ALIGN_CENTER, GFX_BLACK);
            font_draw_text_aligned_builtin(14, fb, x, y + 63, w, "（全三册）", FONT_ALIGN_CENTER, GFX_BLACK);
            break;
        case BOOKSHELF_COVER_INK:
        default:
            draw_bookshelf_landscape(fb, x, y, w, h, index == 3);
            if (index == 0) {
                font_draw_text_builtin(24, fb, x + 56, y + 28, "活着", GFX_BLACK);
                font_draw_text_builtin(14, fb, x + 14, y + 70, "余华", GFX_BLACK);
            } else if (index == 1) {
                font_draw_text_builtin(24, fb, x + 72, y + 26, "人间", GFX_BLACK);
                font_draw_text_builtin(24, fb, x + 72, y + 62, "值得", GFX_BLACK);
                font_draw_text_builtin(14, fb, x + 18, y + 32, "过一生", GFX_BLACK);
            } else if (index == 3) {
                font_draw_text_builtin(24, fb, x + 72, y + 28, "浮生", GFX_BLACK);
                font_draw_text_builtin(24, fb, x + 72, y + 64, "六记", GFX_BLACK);
            } else {
                font_draw_text_builtin(24, fb, x + 78, y + 26, book->title, GFX_BLACK);
            }
            break;
    }
}

static const char *filters[] = {"全部", "最近阅读", "收藏", "未读", "在读", "已读", "TXT", "EPUB"};
static const char *sorts[] = {"文件名正序", "文件名倒序", "最近阅读", "导入时间", "阅读进度"};

static void details(gfx_framebuffer_t *fb,const app_state_t *app) {
    int book=shelf_book(app->bookshelf_selection);
    const reader_book_t *b=reader_library_book(book);
    if (!b) return;
    char line[112];
    book_activity_t activity=reading_stats_book(reader_library_book_id(book));
    font_draw_text_builtin(24,fb,34,64,"书籍详情",GFX_BLACK);
    font_draw_text_box_spaced_auto(22,fb,34,134,412,90,b->title,28,GFX_BLACK);
    font_draw_ellipsis(font_get_face(FONT_SIZE_18),fb,34,236,412,b->author,GFX_BLACK);
    snprintf(line,sizeof(line),"%s   %s     %d%%",b->file_type,b->size_label,shelf_percent(book));
    font_draw_text_builtin(20,fb,34,310,line,GFX_BLACK);
    const char *folder=shelf_folder(book);
    font_draw_ellipsis(font_get_face(FONT_SIZE_18),fb,34,374,410,*folder?folder:"全部",GFX_BLACK);
    if (reader_library_book_layout_complete(book))
        snprintf(line,sizeof(line),"%d 章   %d 页",reader_library_chapter_count(book),reader_library_page_count(book));
    else snprintf(line,sizeof(line),"打开后完成分页");
    font_draw_text_builtin(18,fb,34,438,line,GFX_BLACK);
    snprintf(line,sizeof(line),"累计 %u 分钟   笔记 %d",(unsigned)activity.seconds/60,
             notes_get(reader_library_book_id(book),0,NULL));
    font_draw_text_builtin(18,fb,34,504,line,GFX_BLACK);
    if (!strcmp(b->file_type,"TXT")) {
        const char *modes[]={"自动","UTF-8","GB18030","UTF-16 LE","UTF-16 BE"};
        snprintf(line,sizeof(line),"TXT   %s    Web 切换编码",modes[codec_mode(reader_library_book_id(book))]);
        font_draw_text_builtin(16,fb,34,563,line,GFX_BLACK);
    }
    font_draw_text_builtin(18,fb,34,700,"HOME 继续阅读    BACK 返回",GFX_BLACK);
}

static void shelf_menu(gfx_framebuffer_t *fb, const app_state_t *app) {
    int book = shelf_book(app->bookshelf_selection);
    char folder[48];
    ui_copy_short_text(folder,sizeof(folder),*app->shelf_folder?app->shelf_folder:"全部",30);
    const char *rows[] = {"收藏", "排序", "筛选", "开机续读","书籍详情","分类目录","阅读状态"};
    const char *values[] = {book < 0 ? "--" : shelf_favorite(book) ? "已收藏" : "未收藏",
        sorts[app->shelf_sort], filters[app->shelf_filter], shelf_auto_resume() ? "开" : "关",
        "HOME",folder,book<0?"--":shelf_percent(book)==100?"已读":shelf_started(book)?"在读":"未读"};
    gfx_fill_rect(fb, 46, 152, 388, 482, GFX_WHITE);
    gfx_draw_rounded_rect_thick(fb, 46, 152, 388, 482, 10, 2, GFX_BLACK);
    for (int i = 0; i < 7; i++) {
        int y = 184 + i * 54;
        int active = i == app->shelf_menu_row;
        if (active) gfx_fill_rect(fb, 60, y - 8, 360, 41, GFX_BLACK);
        font_draw_text_builtin(20, fb, 76, y, rows[i], active ? GFX_WHITE : GFX_BLACK);
        font_draw_text_aligned_builtin(18, fb, 185, y, 218, values[i], FONT_ALIGN_RIGHT,
                                       active ? GFX_WHITE : GFX_BLACK);
    }
    font_draw_text_aligned_builtin(14, fb, 60, 590, 360, "HOME 切换    BACK 返回", FONT_ALIGN_CENTER, GFX_BLACK);
}

void ui_page_bookshelf(gfx_framebuffer_t *fb, const app_state_t *app, const font_t *font) {
    const int cover_w = 124;
    const int start_x = 24;
    const int start_y = 58;
    const int step_x = 156;
    const int step_y = 222;
    const int display_count = app->reader_library_loading ? 0 : shelf_count();
    int first = app->bookshelf_selection / APP_BOOK_COUNT * APP_BOOK_COUNT;
    if (first < 0 || first >= display_count) first = 0;
    int end = first + APP_BOOK_COUNT;
    if (end > display_count) end = display_count;
    (void)font;

    ui_draw_status_bar(fb, app, font);

    if (app->book_details && display_count) { details(fb,app); return; }
    if (app->bookshelf_layout == 0) {
    for (int i = first; i < end; i++) {
        int col = i % 3;
        int row = (i - first) / 3;
        int cover_x = start_x + col * step_x;
        int cover_y = start_y + row * step_y;
        int cover_h = row == 2 ? 158 : 170;
        bookshelf_display_book_t book = bookshelf_book_for_index(shelf_book(i));
        int selected = app->bookshelf_selection == i;
        int title_size = i == 6 ? 16 : 18;
        int author_size = (i == 5 || row == 2) ? 12 : 14;
        int title_y = cover_y + cover_h + (row == 2 ? 7 : 10);
        int author_y = cover_y + cover_h + (row == 2 ? 30 : 35);

        if (selected) {
            gfx_draw_rounded_rect_thick(fb, cover_x - 2, cover_y - 2, cover_w + 4, cover_h + 4, 8, 2, GFX_BLACK);
        } else {
            gfx_draw_rounded_rect(fb, cover_x, cover_y, cover_w, cover_h, 7, GFX_BLACK);
        }
        if (!reader_thumbnail(fb,shelf_book(i),cover_x+6,cover_y+(cover_h-144)/2))
            draw_bookshelf_cover_art(fb, &book, cover_x, cover_y, cover_w, cover_h, i);
        if (shelf_favorite(shelf_book(i))) font_draw_text_builtin(20, fb, cover_x + 9, cover_y + 7, "*", GFX_BLACK);
        if (app->shelf_filter == SHELF_RECENT || app->shelf_sort == SORT_RECENT) {
            time_t last = (time_t)shelf_last_time(shelf_book(i));
            struct tm *tm = localtime(&last);
            if (last > 0 && tm) strftime(book.author, sizeof(book.author), "%m-%d %H:%M", tm);
        }

        font_draw_text_aligned_builtin(title_size, fb, cover_x - 12, title_y, cover_w + 24,
                                       book.title, FONT_ALIGN_CENTER, GFX_BLACK);
        font_draw_text_aligned_builtin(author_size, fb, cover_x - 18, author_y, cover_w + 36,
                                       book.author, FONT_ALIGN_CENTER, GFX_BLACK);
    }
    } else {
        const int row_h = 76;
        for (int i = first; i < end; i++) {
            int index = shelf_book(i);
            const reader_book_t *book = reader_library_book(index);
            int y = 58 + (i - first) * row_h;
            int percent = shelf_percent(index);
            char title[52];
            char detail[64];
            char progress[16];
            if (book == NULL) continue;
            ui_copy_short_text(title, sizeof(title), book->title, 34);
            snprintf(detail, sizeof(detail), "%s  ·  %s", book->author, book->size_label);
            if (app->shelf_filter == SHELF_RECENT || app->shelf_sort == SORT_RECENT) {
                time_t last = (time_t)shelf_last_time(index);
                struct tm *tm = localtime(&last);
                if (last > 0 && tm) strftime(detail, sizeof(detail), "%Y-%m-%d  %H:%M", tm);
            }
            snprintf(progress, sizeof(progress), "%s%d%%", shelf_favorite(index) ? "*" : "", percent);
            if (app->bookshelf_selection == i) {
                gfx_draw_rounded_rect_thick(fb, 18, y + 2, 444, row_h - 4, 7, 2, GFX_BLACK);
            }
            gfx_draw_rounded_rect_thick(fb, 31, y + 10, 42, 54, 3, 1, GFX_BLACK);
            font_draw_text_aligned_builtin(12, fb, 31, y + 30, 42,
                                           book->file_type, FONT_ALIGN_CENTER, GFX_BLACK);
            font_draw_text_builtin(20, fb, 88, y + 12, title, GFX_BLACK);
            font_draw_text_builtin(13, fb, 88, y + 43, detail, GFX_BLACK);
            font_draw_text_aligned_builtin(14, fb, 394, y + 28, 54,
                                           progress, FONT_ALIGN_RIGHT, GFX_BLACK);
            if (i + 1 < end) gfx_fill_rect(fb, 86, y + row_h - 1, 362, 1, GFX_BLACK);
        }
    }

    if (!app->reader_library_loading && !app->reader_open_error && (app->shelf_filter || app->shelf_sort)) {
        char label[88];
        snprintf(label, sizeof(label), "%s   /   %s", filters[app->shelf_filter],
                 sorts[app->shelf_filter == SHELF_RECENT ? SORT_RECENT : app->shelf_sort]);
        font_draw_text_builtin(14, fb, 20, 38, label, GFX_BLACK);
    }
    if (app->reader_open_error)
        font_draw_text_builtin(14, fb, 20, 38, open_error(app->reader_open_error), GFX_BLACK);
    if (display_count == 0) {
        if (app->reader_library_loading) {
            font_draw_text_aligned_builtin(20, fb, 24, 360, 432,
                                           "正在加载书库", FONT_ALIGN_CENTER, GFX_BLACK);
            font_draw_text_aligned_builtin(14, fb, 24, 400, 432,
                                           "书籍加载完成后将自动显示", FONT_ALIGN_CENTER, GFX_BLACK);
        } else if (app->shelf_filter || *app->shelf_folder) {
            font_draw_text_aligned_builtin(20, fb, 24, 360, 432, "暂无书籍，按电源键切换筛选",
                                           FONT_ALIGN_CENTER, GFX_BLACK);
        } else {
            font_draw_text_aligned_builtin(20, fb, 24, 360, 432,
                                           "未发现 TXT / EPUB 书籍", FONT_ALIGN_CENTER, GFX_BLACK);
            font_draw_text_aligned_builtin(14, fb, 24, 400, 432,
                                           "请将书籍放入 SD 卡 /books 目录", FONT_ALIGN_CENTER, GFX_BLACK);
        }
    }
    if (app->reader_library_loading) {
        char progress_text[32];
        int percent = app->reader_library_progress;
        int fill_width;
        if (percent < 0) percent = 0;
        if (percent > 100) percent = 100;
        snprintf(progress_text, sizeof(progress_text), "加载进度 %d%%", percent);
        font_draw_text_builtin(14, fb, 20, 38, progress_text, GFX_BLACK);
        gfx_draw_rounded_rect_thick(fb, 248, 40, 212, 14, 3, 1, GFX_BLACK);
        fill_width = percent * 206 / 100;
        if (fill_width > 0) {
            gfx_fill_rounded_rect(fb, 251, 43, fill_width, 8, 2, GFX_BLACK);
        }
    }
    gfx_fill_rect(fb, 0, 768, GFX_WIDTH, 1, GFX_BLACK);
    {
        char count_text[64];
        if (display_count > APP_BOOK_COUNT)
            snprintf(count_text, sizeof(count_text), "%d 本  |  %d / %d 页", display_count,
                     first / APP_BOOK_COUNT + 1, (display_count - 1) / APP_BOOK_COUNT + 1);
        else snprintf(count_text, sizeof(count_text), "SD 书籍：%d 本", display_count);
        font_draw_text_builtin(14, fb, 18, 779, count_text, GFX_BLACK);
    }
    font_draw_text_aligned_builtin(14, fb, 286, 779, 166, "电源键  书架管理", FONT_ALIGN_RIGHT, GFX_BLACK);
    ui_draw_line(fb, 450, 784, 456, 790, 1, GFX_BLACK);
    ui_draw_line(fb, 456, 790, 462, 784, 1, GFX_BLACK);
    if (!app->reader_library_loading && app->shelf_menu_open) shelf_menu(fb, app);
}
