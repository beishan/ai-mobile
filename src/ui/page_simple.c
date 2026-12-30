#include "app/reader_library.h"
#include "platform/reader_info.h"
#include "ui/page_internal.h"
#include "ui/page_simple.h"

#include <stdio.h>


void ui_render_english_page(gfx_framebuffer_t *fb, const app_state_t *app,
                            const font_t *font) {
    const font_face_t *normal = font_get_face(FONT_SIZE_22);
    const font_face_t *small = font_get_face(FONT_SIZE_18);
    const font_face_t *big = font_get_face(FONT_SIZE_24);
    const char *words[] = {"SERENDIPITY", "KINDLE", "PAPER"};
    const char *sounds[] = {"/sound/", "/kindl/", "/peiper/"};
    const char *meanings[] = {"释义 机缘巧合", "释义 电子阅读器", "释义 纸张"};
    const char *examples[] = {"例句 A happy discovery.", "例句 Read on Kindle.", "例句 Turn the paper."};
    char stats[48];

    if (fb == NULL || app == NULL || font == NULL) {
        return;
    }
    ui_draw_status_bar(fb, app, font);

    {
        int card_y = BODY_TOP + 20;
        int card_h = 240;
        gfx_draw_rounded_rect_thick(fb, PAGE_MARGIN_X, card_y,
                                    CONTENT_WIDTH, card_h, 10, 2, GFX_BLACK);
        font_draw_text_aligned(big, fb, PAGE_MARGIN_X, card_y + 60,
                               CONTENT_WIDTH, words[app->english_word],
                               FONT_ALIGN_CENTER, GFX_BLACK);
        font_draw_text_aligned(small, fb, PAGE_MARGIN_X, card_y + 150,
                               CONTENT_WIDTH, sounds[app->english_word],
                               FONT_ALIGN_CENTER, GFX_BLACK);
    }

    snprintf(stats, sizeof(stats), "认识%d 复习%d",
             app->english_known_count, app->english_review_count);
    font_draw_text_aligned(small, fb, PAGE_MARGIN_X, BODY_TOP + 300,
                           CONTENT_WIDTH, stats, FONT_ALIGN_CENTER, GFX_BLACK);

    if (app->english_show_back) {
        font_draw_text_aligned(normal, fb, PAGE_MARGIN_X, BODY_TOP + 380,
                               CONTENT_WIDTH, meanings[app->english_word],
                               FONT_ALIGN_CENTER, GFX_BLACK);
        font_draw_text_aligned(small, fb, PAGE_MARGIN_X, BODY_TOP + 440,
                               CONTENT_WIDTH, examples[app->english_word],
                               FONT_ALIGN_CENTER, GFX_BLACK);
        font_draw_text_aligned(small, fb, PAGE_MARGIN_X, BODY_TOP + 560,
                               CONTENT_WIDTH, "上键不认识  下键认识",
                               FONT_ALIGN_CENTER, GFX_BLACK);
    } else {
        font_draw_text_aligned(small, fb, PAGE_MARGIN_X, BODY_TOP + 480,
                               CONTENT_WIDTH, "HOME 翻转查看释义",
                               FONT_ALIGN_CENTER, GFX_BLACK);
    }

    {
        const int dot_w = 14;
        const int dot_gap = 24;
        const int total_w = 3 * dot_w + 2 * dot_gap;
        const int start_x = (GFX_WIDTH - total_w) / 2;
        const int dot_y = BODY_TOP + 640;
        for (int i = 0; i < 3; i++) {
            int x = start_x + i * (dot_w + dot_gap);
            gfx_fill_rect(fb, x, dot_y, dot_w, dot_w, GFX_BLACK);
            if (app->english_answer_state[i] == 2) {
                gfx_draw_rect(fb, x - 2, dot_y - 2,
                              dot_w + 4, dot_w + 4, GFX_BLACK);
            }
        }
    }
}

void ui_render_about_page(gfx_framebuffer_t *fb, const app_state_t *app, const font_t *font) {
    if (!fb || !app || !font) return;
    /* Avoid walking thousands of files on each selection change. */
    static reader_info_t info;
    static unsigned revision;
    static int storage;
    if (!storage || !app->storage_view || revision != app->storage_revision) {
        reader_info_read(&info,app->storage_view);
        revision = app->storage_revision;
        storage = app->storage_view;
    }
    ui_draw_status_bar(fb,app,font);
    font_draw_text_builtin(24,fb,30,64,app->storage_view ? "存储管理" : "关于设备",GFX_BLACK);
    for (int i=0; i<INFO_ROWS; ++i)
        font_draw_text_builtin(18,fb,32,120+i*(app->storage_view ? 38 : 46),info.rows[i],GFX_BLACK);
    if (!app->storage_view) return;
    const char *items[] = {"浏览文件","清理失效缓存","重建单本索引","重建全部索引"};
    for (int i=0;i<4;i++) {
        int y=438+46*i;
        if (i==app->storage_row) gfx_draw_rect(fb,24,y-8,432,38,GFX_BLACK);
        font_draw_text_builtin(20,fb,40,y,items[i],GFX_BLACK);
    }
    if (app->storage_row==2 && !app->reader_library_loading) {
        const reader_book_t *book=reader_library_book(app->storage_book);
        char title[68];
        ui_copy_short_text(title,sizeof(title),book ? book->title : "暂无书籍",57);
        font_draw_text_builtin(18,fb,32,640,title,GFX_BLACK);
        font_draw_text_builtin(16,fb,32,674,"电源键切换书籍   长按上下跳十本",GFX_BLACK);
    }
    if (app->reader_library_loading) {
        char msg[72];
        snprintf(msg,sizeof(msg),"正在处理  %d%%    %s",app->reader_library_progress,
                 reader_library_rebuilding()?"电源键取消重建":"");
        font_draw_text_builtin(16,fb,32,726,msg,GFX_BLACK);
        return;
    }
    int status=app->storage_status;
    font_draw_text_builtin(16,fb,32,726,app->reader_library_loading || app->reindex_requested ||
        status==2 ? "正在处理" : status<0 ? "操作失败，请检查 SD 卡" :
        status ? "操作完成" : "上下选择    HOME 确认    BACK 返回",GFX_BLACK);
}
