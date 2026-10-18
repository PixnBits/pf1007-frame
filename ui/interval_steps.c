#include "interval_steps.h"

static const int g_steps[] = {
    5, 10, 30, 60, 300, 900, 1800, 3600, 10800, 21600, 43200, 86400
};
static const char *const g_lbl[] = {
    "5 s", "10 s", "30 s", "1 minute", "5 minutes", "15 minutes",
    "30 minutes", "1 hour", "3 hours", "6 hours", "12 hours", "1 day"
};

int pf_interval_count(void) { return (int)(sizeof g_steps / sizeof g_steps[0]); }

int pf_interval_at(int index) {
    if (index < 0 || index >= pf_interval_count()) return g_steps[0];
    return g_steps[index];
}

const char *pf_interval_label(int index) {
    if (index < 0 || index >= pf_interval_count()) return g_lbl[0];
    return g_lbl[index];
}

int pf_interval_index(int seconds) {
    int i, best = 0, best_d = 0x7fffffff;
    int n = pf_interval_count();
    for (i = 0; i < n; i++) {
        int d = seconds - g_steps[i];
        if (d < 0) d = -d;
        if (d < best_d) {
            best_d = d;
            best = i;
        }
    }
    return best;
}

int pf_interval_at_end(int seconds, int dir) {
    int i = pf_interval_index(seconds);
    if (dir < 0) return i == 0;
    return i == pf_interval_count() - 1;
}
