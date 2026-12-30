#ifndef READING_POSITION_H
#define READING_POSITION_H

#include "app/app_state.h"
#include <stddef.h>

void reading_history_init(const char *directory);
int reading_backup(const reading_record_t *r);
void reading_import_legacy(uint32_t id, int page, int bookmark);
int reading_encode(const reading_record_t *record, char *buffer, size_t size);
int reading_decode(reading_record_t *record, const char *buffer);
int reading_select(app_state_t *app, int book);
void reading_move(app_state_t *app, int page);
void reading_resume(app_state_t *app);
int reading_mark_page(const app_state_t *app, int index);
int reading_current_mark(const app_state_t *app);
void reading_toggle_mark(app_state_t *app);
void reading_remove_mark(app_state_t *app, int index);
void reading_complete_simulator_work(app_state_t *app);

#endif
