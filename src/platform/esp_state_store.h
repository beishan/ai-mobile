#ifndef ESP_STATE_STORE_H
#define ESP_STATE_STORE_H

#include "app/app_state.h"

/* The main task owns the live state. Only captured snapshots cross tasks. */
void esp_store_restore(app_state_t *app, int sd_mounted);
int esp_store_start(int sd_mounted);
int esp_store_changed(const app_state_t *previous, const app_state_t *current);
void esp_store_schedule(const app_state_t *app);
int esp_store_save_now(const app_state_t *app);
int esp_store_flush(void);

/* Preserve IDs while the indexer replaces library slots. */
void esp_store_begin_reindex(const app_state_t *app);
void esp_store_cancel_reindex(void);
void esp_store_finish_reindex(app_state_t *app);

#endif
