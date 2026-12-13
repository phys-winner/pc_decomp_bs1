#include "core_fight.h"
#include <assert.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
typedef uint64_t cpu_set_t;
#define CPU_SETSIZE 64
#define CPU_ISSET(c,s) ((*(s) >> (c)) & 1)
#define CPU_SET(c,s) (*(s) |= UINT64_C(1) << (c))
#define CPU_ZERO(s) (*(s)=0)
#define CPU_EQUAL(a,b) (*(a)==*(b))
#define __ATOMIC_RELAXED 0
#define __atomic_add_fetch(p,v,m) (*(p)+=(v))
#define __atomic_store_n(p,v,m) (*(p)=(v))
static unsigned exchange(unsigned *p) {unsigned old=*p;*p=0;return old;}
#define __atomic_exchange_n(p,v,m) exchange(p)
static core_cpu core_hardware[CPU_SETSIZE], core_dynamic[CPU_SETSIZE];
static int core_cpu_count=8, core_fight_enabled=1, core_pool_forced, core_pin_abandoned;
static unsigned core_pin_failures;
static int core_policy_lock, held;
static uint64_t fake_now;
static uint64_t now_ns(void){return fake_now;}
static void pthread_mutex_lock(int *p){(void)p;assert(!held);held=1;}
static void pthread_mutex_unlock(int *p){(void)p;assert(held);held=0;}
static void core_worker_start(void){}
static core_fight guest_fights;
static cpu_set_t big_cores=128;
static const char *guest_core_policy="prime";
static uint64_t core_maintenance_at,core_pool_moved,core_summary_at;
static unsigned affinity_epoch=1,core_putbacks,core_acquires;
static long allowed[8]={2200000,2200000,2200000,2200000,3200000,3200000,3200000,3350000};
static long online[8]={1,1,1,1,1,1,1,1};
static long cpu_value(int cpu,const char *name) {assert(!held);return !strcmp(name,"online") ? online[cpu] : allowed[cpu];}
static char logs[16384];
static void void_log(const char *format,...) {
    size_t n=strlen(logs);va_list args;va_start(args,format);
    vsnprintf(logs+n,sizeof logs-n,format,args);va_end(args);
    strcat(logs,"\n");
}
/* PRODUCTION POOL */
int main(void) {
    for(int i=0;i<8;i++) {
        core_hardware[i].capacity=i<4?400:(i<7?950:1024);
        core_hardware[i].max_freq=allowed[i];
        core_dynamic[i]=core_hardware[i];core_dynamic[i].scaling_max_freq=allowed[i];core_dynamic[i].online=1;
    }
    guest_fights.sticky=1;
    core_maintenance(UINT64_C(10000000000),1);
    assert(big_cores==240 && affinity_epoch==2 && !strcmp(guest_core_policy,"fast-pool"));
    assert(strstr(logs,"[cores] fight:") && strstr(logs,"7:3350MHz"));
    allowed[7]=633000;
    fake_now=UINT64_C(11000000000);core_refresh_once();assert(big_cores==240); /* pause */
    fake_now=UINT64_C(15000000000);core_refresh_once();assert(big_cores==112);
    online[6]=0;
    fake_now=UINT64_C(16000000000);core_refresh_once();assert(big_cores==48); /* offline bypass */
    online[6]=1;
    fake_now=UINT64_C(17000000000);core_refresh_once();assert(big_cores==48);
    fake_now=UINT64_C(21000000000);core_refresh_once();assert(big_cores==112);
    for(int i=4;i<8;i++)online[i]=0;
    fake_now=UINT64_C(22000000000);core_refresh_once();assert(big_cores==112 && guest_fights.sticky);
    core_putbacks=6;core_acquires=1234;
    fake_now=UINT64_C(70000000000);core_refresh_once();
    assert(strstr(logs,"put-backs/min=6.0") && strstr(logs,"acquisitions=1234"));
    assert(core_putbacks==0 && core_acquires==0);
    core_fight_enabled=0;core_summary_at=0;
    fake_now=UINT64_C(71000000000);core_refresh_once();assert(strstr(logs,"summary: disabled"));
    puts("PASS production pool: 5s clock pause, offline bypass, empty retention, summary rates, disabled");
    return 0;
}
