#ifndef D10_CYCLES_H
#define D10_CYCLES_H
#include <stdint.h>

typedef struct {
    uint64_t first, last, cooldown;
    unsigned wakes, on, started;
} Gesture;

static int transition(Gesture *g, unsigned on, uint64_t tick) {
    if (on == g->on)
        return 0;
    g->on = on;
    if (tick < g->cooldown)
        return 0;
    if (tick - g->first > 432000000ULL || tick - g->last < 4320000ULL) {
        g->started = 0;
        g->wakes = 0;
    }
    g->last = tick;
    if (!on && !g->started) {
        g->first = tick;
        g->started = 1;
    }
    if (on && g->started && ++g->wakes == 5) {
        g->cooldown = tick + 1440000000ULL;
        g->started = g->wakes = 0;
        return 1;
    }
    return 0;
}
#endif
