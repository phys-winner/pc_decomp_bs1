/* Deterministic game-thread clock. The worker may finish out of order. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static struct { uint32_t priority, priority_done, workers, threads[2], stop; } warm;
static int warm_running, enabled, override, loans, scenario;
static uint64_t epoch, now;
static int r10_env_int(const char *name, int fallback, int low, int high)
{
    assert(low == 0 && high == 1);
    if (!strcmp(name, "PORT_OPTION_SHADER_PRELOAD")) return enabled < 0 ? fallback : enabled;
    assert(!strcmp(name, "BIOSHOCK_R10_PRELOAD"));
    return override < 0 ? fallback : override;
}
static uint64_t void_audio_pause_state(void) { return epoch; }
static uint64_t r10_now_ns(void) { return now; }
static void void_machine_lend_begin(void) { assert(!loans++); }
static void void_machine_lend_end(void) { assert(!--loans); }
static void usleep(unsigned us)
{
    assert(loans == 1);
    now += 1000ull * us;
    if (scenario == 1 && now >= 6000000) ++warm.priority_done;
    if (scenario == 2) ++epoch;
    if (scenario == 3) warm_running = 0;
}
#define R10_LOG(...) ((void)0)
typedef int VkResult, r10_device;
enum { VK_NULL_HANDLE, VK_ERROR_OUT_OF_HOST_MEMORY, VK_ERROR_OUT_OF_DEVICE_MEMORY };
static int warm_memory_low, pipeline_cache, device, waited, saved, destroyed;
static uint32_t warm_processed, warm_total, pipelines_since_save, joined;
static char pipeline_cache_path[16];
static void pthread_join(uint32_t id, void *p) { assert(warm.stop && !p && ++joined == id); }
static void r10_pack_mask_totals(void) {}
static void learned_close(void) { assert(joined == 2); }
static void pipe_shutdown(void) { assert(!warm.workers && !warm_running && !warm_processed && !warm_total); }
static void save_pipeline_cache_wait(void) { ++waited; }
static void save_pipeline_cache(void) { assert(waited && pipeline_cache); ++saved; }
static void vkDestroyPipelineCache(int d, int cache, void *p) { assert(saved && d == device && cache && !p); ++destroyed; }
#include "preload.inc"

int main(void)
{
    warm.priority = 2;
    warm_running = 1;
    enabled = override = -1; /* No launcher value or override: wait by default. */
    scenario = 1;
    warm_wait_priority();
    assert(now == 8000000 && warm.priority_done == 2 && !loans);
    now = warm.priority_done = 0;
    enabled = 0; /* A saved off switch must win over the default. */
    warm_wait_priority();
    assert(!now && !loans);
    enabled = 1;
    override = 0;
    warm_wait_priority();
    assert(!now && !loans);
    override = -1;
    scenario = 1;
    warm_wait_priority();
    assert(now == 8000000 && warm.priority_done == 2 && !loans);
    enabled = 0;
    override = 1;
    scenario = 0;
    now = warm.priority_done = 0;
    warm_wait_priority();
    assert(now == 6000000000ull && !loans);
    scenario = 2;
    now = 0;
    warm_wait_priority();
    assert(now == 2000000 && !loans && epoch == 1);
    warm_wait_priority();
    assert(now == 2000000 && !loans);
    scenario = 3;
    ++epoch;
    now = 0;
    warm_wait_priority();
    assert(!warm_running && now == 2000000 && !loans);
    for (int i = 1; i <= 2; ++i) {
        note_pipeline_result(0);
        assert(!warm_memory_low);
        note_pipeline_result(i == 1 ? VK_ERROR_OUT_OF_HOST_MEMORY : VK_ERROR_OUT_OF_DEVICE_MEMORY);
        assert(warm_memory_low);
        pipeline_cache = i;
        pipeline_cache_path[0] = 'a';
        warm_running = warm_processed = warm_total = pipelines_since_save = 1;
        warm.workers = 2;
        warm.threads[0] = 1;
        warm.threads[1] = 2;
        joined = saved = waited = 0;
        vk_shutdown(NULL);
        assert(!pipeline_cache && !*pipeline_cache_path && !warm_memory_low && !pipelines_since_save);
        assert(destroyed == i);
    }
    puts("PASS preload: option, override, priority, timeout, pause, memory pressure and repeated shutdown");
}
