#include "app/shelf.h"
#include "app/reader_library.h"
#include "platform/file_commit.h"
#include "platform/storage_io.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif

typedef struct {
    uint32_t id, sequence, imported;
    int64_t last;
    int favorite, percent;
} shelf_item_t;

static shelf_item_t *items;
static int *order;
static int by_id(const void *a,const void *b) {
    uint32_t x=items[*(const int *)a].id,y=items[*(const int *)b].id;
    return (x>y)-(x<y);
}
static int find_id(uint32_t id) {
    int lo=0,hi=reader_library_shelf_count();
    while (lo<hi) {
        int mid=lo+(hi-lo)/2;
        if (items[order[mid]].id==id) return order[mid];
        if (items[order[mid]].id<id) lo=mid+1;
        else hi=mid;
    }
    return -1;
}
static int size, visible, sort_mode, auto_resume;
static uint32_t sequence, imported;
static const char *directory;
static char path[256];

void shelf_init(const char *base) {
    directory = base;
    if (base && snprintf(path, sizeof(path), "%s/shelf.dat", base) >= (int)sizeof(path))
        directory = NULL;
}

static int persist(void) {
    if (!directory) return 0;
    storage_io_lock(STORAGE_IO_FOREGROUND);
    (void)mkdir(directory, 0777);
    file_commit_t tx;
    int result = -1;
    if (!file_commit_begin(&tx, path)) {
        int ok = fprintf(tx.file, "SHELF1 %d\n", auto_resume) > 0;
        for (int i = 0; ok && i < size; i++) {
            const shelf_item_t *m = &items[i];
            ok = fprintf(tx.file, "%08" PRIx32 " %" PRIu32 " %" PRIu32 " %" PRId64 " %d %d\n",
                         m->id, m->sequence, m->imported, m->last, m->favorite, m->percent) > 0;
        }
        if (ok) result = file_commit_finish(&tx);
        else file_commit_abort(&tx);
    }
    if (!result) {
        char log[272];
        snprintf(log,sizeof(log),"%s/shelf.log",directory);
        (void)remove(log);
    }
    storage_io_unlock();
    return result;
}

static int valid(int book) {
    return book >= 0 && book < size && items[book].id == reader_library_book_id(book);
}

int shelf_count(void) { return size == reader_library_shelf_count() ? visible : reader_library_shelf_count(); }
int shelf_book(int row) {
    if (row < 0 || row >= shelf_count()) return -1;
    return size == reader_library_shelf_count() ? order[row] : row;
}
int shelf_latest(void) {
    int latest = -1;
    for (int i = 0; i < size; i++)
        if (items[i].sequence && (latest < 0 || items[i].sequence > items[latest].sequence)) latest = i;
    return latest;
}
int shelf_favorite(int book) { return valid(book) && items[book].favorite; }
int shelf_started(int book) { return valid(book) && items[book].sequence; }
int shelf_percent(int book) { return valid(book) ? items[book].percent : 0; }
int64_t shelf_last_time(int book) { return valid(book) ? items[book].last : 0; }
int shelf_auto_resume(void) { return auto_resume; }

static int compare(const void *left, const void *right) {
    int a = *(const int *)left, b = *(const int *)right;
    int64_t x = 0, y = 0;
    switch (sort_mode) {
        case SORT_RECENT: x = items[a].sequence; y = items[b].sequence; break;
        case SORT_IMPORT:
            x = items[a].imported;
            y = items[b].imported;
            if (x == y) {
                x = reader_library_modified(a);
                y = reader_library_modified(b);
            }
            break;
        case SORT_PROGRESS: x = items[a].percent; y = items[b].percent; break;
        case SORT_REVERSE: return b - a;
        default: break;
    }
    return x == y ? a - b : (x > y ? -1 : 1);
}

void shelf_reload(void) {
    free(items);
    free(order);
    size = visible = reader_library_shelf_count();
    auto_resume = 0;
    sequence = imported = 0;
#ifdef ESP_PLATFORM
    items = heap_caps_calloc(size, sizeof(*items), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    order = heap_caps_calloc(size, sizeof(*order), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    items = calloc(size, sizeof(*items));
    order = calloc(size, sizeof(*order));
#endif
    if (!items || !order) { size = visible = 0; return; }
    for (int i = 0; i < size; i++) {
        items[i].id = reader_library_book_id(i);
        order[i] = i;
    }
    if (!directory) return;
    qsort(order,size,sizeof(*order),by_id);
    storage_io_lock(STORAGE_IO_BACKGROUND);
    (void)file_commit_recover(path);
    FILE *file = fopen(path, "rb");
    if (file) {
        shelf_item_t m;
        if (fscanf(file, "SHELF1 %d", &auto_resume) == 1) {
            while (fscanf(file, "%" SCNx32 " %" SCNu32 " %" SCNu32 " %" SCNd64 " %d %d",
                          &m.id, &m.sequence, &m.imported, &m.last, &m.favorite, &m.percent) == 6) {
                if (m.percent < 0 || m.percent > 100) continue;
                int i=find_id(m.id);
                if (i>=0) {
                    items[i] = m;
                    if (m.sequence > sequence) sequence = m.sequence;
                    if (m.imported > imported) imported = m.imported;
                }
            }
        }
        fclose(file);
    }
    storage_io_unlock();
    char log[272];
    snprintf(log,sizeof(log),"%s/shelf.log",directory);
    storage_io_lock(STORAGE_IO_BACKGROUND);
    FILE *delta=fopen(log,"rb");
    if (delta) {
        shelf_item_t m;
        while (fread(&m,sizeof(m),1,delta)==1) {
            int i=find_id(m.id);
            if (i<0 || m.percent<0 || m.percent>100 || m.sequence==UINT32_MAX) continue;
            items[i]=m;
            if (sequence<m.sequence) sequence=m.sequence;
        }
        fclose(delta);
    }
    storage_io_unlock();
    int added = 0;
    for (int i = 0; i < size; i++) {
        order[i]=i;
        if (!items[i].imported) {
            items[i].imported = imported + 1;
            added = 1;
        }
    }
    if (added) (void)persist();
}

const char *shelf_folder(int book) {
    static char folder[256];
    const char *base=reader_library_relative_path(book);
    const char *last=strrchr(base,'/');
    if (last && last>base && last-base<256)
        snprintf(folder,sizeof(folder),"%.*s",(int)(last-base),base);
    else folder[0]=0;
    return folder;
}

static void next_folder(app_state_t *a) {
    char next[256]="";
    for (int i=0;i<size;i++) {
        const char *p=shelf_folder(i);
        if (strcmp(p,a->shelf_folder)>0 && (!*next || strcmp(p,next)<0)) strcpy(next,p);
    }
    strcpy(a->shelf_folder,next);
}

static int matches(int i, int filter) {
    const shelf_item_t *m = items + i;
    switch (filter) {
        case SHELF_RECENT: return m->sequence != 0;
        case SHELF_FAVORITES: return m->favorite;
        case SHELF_NEW: return !m->sequence;
        case SHELF_READING: return m->sequence && m->percent < 100;
        case SHELF_FINISHED: return m->percent == 100;
        case SHELF_TXT: return !strcmp(reader_library_book(i)->file_type, "TXT");
        case SHELF_EPUB: return !strcmp(reader_library_book(i)->file_type, "EPUB");
        default: return 1;
    }
}

void shelf_rebuild(app_state_t *app, int selected_book) {
    if (size != reader_library_shelf_count()) return;
    visible = 0;
    for (int i = 0; i < size; i++)
        if (matches(i,app->shelf_filter) && (!*app->shelf_folder ||
            !strcmp(app->shelf_folder,shelf_folder(i)))) order[visible++]=i;
    sort_mode = app->shelf_filter == SHELF_RECENT ? SORT_RECENT : app->shelf_sort;
    if (visible > 1 && sort_mode != SORT_NAME) qsort(order, visible, sizeof(*order), compare);
    if (app->shelf_filter == SHELF_RECENT && visible > 10) visible = 10;
    app->bookshelf_selection = 0;
    for (int i = 0; i < visible; i++)
        if (order[i] == selected_book) app->bookshelf_selection = i;
}

int shelf_change(app_state_t *app) {
    int book = shelf_book(app->bookshelf_selection);
    int row = app->shelf_menu_row;
    if ((row==0 || row==4 || row==6) && !valid(book)) return -1;
    if (row==5) next_folder(app);
    if (row==6) {
        shelf_item_t *m=items+book;
        shelf_item_t old=*m;
        if (m->percent==100) { m->sequence=0; m->percent=0; }
        else if (!m->sequence) { m->sequence=++sequence; m->percent=0; }
        else m->percent=100;
        if (persist()) { *m=old; return -1; }
    }
    if (row == 0) items[book].favorite ^= 1;
    if (row == 1) app->shelf_sort = (app->shelf_sort + 1) % SHELF_SORTS;
    if (row == 2) app->shelf_filter = (app->shelf_filter + 1) % SHELF_FILTERS;
    if (row == 3) auto_resume ^= 1;
    if ((row == 0 || row == 3) && persist()) {
        if (row == 0) items[book].favorite ^= 1;
        else auto_resume ^= 1;
        return -1;
    }
    shelf_rebuild(app, row == 0 || row==6 ? book : -1);
    app->shelf_revision++;
    return 0;
}

void shelf_restore_active(const app_state_t *app) {
    int i = app->current_book;
    if (!valid(i) || !app->reading.id || items[i].id != app->reading.id) return;
    if (!items[i].sequence) items[i].sequence = ++sequence;
    int pages = reader_library_page_count(i);
    if (pages && reader_library_book_layout_complete(i) && !app->reader_resume_pending)
        items[i].percent = (int)(((int64_t)app->reader_page + 1) * 100 / pages);
}

static void record_delta(int i) {
    if (!directory) return;
    char log[272];
    snprintf(log,sizeof(log),"%s/shelf.log",directory);
    storage_io_lock(STORAGE_IO_FOREGROUND);
    FILE *file=fopen(log,"ab");
    int ok=0;
    if (file) {
        ok=!fseek(file,0,SEEK_END) && ftell(file)>=0 &&
            ftell(file)%(long)sizeof(*items)==0 && ftell(file)<262144 &&
            fwrite(items+i,sizeof(*items),1,file)==1;
        if (fclose(file)) ok=0;
    }
    storage_io_unlock();
    if (!ok) (void)persist();
}

void shelf_record(const app_state_t *app, int opening) {
    int i = app->current_book;
    if (!valid(i)) return;
    shelf_restore_active(app);
    if (opening) items[i].sequence = ++sequence;
    time_t now = time(NULL);
    if (now > 1577836800) items[i].last = now;
    record_delta(i);
}
