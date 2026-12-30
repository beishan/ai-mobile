#ifndef READING_STATS_H
#define READING_STATS_H
#include <stdint.h>
#include <time.h>

typedef struct {
    uint32_t seconds, today, pages, streak;
    int last_day;
} reading_stats_t;

typedef struct { uint32_t id, seconds, pages; } book_activity_t;
typedef struct { int day, mv, percent; uint32_t seconds; } day_activity_t;
void reading_stats_select(uint32_t book);
book_activity_t reading_stats_book(uint32_t book);
day_activity_t reading_stats_day(time_t now, int ago);
void reading_stats_battery(time_t now, int mv, int percent);
int reading_goal(int index);
void reading_stats_init(const char *directory);
void reading_stats_tick(time_t now, int reading, int activity, unsigned pages);
reading_stats_t reading_stats_get(time_t now);
int reading_stats_save(void);
#endif
