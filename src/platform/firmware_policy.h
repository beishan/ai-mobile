#ifndef FIRMWARE_POLICY_H
#define FIRMWARE_POLICY_H
#include <string.h>

static inline int firmware_power_allowed(int valid, int percent) {
    return valid && percent >= 30 && percent <= 100;
}

/* Require a strictly newer numeric release and the same display target. */
static inline int firmware_upgrade_allowed(const char *current, const char *candidate) {
    int comparison = 0;
    for (int i = 0; i < 3; i++) {
        unsigned a = 0, b = 0;
        if (*current < '0' || *current > '9' || *candidate < '0' || *candidate > '9') return 0;
        while (*current >= '0' && *current <= '9') {
            if (a > 9999) return 0;
            a = a*10 + (*current++ - '0');
        }
        while (*candidate >= '0' && *candidate <= '9') {
            if (b > 9999) return 0;
            b = b*10 + (*candidate++ - '0');
        }
        if (!comparison) comparison = (b > a) - (b < a);
        if (i < 2 && (*current++ != '.' || *candidate++ != '.')) return 0;
    }
    return comparison > 0 && *current == '-' && current[1] && !strcmp(current, candidate);
}
#endif
