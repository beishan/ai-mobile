#include "ui/page_internal.h"

#include <stdio.h>
#include <string.h>

static const char *ui_weekday_name(int wday) {
    static const char *names[] = {"星期日", "星期一", "星期二", "星期三", "星期四", "星期五", "星期六"};
    if (wday < 0 || wday > 6) {
        return "星期日";
    }
    return names[wday];
}

static int ui_days_in_month(int year, int month) {
    static const int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month == 2) {
        int leap = (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
        return leap ? 29 : 28;
    }
    if (month < 1 || month > 12) {
        return 30;
    }
    return days[month - 1];
}

static int ui_month_first_weekday_monday(int year, int month) {
    struct tm date_tm;
    memset(&date_tm, 0, sizeof(date_tm));
    date_tm.tm_year = year - 1900;
    date_tm.tm_mon = month - 1;
    date_tm.tm_mday = 1;
    date_tm.tm_hour = 12;
    date_tm.tm_isdst = -1;
    if (mktime(&date_tm) == (time_t)-1) {
        return 0;
    }
    return (date_tm.tm_wday + 6) % 7;
}

static void ui_add_month_offset(int *year, int *month, int offset) {
    if (year == NULL || month == NULL) {
        return;
    }
    *month += offset;
    while (*month > 12) {
        *month -= 12;
        (*year)++;
    }
    while (*month < 1) {
        *month += 12;
        (*year)--;
    }
}

static void calendar_draw_chevron(gfx_framebuffer_t *fb, int x, int y, int right) {
    if (right) {
        ui_draw_line(fb, x, y, x + 9, y + 9, 2, GFX_BLACK);
        ui_draw_line(fb, x + 9, y + 9, x, y + 18, 2, GFX_BLACK);
    } else {
        ui_draw_line(fb, x + 9, y, x, y + 9, 2, GFX_BLACK);
        ui_draw_line(fb, x, y + 9, x + 9, y + 18, 2, GFX_BLACK);
    }
}

static void calendar_draw_calendar_icon(gfx_framebuffer_t *fb, int x, int y) {
    gfx_draw_rect(fb, x, y + 4, 24, 24, GFX_BLACK);
    gfx_fill_rect(fb, x + 1, y + 10, 22, 1, GFX_BLACK);
    gfx_fill_rect(fb, x + 6, y, 2, 8, GFX_BLACK);
    gfx_fill_rect(fb, x + 16, y, 2, 8, GFX_BLACK);
    gfx_fill_rect(fb, x + 6, y + 16, 3, 3, GFX_BLACK);
    gfx_fill_rect(fb, x + 14, y + 16, 3, 3, GFX_BLACK);
    gfx_fill_rect(fb, x + 6, y + 22, 3, 3, GFX_BLACK);
    gfx_fill_rect(fb, x + 14, y + 22, 3, 3, GFX_BLACK);
}

static void calendar_draw_sun(gfx_framebuffer_t *fb, int cx, int cy) {
    ui_draw_circle(fb, cx, cy, 7, 2, GFX_BLACK);
    gfx_fill_rect(fb, cx - 1, cy - 17, 2, 6, GFX_BLACK);
    gfx_fill_rect(fb, cx - 1, cy + 11, 2, 6, GFX_BLACK);
    gfx_fill_rect(fb, cx - 17, cy - 1, 6, 2, GFX_BLACK);
    gfx_fill_rect(fb, cx + 11, cy - 1, 6, 2, GFX_BLACK);
    ui_draw_line(fb, cx - 12, cy - 12, cx - 8, cy - 8, 2, GFX_BLACK);
    ui_draw_line(fb, cx + 8, cy - 8, cx + 12, cy - 12, 2, GFX_BLACK);
    ui_draw_line(fb, cx - 12, cy + 12, cx - 8, cy + 8, 2, GFX_BLACK);
    ui_draw_line(fb, cx + 8, cy + 8, cx + 12, cy + 12, 2, GFX_BLACK);
}

static void calendar_draw_moon(gfx_framebuffer_t *fb, int cx, int cy) {
    ui_fill_circle(fb, cx, cy, 11, GFX_BLACK);
    ui_fill_circle(fb, cx + 6, cy - 2, 11, GFX_WHITE);
    ui_draw_circle(fb, cx, cy, 11, 1, GFX_BLACK);
}

static void calendar_draw_checkbox(gfx_framebuffer_t *fb, int x, int y) {
    gfx_draw_rect(fb, x, y, 13, 13, GFX_BLACK);
    ui_draw_line(fb, x + 3, y + 7, x + 6, y + 10, 1, GFX_BLACK);
    ui_draw_line(fb, x + 6, y + 10, x + 11, y + 3, 1, GFX_BLACK);
}

static void calendar_draw_bookmark(gfx_framebuffer_t *fb, int x, int y) {
    gfx_draw_rect(fb, x, y, 13, 18, GFX_BLACK);
    ui_draw_line(fb, x + 1, y + 17, x + 6, y + 12, 1, GFX_BLACK);
    ui_draw_line(fb, x + 6, y + 12, x + 12, y + 17, 1, GFX_BLACK);
}

static const char *calendar_lunar_label(int month, int day) {
    static const char *regular[] = {"初一", "初二", "初三", "初四", "初五", "初六", "初七", "初八", "初九", "初十",
                                    "十一", "十二", "十三", "十四", "十五", "十六", "十七", "十八", "十九", "二十",
                                    "廿一", "廿二", "廿三", "廿四", "廿五", "廿六", "廿七", "廿八", "廿九", "三十", "三十一"};
    if (month == 5 && day == 1) {
        return "劳动节";
    }
    if (month == 6 && day == 1) {
        return "儿童节";
    }
    if (day >= 1 && day <= 31) {
        return regular[day - 1];
    }
    return "";
}

void ui_page_calendar(gfx_framebuffer_t *fb, const app_state_t *app, const font_t *font) {
    const char *week[] = {"一", "二", "三", "四", "五", "六", "日"};
    char month_title[32];
    char solar_date[48];
    struct tm now_tm;
    struct tm selected_tm;
    int month;
    int year;
    int selected_day = app->calendar_selected_day;
    int grid_x = 12;
    int grid_y = 112;
    int cell_w = 65;
    int cell_h = 49;
    int grid_w = cell_w * 7 + 1;
    int grid_h = cell_h * 6 + 1;
    int first_weekday;
    int month_days;
    int prev_month;
    int prev_year;
    int prev_days;
    (void)font;

    ui_now(&now_tm);
    year = now_tm.tm_year + 1900;
    month = now_tm.tm_mon + 1;
    ui_add_month_offset(&year, &month, app->calendar_month_offset);
    month_days = ui_days_in_month(year, month);
    if (app->calendar_month_offset == 0 || selected_day < 1 || selected_day > month_days) {
        selected_day = now_tm.tm_mday;
        if (selected_day > month_days) {
            selected_day = month_days;
        }
    }
    first_weekday = ui_month_first_weekday_monday(year, month);
    prev_month = month - 1;
    prev_year = year;
    if (prev_month < 1) {
        prev_month = 12;
        prev_year--;
    }
    prev_days = ui_days_in_month(prev_year, prev_month);

    selected_tm = now_tm;
    selected_tm.tm_year = year - 1900;
    selected_tm.tm_mon = month - 1;
    selected_tm.tm_mday = selected_day;
    selected_tm.tm_hour = 12;
    selected_tm.tm_min = 0;
    selected_tm.tm_sec = 0;
    selected_tm.tm_isdst = -1;
    (void)mktime(&selected_tm);

    snprintf(month_title, sizeof(month_title), "%d年%d月", year, month);

    ui_draw_status_bar(fb, app, font);

    calendar_draw_chevron(fb, 42, 50, 0);
    font_draw_text_aligned_builtin(20, fb, 0, 47, GFX_WIDTH, month_title, FONT_ALIGN_CENTER, GFX_BLACK);
    ui_draw_line(fb, 292, 55, 298, 61, 1, GFX_BLACK);
    ui_draw_line(fb, 298, 61, 304, 55, 1, GFX_BLACK);
    calendar_draw_chevron(fb, 428, 50, 1);

    for (int i = 0; i < 7; i++) {
        font_draw_text_aligned_builtin(16, fb, grid_x + i * cell_w, 89, cell_w, week[i], FONT_ALIGN_CENTER, GFX_BLACK);
    }
    for (int r = 0; r <= 6; r++) {
        gfx_fill_rect(fb, grid_x, grid_y + r * cell_h, grid_w, 1, GFX_BLACK);
    }
    for (int c = 0; c <= 7; c++) {
        gfx_fill_rect(fb, grid_x + c * cell_w, grid_y, 1, grid_h, GFX_BLACK);
    }
    for (int i = 0; i < 42; i++) {
        int row = i / 7;
        int col = i % 7;
        int x = grid_x + col * cell_w;
        int y = grid_y + row * cell_h;
        int day_number;
        int cell_month = month;
        int in_month = i >= first_weekday && i < first_weekday + month_days;
        int selected;
        char day[12];
        if (in_month) {
            day_number = i - first_weekday + 1;
        } else if (i < first_weekday) {
            day_number = prev_days - first_weekday + i + 1;
            cell_month = prev_month;
        } else {
            day_number = i - first_weekday - month_days + 1;
            cell_month = month == 12 ? 1 : month + 1;
        }
        selected = in_month && day_number == selected_day;
        snprintf(day, sizeof(day), "%d", day_number);
        if (selected) {
            gfx_fill_rect(fb, x + 1, y + 1, cell_w - 1, cell_h - 1, GFX_BLACK);
        }
        font_draw_text_aligned_builtin(18, fb, x, y + 6, cell_w, day, FONT_ALIGN_CENTER, selected ? GFX_WHITE : GFX_BLACK);
        font_draw_text_aligned_builtin(12, fb, x + 2, y + 29, cell_w - 4, calendar_lunar_label(cell_month, day_number), FONT_ALIGN_CENTER, selected ? GFX_WHITE : GFX_BLACK);
    }

    snprintf(solar_date, sizeof(solar_date), "%d年%d月%d日 %s", year, month, selected_day, ui_weekday_name(selected_tm.tm_wday));
    gfx_draw_rounded_rect_thick(fb, 12, 424, 456, 332, 8, 1, GFX_BLACK);
    gfx_fill_rect(fb, 230, 440, 1, 44, GFX_BLACK);
    calendar_draw_sun(fb, 39, 463);
    font_draw_text_builtin(16, fb, 65, 443, "阳历", GFX_BLACK);
    font_draw_text_builtin(14, fb, 65, 468, solar_date, GFX_BLACK);
    calendar_draw_moon(fb, 251, 463);
    font_draw_text_builtin(16, fb, 277, 443, "农历", GFX_BLACK);
    font_draw_text_builtin(14, fb, 277, 468, "农历 --", GFX_BLACK);

    gfx_fill_rect(fb, 13, 504, 454, 1, GFX_BLACK);
    ui_draw_circle(fb, 33, 529, 8, 1, GFX_BLACK);
    font_draw_text_aligned_builtin(16, fb, 26, 521, 16, "宜", FONT_ALIGN_CENTER, GFX_BLACK);
    font_draw_text_builtin(15, fb, 56, 519, "读书 学习 写作 订计划 旅行 散步", GFX_BLACK);
    ui_draw_circle(fb, 33, 562, 8, 1, GFX_BLACK);
    font_draw_text_aligned_builtin(16, fb, 26, 554, 16, "忌", FONT_ALIGN_CENTER, GFX_BLACK);
    font_draw_text_builtin(15, fb, 56, 552, "搬家 动土 嫁娶 安葬 诉讼 争吵", GFX_BLACK);

    gfx_fill_rect(fb, 13, 586, 454, 1, GFX_BLACK);
    calendar_draw_calendar_icon(fb, 28, 600);
    font_draw_text_builtin(18, fb, 62, 603, "今日事件", GFX_BLACK);
    gfx_fill_rect(fb, 28, 638, 420, 1, GFX_BLACK);
    calendar_draw_checkbox(fb, 31, 652);
    font_draw_text_builtin(14, fb, 53, 648, "09:00–10:30 读书计划：《时间简史》第三章", GFX_BLACK);
    calendar_draw_bookmark(fb, 432, 648);
    for (int x = 28; x < 448; x += 8) {
        gfx_fill_rect(fb, x, 674, 4, 1, GFX_BLACK);
    }
    calendar_draw_checkbox(fb, 31, 685);
    font_draw_text_builtin(14, fb, 53, 681, "19:30–20:30 英语复习：Unit 5 词汇与语法", GFX_BLACK);
    calendar_draw_bookmark(fb, 432, 681);

}
