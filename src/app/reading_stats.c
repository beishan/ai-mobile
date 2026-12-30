#include "app/reading_stats.h"
#include "platform/file_commit.h"
#include "platform/storage_io.h"
#include <inttypes.h>
#include <string.h>
#include <sys/stat.h>

#include <stdlib.h>
#ifdef ESP_PLATFORM
#include "esp_timer.h"
#endif

static reading_stats_t stats;
static day_activity_t days[30];
static book_activity_t *books;
static unsigned count, capacity;
static uint32_t selected;
static int paused;

int reading_goal(int index) {
    const int minutes[] = {30,45,60,15};
    return minutes[index & 3];
}

void reading_stats_select(uint32_t book) { selected = book; }

static book_activity_t *find_book(uint32_t id, int create) {
    if (!id) return NULL;
    for (unsigned i=0;i<count;i++) if (books[i].id == id) return &books[i];
    if (!create || count >= 65536) return NULL;
    if (count == capacity) {
        unsigned next = capacity ? capacity*2 : 16;
        book_activity_t *items = realloc(books, next*sizeof(*books));
        if (!items) return NULL;
        books = items;
        capacity = next;
    }
    books[count] = (book_activity_t){.id=id};
    return &books[count++];
}

book_activity_t reading_stats_book(uint32_t book) {
    book_activity_t *entry = find_book(book,0);
    return entry ? *entry : (book_activity_t){0};
}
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

static day_activity_t *get_day(int day) {
    day_activity_t *e = &days[day%30];
    if (e->day != day) *e = (day_activity_t){.day=day};
    return e;
}

day_activity_t reading_stats_day(time_t now, int ago) {
    if (ago<0 || ago>=30) return (day_activity_t){0};
    int day = local_day(now) - ago;
    return day>0 && days[day%30].day==day ?
        days[day%30] : (day_activity_t){0};
}

void reading_stats_battery(time_t now, int mv, int percent) {
    int day = local_day(now);
    if (!day || mv<=0 || percent<0 || percent>100) return;
    day_activity_t *e = get_day(day);
    if (mv != e->mv || percent != e->percent) {
        e->mv = mv;
        e->percent = percent;
        dirty = 1;
    }
}

void reading_stats_init(const char *directory) {
    free(books);
    books = NULL;
    selected = count = capacity = paused = 0;
    memset(days,0,sizeof(days));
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
        char line[124];
        if (stats.last_day) get_day(stats.last_day)->seconds = stats.today;
        while (fgets(line,sizeof(line),f)) {
            day_activity_t d;
            book_activity_t b;
            if (sscanf(line,"D %d %d %d %" SCNu32,&d.day,&d.mv,&d.percent,&d.seconds)==4 &&
                d.day>0 && d.day<4000000 && d.percent>=0 && d.percent<=100 && d.seconds<=86400)
                *get_day(d.day)=d;
            if (sscanf(line,"B %" SCNu32 " %" SCNu32 " %" SCNu32,&b.id,&b.seconds,&b.pages)==3) {
                book_activity_t *item = find_book(b.id,1);
                if (item) *item=b;
            }
        }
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
                    stats.seconds, stats.today, stats.pages, stats.streak, stats.last_day) > 0) {
            for (int i=0;i<30;i++) if (days[i].day)
                fprintf(tx.file,"D %d %d %d %" PRIu32 "\n",days[i].day,days[i].mv,days[i].percent,days[i].seconds);
            for (unsigned i=0;i<count;i++)
                fprintf(tx.file,"B %" PRIu32 " %" PRIu32 " %" PRIu32 "\n",books[i].id,books[i].seconds,books[i].pages);
            if (!ferror(tx.file)) rc = file_commit_finish(&tx);
        }
        if (rc && tx.file) file_commit_abort(&tx);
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
        get_day(day)->seconds += seconds;
    }
    book_activity_t *entry = find_book(selected,1);
    if (entry) { entry->seconds += seconds; entry->pages += pages; }
    stats.seconds += seconds;
    stats.pages += pages;
    dirty = 1;
    unsaved += seconds + pages;
}

void reading_stats_tick(time_t now, int reading, int activity, unsigned pages) {
    /* Elapsed time uses the monotonic clock on hardware, even across NTP corrections. */
#ifdef ESP_PLATFORM
    time_t tick = 1 + esp_timer_get_time()/1000000;
#else
    time_t tick = now;
#endif
    if (previous && tick > previous && tick - previous <= 3600) {
        for (time_t t = previous; t < tick && t < active_until; ++t)
            record_activity(now-(tick-t), 1, 0);
    }
    if (pages) record_activity(now, 0, pages);
    if (activity) paused = 0;
    if (!reading && !activity && active_until) paused = 1;
    if (tick < previous || !reading) active_until = 0;
    if (reading && !paused && (activity || !active_until)) active_until = tick + 120;
    previous = tick;
    if (unsaved >= 60 || (!reading && unsaved)) (void)reading_stats_save();
}
