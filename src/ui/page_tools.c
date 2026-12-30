#include "app/notes.h"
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

static void activity_chart(gfx_framebuffer_t *fb, int count, int power) {
    time_t now = time(NULL);
    day_activity_t sample[30];
    char buf[96];
    uint32_t peak = 1;
    int width = 420/count;
    for (int i=0;i<count;i++) {
        sample[i] = reading_stats_day(now,count-1-i);
        if (sample[i].seconds>peak) peak=sample[i].seconds;
    }
    if (power) snprintf(buf,sizeof(buf),"近 %d 天电量   0 - 100%%",count);
    else snprintf(buf,sizeof(buf),"近 %d 天阅读   最长 %u 分",count,(unsigned)(peak/60));
    center(fb,155,20,buf);
    for (int i=0;i<count;i++) {
        int h = power ? sample[i].percent*3 : (int)(sample[i].seconds*300/peak);
        if (h) gfx_fill_rect(fb,31+i*width,528-h,width-3,h,GFX_BLACK);
    }
    gfx_fill_rect(fb,30,528,420,2,GFX_BLACK);
    font_draw_text_builtin(16,fb,30,546,"过去",GFX_BLACK);
    font_draw_text_builtin(16,fb,400,546,"今日",GFX_BLACK);
    day_activity_t today = sample[count-1];
    if (power && today.mv) snprintf(buf,sizeof(buf),"今日   %d mV    %d%%",today.mv,today.percent);
    else if (power) snprintf(buf,sizeof(buf),"等待电池数据");
    else snprintf(buf,sizeof(buf),"今日   %u 分 %u 秒",(unsigned)today.seconds/60,(unsigned)today.seconds%60);
    center(fb,592,18,buf);
}

static void note_view(gfx_framebuffer_t *fb,const app_state_t *a) {
    char buf[128];
    if (a->tool==TOOL_EXCERPT) {
        snprintf(buf,sizeof(buf),"起点 +%d 字节   长度 %d 字",a->word_start,a->word_length);
        center(fb,160,18,buf);
        font_draw_text_box_spaced_auto(20,fb,34,232,412,240,a->excerpt,30,GFX_BLACK);
        center(fb,546,18,a->tool_row ? "上下调整长度" : "上下移动起点");
        center(fb,604,16,"电源键切换   长按快移    HOME 保存");
    } else if (a->tool==TOOL_NOTES) {
        note_t n;
        int count=notes_get(reader_library_book_id(a->current_book),a->tool_row,&n);
        if (count<=0 || !n.book) {
            center(fb,350,18,count<0 ? "读取失败" : "暂无笔记");
            return;
        }
        snprintf(buf,sizeof(buf),"%d / %d    第 %u 页",a->tool_row+1,count,(unsigned)n.page);
        center(fb,144,18,buf);
        font_draw_text_box_spaced_auto(18,fb,34,195,412,56,n.chapter,24,GFX_BLACK);
        font_draw_text_box_spaced_auto(20,fb,34,262,412,178,n.excerpt,26,GFX_BLACK);
        font_draw_text_box_spaced_auto(16,fb,34,455,412,160,n.comment,22,GFX_BLACK);
        center(fb,630,16,"上下切换    HOME 跳转原文");
        if (a->note_status<0) center(fb,682,16,"请等待分页完成");
        return;
    } else {
        center(fb,260,20,"导出本书全部摘录和笔记");
        center(fb,330,18,"SD  /.ai_mobile/    TXT + Markdown");
        center(fb,480,16,"HOME 确认导出");
    }
    if (a->note_status) center(fb,682,18,a->note_status>0 ? "已保存" : "保存失败，请检查内容与空间");
}

void ui_page_tools(gfx_framebuffer_t *fb, const app_state_t *a) {
    char buf[128];
    const char *titles[] = {"", "全文搜索", "正在搜索", "搜索结果", "阅读统计", "页面样式", "封面与插图", "添加摘录", "我的笔记", "导出笔记"};
    center(fb, 48, 24, titles[a->tool]);
    gfx_fill_rect(fb, 28, 105, 424, 2, GFX_BLACK);
    const book_search_t *s = &a->search;
    if (a->tool >= TOOL_EXCERPT) note_view(fb,a);
    else if (a->tool == TOOL_IMAGES) {
        if (!a->image_count || !reader_draw_image(fb, a->current_book, a->tool_row, 120, 562))
            center(fb, 380, 18, "没有可显示的 JPEG 图片");
        snprintf(buf, sizeof(buf), "%d / %d", a->image_count ? a->tool_row+1 : 0, a->image_count);
        center(fb, 700, 16, buf);
    } else if (a->tool == TOOL_STATS) {
        if (a->tool_row) activity_chart(fb,a->tool_row==1 ? 7 : 30,a->tool_row==3);
        else {
            reading_stats_t st = reading_stats_get(time(NULL));
            book_activity_t book = reading_stats_book(reader_library_book_id(a->current_book));
            snprintf(buf,sizeof(buf),"今日阅读    %" PRIu32 " 分 / 目标 %d 分",st.today/60,reading_goal(a->goal_index));
            row(fb,0,buf,0);
            snprintf(buf,sizeof(buf),"累计阅读    %" PRIu32 " 分    %" PRIu32 " 页",st.seconds/60,st.pages);
            row(fb,2,buf,0);
            snprintf(buf,sizeof(buf),"本书阅读    %" PRIu32 " 分    %" PRIu32 " 页",book.seconds/60,book.pages);
            row(fb,4,buf,0);
            snprintf(buf,sizeof(buf),"连续阅读    %" PRIu32 " 天",st.streak);
            row(fb,6,buf,0);
            center(fb,600,16,"两分钟无操作后暂停计时");
        }
        center(fb,672,16,"上下查看趋势    HOME 切换每日目标");
    } else if (a->tool == TOOL_STYLE) {
        row(fb, 0, a->paragraph_gap ? "段间距     空一行" : "段间距     默认", a->tool_row == 0);
        row(fb, 2, a->hide_header ? "页眉       隐藏" : "页眉       显示", a->tool_row == 1);
        row(fb, 4, a->hide_footer ? "页脚       隐藏" : "页脚       显示", a->tool_row == 2);
        row(fb, 6, a->progress_bar ? "进度条     显示" : "进度条     隐藏", a->tool_row == 3);
        center(fb, 630, 16, "上下选择    HOME 切换");
    } else if (a->tool == TOOL_WORD || a->tool == TOOL_SCAN) {
        center(fb, 232, 22, s->keyword);
        if (a->tool == TOOL_SCAN) {
            snprintf(buf,sizeof(buf),"%d%%    %d 页",a->search_progress,s->count);
            center(fb,350,20,buf);
            gfx_draw_rect(fb,40,410,400,10,GFX_BLACK);
            gfx_fill_rect(fb,40,410,4*a->search_progress,10,GFX_BLACK);
        } else {
            snprintf(buf, sizeof(buf), "本页取词   %d 字", a->word_length);
            center(fb, 166, 18, buf);
            center(fb, 380, 18, "上下移动    长按下移动十字");
            center(fb, 440, 18, "电源键调整字数    长按上查看历史");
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
                if (match) {
                    for (int k=0; k<6 && match>p && match[-1]!='\n'; k++) match--;
                    while (((unsigned char)*match & 0xc0)==0x80) match++;
                }
                ui_copy_short_text(preview, sizeof(preview), match ? match : s->keyword, 15);
                preview[strcspn(preview, "\r\n\f")] = 0;
                snprintf(buf, sizeof(buf), "%d   %s", s->pages[i] + 1, preview);
            }
            row(fb, i-start, buf, i == a->tool_row);
        }
    }
    center(fb, 749, 16, "BACK 返回");
}
