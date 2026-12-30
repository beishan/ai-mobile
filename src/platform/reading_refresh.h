#ifndef READING_REFRESH_H
#define READING_REFRESH_H
#include "platform/epd_panel.h"

/* Count limits complement the area budget, which may force an earlier full refresh. */
static inline int reading_refresh_limit(int mode) {
#if EPD_NATIVE_PORTRAIT
    static const int limits[] = {5, 10, 20};
#else
    static const int limits[] = {5, 12, 24};
#endif
    return limits[mode >= 0 && mode < 3 ? mode : 1];
}
#endif
