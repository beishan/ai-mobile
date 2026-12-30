#include "ui/reader_image.h"
#include "ui/page_internal.h"
#include "app/reading_stats.h"
#include "app/reader_library.h"
#include <stdio.h>
#include <string.h>
#include <inttypes.h>

static void center(gfx_framebuffer_t *fb, int y, int size, const char *label) {
    font_draw_text_aligned_builtin(size, fb, 20, y, 440, label, FONT_ALIGN_CENTER, GFX_BLACK);
}

static void row(gfx_framebuffer_t *fb, int n, const char *label, int selected) {
    int y = 155 + 56 * n;
    if (selected) gfx_fill_rounded_rect(fb, 25, y - 12, 430, 46, 6, GFX_BLACK);
    font_draw_text_builtin(20, fb, 42, y, label, selected ? GFX_WHITE : GFX_BLACK);
}

void ui_page_tools(gfx_framebuffer_t *fb, const app_state_t *a) {
    char buf[128];
    const char *titles[] = {"", "全文搜索", "正在搜索", "搜索结果", "阅读统计", "页面样式", "封面与插图"};
    center(fb, 48, 24, titles[a->tool]);
    gfx_fill_rect(fb, 28, 105, 424, 2, GFX_BLACK);
    const book_search_t *s = &a->search;
    if (a->tool == TOOL_IMAGES) {
        if (!a->image_count || !reader_draw_image(fb, a->current_book, a->tool_row, 120, 562))
            center(fb, 380, 18, "没有可显示的 JPEG 图片");
        snprintf(buf, sizeof(buf), "%d / %d", a->image_count ? a->tool_row+1 : 0, a->image_count);
        center(fb, 700, 16, buf);
    } else if (a->tool == TOOL_STATS) {
        reading_stats_t st = reading_stats_get(time(NULL));
        snprintf(buf, sizeof(buf), "今日阅读     %" PRIu32 " 分 %" PRIu32 " 秒", st.today/60, st.today%60);
        row(fb, 0, buf, 0);
        snprintf(buf, sizeof(buf), "累计阅读     %" PRIu32 " 分 %" PRIu32 " 秒", st.seconds/60, st.seconds%60);
        row(fb, 2, buf, 0);
        snprintf(buf, sizeof(buf), "向后翻页     %" PRIu32 " 页", st.pages);
        row(fb, 4, buf, 0);
        snprintf(buf, sizeof(buf), "连续阅读     %" PRIu32 " 天", st.streak);
        row(fb, 6, buf, 0);
        center(fb, 630, 16, "两分钟无操作后暂停计时");
    } else if (a->tool == TOOL_STYLE) {
        row(fb, 0, a->paragraph_gap ? "段间距     空一行" : "段间距     默认", a->tool_row == 0);
        row(fb, 2, a->hide_header ? "页眉       隐藏" : "页眉       显示", a->tool_row == 1);
        row(fb, 4, a->hide_footer ? "页脚       隐藏" : "页脚       显示", a->tool_row == 2);
        row(fb, 6, a->progress_bar ? "进度条     显示" : "进度条     隐藏", a->tool_row == 3);
        center(fb, 630, 16, "上下选择    HOME 切换");
    } else if (a->tool == TOOL_WORD || a->tool == TOOL_SCAN) {
        center(fb, 232, 22, s->keyword);
        if (a->tool == TOOL_WORD) {
            snprintf(buf, sizeof(buf), "本页取词   %d 字", a->word_length);
            center(fb, 166, 18, buf);
            center(fb, 380, 18, "上下移动    长按移动十字");
            center(fb, 440, 18, "电源键调整字数");
            center(fb, 540, 18, reader_library_book_layout_complete(a->current_book)
                   ? "HOME 搜索全书" : "请等待分页完成");
        }
    } else if (a->tool == TOOL_RESULTS) {
        if (s->completed < 0) center(fb, 300, 20, "搜索失败");
        else if (!s->count) center(fb, 300, 20, "没有搜索结果");
        int start = a->tool_row / 10 * 10;
        for (int i = start; i < start + 10 && i < s->count + s->more; i++) {
            if (i == s->count) strcpy(buf, "继续搜索");
            else {
                const char *p = reader_library_page_text(a->current_book, s->pages[i]);
                const char *match = p ? strstr(p, s->keyword) : NULL;
                char preview[56];
                ui_copy_short_text(preview, sizeof(preview), match ? match : s->keyword, 18);
                preview[strcspn(preview, "\r\n\f")] = 0;
                snprintf(buf, sizeof(buf), "%d   %s", s->pages[i] + 1, preview);
            }
            row(fb, i-start, buf, i == a->tool_row);
        }
    }
    center(fb, 749, 16, "BACK 返回");
}
