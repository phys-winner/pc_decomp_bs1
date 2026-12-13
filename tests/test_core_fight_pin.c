/* Production pin_guest_thread with scheduler/time mocks; runs without a phone. */
#include "core_fight.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
typedef uint64_t cpu_set_t;
#define CPU_SETSIZE 64
#define CPU_ISSET(c,s) ((*(s) >> (c)) & 1)
#define CPU_EQUAL(a,b) (*(a)==*(b))
#define __ATOMIC_RELAXED 0
#define __atomic_load_n(p,m) (*(p))
#define __atomic_add_fetch(p,v,m) (*(p)+=(v))
static int exchange(uint64_t *p,uint64_t *expected,uint64_t desired) {
    if (*p != *expected) { *expected=*p; return 0; } *p=desired; return 1;
}
#define __atomic_compare_exchange_n(p,e,v,w,a,b) exchange(p,e,v)
static int big_cores_once, core_policy_lock, big_cores_count=1;
static int core_fight_enabled=1, core_pool_forced, guest_pin_every;
static unsigned affinity_epoch=1, t_affinity_epoch, t_affinity_acquires, core_acquires, core_putbacks;
static int t_affinity_expected, t_affinity_observed_valid, core_pin_abandoned;
static unsigned t_pin_failure_streak, core_pin_failures;
static cpu_set_t t_affinity_observed, native_worker_original_mask=255;
static int native_worker_original_valid=1;
static const char *guest_core_policy="prime";
#define __atomic_store_n(p,v,m) (*(p)=(v))
static cpu_set_t big_cores=128, t_guest_cores, actual=255, offload_cores=112;
static int offload_count;
static uint64_t core_maintenance_at=UINT64_MAX, core_probe_at, clock_ns=1;
static core_fight guest_fights;
static unsigned cpu_checks, affinity_checks, pins, locks, learned;
static int current_cpu, fail_pin, fail_pool, fail_original, clipped;
static unsigned failure_logs;
static uint64_t now_ns(void) { return clock_ns; }
static int sched_getcpu(void) { ++cpu_checks; return current_cpu; }
static int sched_getaffinity(int id,size_t size,cpu_set_t *p) {
    (void)id;(void)size;++affinity_checks;*p=actual;return 0;
}
static int sched_setaffinity(int id,size_t size,const cpu_set_t *p) {
    (void)id;(void)size;++pins;
    if ((fail_pin && *p==128) || (fail_pool && *p==240) || (fail_original && *p==255)) return -1;
    actual=clipped ? (*p & 64) : *p;current_cpu=actual==64 ? 6 : 7;return 0;
}
static void pthread_mutex_lock(int *p) {(void)p;++locks;}
static void pthread_mutex_unlock(int *p) {(void)p;}
static void big_cores_init(void) {}
static void pthread_once(int *p,void(*f)(void)) {(void)p;(void)f;}
static void void_log(const char *format,...) { if(strstr(format,"[cores] pin failed:"))++failure_logs; }
static void core_maintenance(uint64_t now,int learn) {
    (void)now;
    if(learn) {++learned;big_cores=240;++affinity_epoch;}
    core_maintenance_at=UINT64_MAX;
}
/* PRODUCTION PIN */
static void reset(void) {
    memset(&guest_fights,0,sizeof guest_fights);
    big_cores=128;actual=255;t_guest_cores=0;affinity_epoch=1;t_affinity_epoch=0;
    t_affinity_acquires=0;t_affinity_expected=0;core_putbacks=0;core_acquires=0;
    core_probe_at=0;clock_ns=1;current_cpu=0;fail_pin=0;guest_pin_every=0;
    cpu_checks=affinity_checks=pins=locks=learned=0;core_fight_enabled=1;
    core_pin_abandoned=0;t_affinity_observed_valid=0;t_pin_failure_streak=0;
    core_pin_failures=failure_logs=0;fail_pool=fail_original=clipped=0;guest_core_policy="prime";
}
int main(void) {
    reset();pin_guest_thread();assert(pins==1 && !core_putbacks && !cpu_checks);
    for(int i=0;i<255;i++)pin_guest_thread();
    assert(pins==1 && cpu_checks==1 && locks==1); /* hot path no lock/syscalls after probe */
    pin_guest_thread();assert(pins==2 && affinity_checks==3 && core_putbacks==0);
    reset();pin_guest_thread();
    for(int i=0;i<29;i++) {
        clock_ns+=UINT64_C(100000000);current_cpu=0;actual=255;pin_guest_thread();
    }
    assert(core_putbacks==29 && !learned);
    clock_ns+=UINT64_C(100000000);current_cpu=0;pin_guest_thread();
    assert(core_putbacks==30 && learned==1 && guest_fights.sticky && actual==240);
    /* Newly created/restarted guest starts directly on learned mask, not a fight. */
    t_affinity_epoch=0;t_affinity_expected=0;current_cpu=0;pin_guest_thread();
    assert(actual==240 && core_putbacks==30);
    reset();pin_guest_thread();++affinity_epoch;current_cpu=0;clock_ns+=UINT64_C(100000000);
    pin_guest_thread();assert(!core_putbacks); /* lifecycle */
    reset();pin_guest_thread();t_affinity_expected=0;current_cpu=0;clock_ns+=UINT64_C(100000000);
    pin_guest_thread();assert(!core_putbacks); /* intentional offload / failed prior pin */
    reset();pin_guest_thread();actual=255;current_cpu=7;t_affinity_acquires=255;
    pin_guest_thread();assert(core_putbacks==1 && actual==128); /* widened mask while on wanted CPU */
    reset();fail_pin=1;pin_guest_thread();assert(core_pin_failures==1 && t_affinity_expected);
    for(int i=0;i<28;i++) {
        clock_ns+=UINT64_C(100000000);current_cpu=7;t_affinity_acquires=255;pin_guest_thread();
    }
    assert(!learned && guest_fights.count==29 && failure_logs==1 && cpu_checks==28);
    clock_ns+=UINT64_C(100000000);current_cpu=0;pin_guest_thread();
    assert(learned==1 && guest_fights.sticky && actual==240 && failure_logs==1);
    assert(!core_pin_abandoned && t_pin_failure_streak==0);
    reset();fail_pin=fail_pool=1;
    for(int i=0;i<30;i++) {clock_ns+=UINT64_C(100000000);current_cpu=0;pin_guest_thread();}
    assert(core_pin_abandoned && actual==255 && !strcmp(guest_core_policy,"android-fallback"));
    unsigned abandoned_pins=pins;
    for(int i=0;i<1024;i++){clock_ns+=UINT64_C(100000000);pin_guest_thread();}
    assert(pins==abandoned_pins && failure_logs==1);
    reset();fail_pin=fail_pool=fail_original=1;
    for(int i=0;i<30;i++){clock_ns+=UINT64_C(100000000);current_cpu=0;pin_guest_thread();}
    assert(core_pin_abandoned && failure_logs==1);
    abandoned_pins=pins;
    for(int i=0;i<1024;i++){clock_ns+=UINT64_C(100000000);pin_guest_thread();}
    assert(pins==abandoned_pins); /* even captured-mask rejection must not loop */
    /* Stable clipping is the baseline, not a fresh system change every 256 checks. */
    reset();big_cores=192;clipped=1;pin_guest_thread();
    for(int i=0;i<4096;i++){clock_ns+=UINT64_C(100000);pin_guest_thread();}
    assert(!core_putbacks && !learned && actual==64);
    reset();pin_guest_thread();big_cores=240;++affinity_epoch;
    unsigned prior=pins;pin_guest_thread_epoch();assert(actual==240 && pins==prior+1);
    prior=pins;pin_guest_thread_epoch();assert(pins==prior); /* borrow epoch-only fast path */
    reset();core_fight_enabled=0;pin_guest_thread();
    for(int i=0;i<512;i++){clock_ns+=UINT64_C(100000000);current_cpu=0;pin_guest_thread();}
    assert(!cpu_checks && affinity_checks==3 && !core_putbacks && pins==3);
    reset();pin_guest_thread();void_guest_offload_begin();void_guest_offload_end();
    assert(t_affinity_expected && pins==1); /* no offload set: no placement/state changes */
    offload_count=1;void_guest_offload_begin();assert(!t_affinity_expected);
    void_guest_offload_end();assert(t_affinity_expected && t_guest_cores==big_cores);
    offload_count=0;
    reset();guest_pin_every=1;pin_guest_thread();pin_guest_thread();assert(pins==2);
    puts("PASS production pin: cadence, sampled check, successful fights, epoch/offload exclusion, late threads, disabled");
    return 0;
}
