#ifndef READING_STATS_H
#define READING_STATS_H
#include <stdint.h>
#include <time.h>

typedef struct {
    uint32_t seconds, today, pages, streak;
    int last_day;
} reading_stats_t;

void reading_stats_init(const char *directory);
void reading_stats_tick(time_t now, int reading, int activity, unsigned pages);
reading_stats_t reading_stats_get(time_t now);
int reading_stats_save(void);
#endif
