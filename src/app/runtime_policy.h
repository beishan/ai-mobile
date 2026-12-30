#ifndef APP_RUNTIME_POLICY_H
#define APP_RUNTIME_POLICY_H

#include "app/app_persistence.h"

#define WEATHER_RETRY_US (5LL * 60 * 1000000)

typedef struct {
    int64_t deadline_us;
    int64_t retry_after_us;
} weather_wait_t;

static inline int weather_can_schedule(const weather_wait_t *wait, int64_t now_us) {
    return !wait->deadline_us && now_us >= wait->retry_after_us;
}

static inline int weather_wait_expire(weather_wait_t *wait, int64_t now_us) {
    if (!wait->deadline_us || now_us < wait->deadline_us) return 0;
    wait->deadline_us = 0;
    wait->retry_after_us = now_us + WEATHER_RETRY_US;
    return 1;
}

/* Protect queue operations with the queue mutex. Only the writer holding
 * the storage mutex may take a snapshot or return it after a failed write. */
typedef struct {
    app_persisted_state_t latest;
    int pending;
    int backup;
} app_save_queue_t;

static inline void app_save_submit(app_save_queue_t *queue,
                                   const app_persisted_state_t *snapshot, int backup) {
    queue->latest = *snapshot;
    queue->pending = 1;
    queue->backup |= backup;
}

static inline int app_save_take(app_save_queue_t *queue,
                                app_persisted_state_t *snapshot, int *backup) {
    if (!queue->pending) return 0;
    *snapshot = queue->latest;
    *backup = queue->backup;
    queue->pending = queue->backup = 0;
    return 1;
}

static inline void app_save_retry(app_save_queue_t *queue, int backup) {
    /* A newer submission during I/O already replaced latest. */
    queue->pending = 1;
    queue->backup |= backup;
}

#endif
