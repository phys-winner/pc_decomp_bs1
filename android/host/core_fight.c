#include "core_fight.h"
#include <string.h>
int core_fight_mode(const char *option, const char *fight, const char *force, int *forced)
{
    int qa_force = force && *force == '1';
    int pool = option && !strcmp(option, "pool");
    int enabled;
    if (fight && *fight) enabled = *fight != '0';
    else enabled = qa_force || pool || (option && (!strcmp(option, "auto") || !strcmp(option, "1")));
    *forced = enabled && (force && *force ? qa_force : pool);
    return enabled;
}
int core_fight_note(core_fight *w, uint64_t now)
{
    if (w->sticky) return 1;
    w->at[w->next] = now;
    w->next = (w->next + 1) % CORE_FIGHT_LIMIT;
    if (w->count < CORE_FIGHT_LIMIT) ++w->count;
    if (w->count == CORE_FIGHT_LIMIT && now >= w->at[w->next] &&
        now - w->at[w->next] <= CORE_FIGHT_WINDOW_NS) w->sticky = 1;
    return w->sticky;
}
size_t core_pool_select(const core_cpu *cpus, size_t count, unsigned char *selected)
{
    int capacity = 0;
    for (size_t i = 0; i < count; ++i) if (cpus[i].capacity > 0) capacity = 1;
    long low = 0, high = 0, best = 0;
    for (size_t i = 0; i < count; ++i) {
        long kind = capacity ? cpus[i].capacity : cpus[i].max_freq;
        if (kind > 0 && (!low || kind < low)) low = kind;
        if (kind > high) high = kind;
    }
    for (size_t i = 0; i < count; ++i) {
        long kind = capacity ? cpus[i].capacity : cpus[i].max_freq;
        long freq = cpus[i].scaling_max_freq > 0 ? cpus[i].scaling_max_freq : cpus[i].max_freq;
        if (cpus[i].online && cpus[i].max_freq > 0 && (kind > 0 && (kind > low || low == high)) && freq > best) best = freq;
    }
    size_t n = 0;
    for (size_t i = 0; i < count; ++i) {
        long kind = capacity ? cpus[i].capacity : cpus[i].max_freq;
        long freq = cpus[i].scaling_max_freq > 0 ? cpus[i].scaling_max_freq : cpus[i].max_freq;
        selected[i] = best > 0 && cpus[i].online && cpus[i].max_freq > 0 &&
            (kind > 0 && (kind > low || low == high)) && (int64_t)freq * 100 >= (int64_t)best * 70;
        n += selected[i];
    }
    return n;
}
