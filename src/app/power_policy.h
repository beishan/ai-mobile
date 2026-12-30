#ifndef APP_POWER_POLICY_H
#define APP_POWER_POLICY_H

#include "app/app_state.h"
#include <stddef.h>

#define POWER_IDLE_SLEEP_MS 30000
#define POWER_READER_CLOCK_MINUTES 10
#define POWER_LOW_BATTERY_CLOCK_MINUTES 30
#define POWER_LOW_BATTERY_PERCENT 15

static inline int app_low_battery(const app_state_t *app) {
    return app != NULL && app->battery_valid &&
           app->battery_percent <= POWER_LOW_BATTERY_PERCENT;
}

static inline int clock_refresh_due(const app_state_t *app, long long minute) {
    int interval;
    if (app == NULL || minute < 0) return 0;
    if (!app->power_saving_enabled) return 1;
    if (app->page == APP_PAGE_HOME || app->page == APP_PAGE_WEATHER ||
        app->page == APP_PAGE_CALENDAR || app->page == APP_PAGE_SETTINGS ||
        app->page == APP_PAGE_WIFI_SETUP) return 1;
    interval = app_low_battery(app) ? POWER_LOW_BATTERY_CLOCK_MINUTES
                                    : POWER_READER_CLOCK_MINUTES;
    return minute % interval == 0;
}

static inline int app_display_energy_level(const app_state_t *app) {
    return app->power_saving_enabled ? (app_low_battery(app) ? 2 : 1) : 0;
}

#endif
