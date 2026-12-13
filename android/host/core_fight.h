/* Host-independent placement policy. Frequencies are kHz; time is monotonic ns. */
#ifndef BIOSHOCK_CORE_FIGHT_H
#define BIOSHOCK_CORE_FIGHT_H
#include <stddef.h>
#include <stdint.h>
#define CORE_FIGHT_LIMIT 30
#define CORE_FIGHT_WINDOW_NS UINT64_C(10000000000)
#define CORE_POOL_PAUSE_NS UINT64_C(5000000000)
typedef struct {
    long capacity, max_freq, scaling_max_freq;
    int online;
} core_cpu;
typedef struct {
    uint64_t at[CORE_FIGHT_LIMIT];
    unsigned next, count;
    int sticky;
} core_fight;
/* Returns true once learned, including subsequent calls. */
int core_fight_note(core_fight *watch, uint64_t now);
/* Writes one byte per CPU, returns selected count. Missing allowed clock uses max_freq.
 * Known capacities identify kinds; partially unknown CPUs are excluded.
 * Only when all capacities are missing do hardware maximum frequencies identify kinds. */
size_t core_pool_select(const core_cpu *cpus, size_t count, unsigned char *selected);
/* The launcher option PORT_OPTION_CORE_FIGHT (off | auto | pool; default auto on HyperOS, off elsewhere)
 * under the QA switches of perf-flags.env: VOID_GUEST_CORE_FIGHT=0 disables (it also overrides force),
 * any other non-empty value enables detection; VOID_GUEST_CORE_POOL=1 forces the pool (and enables
 * detection unless disabled), =0 keeps the option's pool choice from forcing. A missing option (a start
 * outside the launcher, an older launcher) means off. Returns whether detection is on; *forced is set. */
int core_fight_mode(const char *option, const char *fight, const char *force, int *forced);
#endif
