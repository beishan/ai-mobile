#ifndef APP_SHELF_H
#define APP_SHELF_H
#include "app/app_state.h"

enum { SHELF_ALL, SHELF_RECENT, SHELF_FAVORITES, SHELF_NEW, SHELF_READING,
       SHELF_FINISHED, SHELF_TXT, SHELF_EPUB, SHELF_FILTERS };
enum { SORT_NAME, SORT_REVERSE, SORT_RECENT, SORT_IMPORT, SORT_PROGRESS, SHELF_SORTS };

void shelf_init(const char *directory);
void shelf_reload(void);
void shelf_rebuild(app_state_t *app, int selected_book);
const char *shelf_folder(int book);
int shelf_count(void);
int shelf_book(int row);
int shelf_latest(void);
int shelf_favorite(int book);
int shelf_started(int book);
int shelf_percent(int book);
int64_t shelf_last_time(int book);
int shelf_auto_resume(void);
int shelf_change(app_state_t *app);
void shelf_record(const app_state_t *app, int opening);
void shelf_restore_active(const app_state_t *app);

#endif
