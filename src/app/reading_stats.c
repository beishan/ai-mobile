#include "app/reading_stats.h"
#include "platform/file_commit.h"
#include "platform/storage_io.h"
#include <inttypes.h>
#include <string.h>
#include <sys/stat.h>

static reading_stats_t stats;
static char path[320];
static time_t previous, active_until;
static int dirty;
static unsigned unsaved;

static int local_day(time_t now) {
    struct tm t;
#ifdef ESP_PLATFORM
    if (!localtime_r(&now, &t)) return 0;
#else
    struct tm *p = localtime(&now);
    if (!p) return 0;
    t = *p;
#endif
    int y = t.tm_year + 1899;
    if (y < 2019 || y > 9998) return 0;
    return 365 * y + y / 4 - y / 100 + y / 400 + t.tm_yday;
}

void reading_stats_init(const char *directory) {
    stats = (reading_stats_t){0};
    previous = active_until = dirty = unsaved = 0;
    path[0] = 0;
    if (!directory) return;
    if (snprintf(path, sizeof(path), "%s/activity.dat", directory) >= (int)sizeof(path)) {
        path[0] = 0;
        return;
    }
    storage_io_lock(STORAGE_IO_FOREGROUND);
    (void)mkdir(directory, 0777);
    (void)file_commit_recover(path);
    FILE *f = fopen(path, "r");
    if (f) {
        reading_stats_t s;
        if (fscanf(f, "ACT1 %" SCNu32 " %" SCNu32 " %" SCNu32 " %" SCNu32 " %d",
                   &s.seconds, &s.today, &s.pages, &s.streak, &s.last_day) == 5 &&
            s.today <= s.seconds && s.last_day >= 0 && s.last_day < 4000000) stats = s;
        fclose(f);
    }
    storage_io_unlock();
}

int reading_stats_save(void) {
    if (!path[0] || !dirty) return 0;
    file_commit_t tx;
    int rc = -1;
    storage_io_lock(STORAGE_IO_FOREGROUND);
    if (!file_commit_begin(&tx, path)) {
        if (fprintf(tx.file, "ACT1 %" PRIu32 " %" PRIu32 " %" PRIu32 " %" PRIu32 " %d\n",
                    stats.seconds, stats.today, stats.pages, stats.streak, stats.last_day) > 0)
            rc = file_commit_finish(&tx);
        else file_commit_abort(&tx);
    }
    storage_io_unlock();
    if (!rc) dirty = 0;
    unsaved = 0;
    return rc;
}

reading_stats_t reading_stats_get(time_t now) {
    reading_stats_t s = stats;
    int day = local_day(now);
    if (day != s.last_day) s.today = 0;
    if (day > s.last_day + 1) s.streak = 0;
    return s;
}

static void record_activity(time_t now, unsigned seconds, unsigned pages) {
    int day = local_day(now);
    if (day && day >= stats.last_day) {
        if (day != stats.last_day) {
            stats.streak = day == stats.last_day + 1 ? stats.streak + 1 : 1;
            stats.today = 0;
            stats.last_day = day;
        }
        stats.today += seconds;
    }
    stats.seconds += seconds;
    stats.pages += pages;
    dirty = 1;
    unsaved += seconds + pages;
}

void reading_stats_tick(time_t now, int reading, int activity, unsigned pages) {
    /* Ignore clock jumps and sleeping intervals. Charge each second to its local day. */
    if (previous && now > previous && now - previous <= 3600) {
        for (time_t t = previous; t < now && t < active_until; ++t)
            record_activity(t, 1, 0);
    }
    if (pages) record_activity(now, 0, pages);
    if (now < previous || !reading) active_until = 0;
    if (reading && (activity || !active_until)) active_until = now + 120;
    previous = now;
    if (unsaved >= 60 || (!reading && unsaved)) (void)reading_stats_save();
}
