"""Production audio lifetime, failed-read and long-session counter regressions.

Builds Windows probes and the same standalone Android probes. Device execution
is deliberately explicit: the caller must acquire its project's device lock.
"""
from pathlib import Path
import subprocess
import unittest

from tests.host_environment import CLANG, environment
from tests.test_mobile_shaders import function

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "build/tests/audio-lifetime"

COMMON = r'''
#define _CRT_SECURE_NO_WARNINGS
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <errno.h>
#define pthread_mutex_t fixture_mutex_t
typedef int pthread_mutex_t;
static void pthread_mutex_lock(pthread_mutex_t *p) { (void)p; }
static void pthread_mutex_unlock(pthread_mutex_t *p) { (void)p; }
#define PTHREAD_MUTEX_INITIALIZER 0
static uint8_t guest_window[4u << 20];
#define GPTR(a) ((void *)(guest_window + (uint32_t)(a)))
#define MEM32(a) (*(uint32_t *)GPTR(a))
static uint64_t tick = 1;
static uint64_t void_monotonic_ns(void) { return tick; }
static int void_vm_readable(uint32_t a, uint32_t n) { return a && (uint64_t)a + n <= sizeof guest_window; }
'''

FIFO = r'''
#ifdef _WIN32
/* The NDK's stdatomic.h includes Android sys/cdefs.h even for a Windows
   target. Use the same Clang C11 atomic intrinsics directly on the PC. */
enum { memory_order_relaxed = 0, memory_order_acquire = 2, memory_order_release = 3, memory_order_acq_rel = 4 };
#define atomic_load(p) __c11_atomic_load((p), 5)
#define atomic_store(p, v) __c11_atomic_store((p), (v), 5)
#define atomic_load_explicit(p, o) __c11_atomic_load((p), (o))
#define atomic_store_explicit(p, v, o) __c11_atomic_store((p), (v), (o))
#define atomic_exchange_explicit(p, v, o) __c11_atomic_exchange((p), (v), (o))
#define atomic_fetch_add_explicit(p, v, o) __c11_atomic_fetch_add((p), (v), (o))
#else
#include <stdatomic.h>
#endif
#define VOID_ANDROID_APP 1
#define FIFO_FRAMES 32768u
#define FIFO_MASK (FIFO_FRAMES - 1u)
#define BLOCK 16u
#define MARGIN_FIRST_MS 32u
#define MARGIN_MAX_MS 360u
#define MARGIN_HOLD_NS 30000000000LL
typedef int sem_t;
static int allocations, semaphore_inits, opens, closes;
static int in_reset_test;
static uint64_t old_in, old_out;
static int sem_init(sem_t *s, int shared, unsigned n) { (void)s; (void)shared; (void)n; ++semaphore_inits; return 0; }
static int sem_post(sem_t *s) { (void)s; return 0; }
static uint32_t void_galloc(uint32_t n) { assert(n == FIFO_FRAMES * 4u); ++allocations; return 4096; }
static void void_fatal(const char *fmt, ...) { (void)fmt; abort(); }
static void audio_log_message(const char *fmt, ...) { (void)fmt; }
static void void_blocking_begin(void) {}
static void void_blocking_end(void) {}
static uint64_t void_audio_pause_state(void) { return 0; }
static uint32_t fifo_va, out_rate;
static _Atomic uint64_t fifo_in, fifo_out;
static _Atomic uint32_t low_water, high_water, underruns, underrun_frames, device_queue;
static _Atomic int demand_armed, demand_ready, active, primed;
static _Atomic int64_t grace_until, demand_posted_ns;
static sem_t demand;
static int64_t fifo_made_ns[FIFO_FRAMES / BLOCK];
/* PRODUCER_GLOBALS */
typedef int AAudioStream;
#define AAUDIO_OK 0
static AAudioStream instance, *stream;
static pthread_mutex_t device_lock;
static int64_t retry_at, retry_delay;
static int prefer_normal, stalls;
static int device_create(AAudioStream **s, int32_t rate, int low) { (void)s; (void)rate; (void)low; return -1; }
static int32_t AAudioStream_getSampleRate(AAudioStream *s) { (void)s; return 48000; }
static void AAudioStream_close(AAudioStream *s) { (void)s; }
static void stream_open(int64_t now, uint64_t pause, AAudioStream *s) {
    (void)now; (void)pause; (void)s; assert(!stream); stream = &instance; ++opens;
}
static uint32_t fifo_consume(int16_t *, uint32_t, int);
static void stream_close(void) {
    if (!stream) return;
    if (in_reset_test) {
        /* An old callback already loaded the cursors and copied its PCM.
           Its final release store completes while close joins it. */
        assert(old_in - old_out == 480);
        atomic_store_explicit(&fifo_out, old_out + 480, memory_order_release);
    }
    stream = NULL; ++closes;
}
/* ACTUAL */
int main(void) {
    assert(void_audio_open(48000, 48000) == 48000);
    assert(allocations == 1 && semaphore_inits == 1 && opens - closes == 1);
    for (unsigned i = 0; i < 10000; ++i) {
        old_in = 100000u + i * 480u; old_out = old_in - 480u;
        atomic_store(&fifo_in, old_in); atomic_store(&fifo_out, old_out);
        in_reset_test = 1;
        assert(void_audio_open(48000, 48000) == 48000);
        in_reset_test = 0;
        assert(!fifo_level() && !atomic_load(&fifo_in) && !atomic_load(&fifo_out));
        assert(allocations == 1 && semaphore_inits == 1 && opens - closes == 1);
    }
    /* Three continuous virtual hours of 48 kHz PCM. Begin just before the
       32-bit frame wrap and after the 32-bit millisecond wrap. Both FIFO
       cursors and producer deadlines must retain their full 64-bit range. */
    uint64_t origin = (uint64_t)UINT32_MAX - 255u;
    atomic_store(&fifo_in, origin); atomic_store(&fifo_out, origin);
    tick = ((uint64_t)UINT32_MAX + 60000u) * 1000000u;
    grace_until = 0; primed = 1;
    uint64_t total = 3ull * 60u * 60u * 48000u, done = 0;
    int16_t output[960];
    while (done < total) {
        uint32_t at, n = void_audio_region(&at, 480);
        if (n > total - done) n = (uint32_t)(total - done);
        assert(n && n <= 480 && !(n % BLOCK));
        int16_t *pcm = GPTR(at);
        for (uint32_t i = 0; i < n; ++i) {
            pcm[2*i] = (int16_t)((done+i) & 32767u);
            pcm[2*i+1] = (int16_t)-pcm[2*i];
        }
        tick += (uint64_t)n * 1000000000u / out_rate;
        void_audio_commit(n);
        assert(fifo_level() == n && void_audio_pending_ms() <= 10);
        assert(fifo_consume(output, n, 1) == n);
        for (uint32_t i = 0; i < n; ++i) {
            assert(output[2*i] == (int16_t)((done+i) & 32767u));
            assert(output[2*i+1] == (int16_t)-output[2*i]);
        }
        done += n;
        assert(!fifo_level() && void_audio_want() <= FIFO_FRAMES);
    }
    assert(atomic_load(&fifo_in) == origin + total && atomic_load(&fifo_out) == origin + total);
    assert(!atomic_load(&underruns) && !atomic_load(&underrun_frames));
    assert(allocations == 1 && semaphore_inits == 1 && opens - closes == 1);
    printf("PASS FIFO: 10000 reopen/callback interleavings; 3 simulated hours, %llu frames, one buffer/stream, zero queued bytes/underruns, 32-bit frame/ms boundaries crossed\n", (unsigned long long)done);
    return 0;
}
'''

COM = r'''
typedef void (*void_fn)(void);
typedef struct void_com_class { const char *name; int count; const void_fn *methods; uint32_t vtable; } void_com_class;
typedef struct void_com_object { void_com_class *cls; uint32_t guest; int refs; void (*destroy)(struct void_com_object *); } void_com_object;
typedef struct dsbuf dsbuf_t;
typedef struct { void_com_object com; dsbuf_t *owner; } facet_t;
/* DSBUF */
#define MAX_OBJECTS 65536
static void *objects[MAX_OBJECTS];
static uint32_t object_hint = 1;
static pthread_mutex_t com_lock, mix_lock;
static dsbuf_t *buffers;
static void_com_class buffer_class, ds3d_class, notify_class;
static unsigned allocations, live, returned, high;
static uint32_t freed[16];
static uint32_t void_galloc(uint32_t n) {
    assert(n == 8); ++live; ++allocations;
    if (live > high) high = live;
    return returned ? freed[--returned] : 4096 + allocations * 8;
}
static void void_gfree(uint32_t a) { assert(a && live && returned < 16); --live; freed[returned++] = a; }
static void void_fatal(const char *s) { fprintf(stderr, "%s\n", s); abort(); }
static uint32_t void_com_vtable(void_com_class *c) { (void)c; return 64; }
static uint32_t void_com_release(void_com_object *object);
#define DSTRACE(...) ((void)0)
/* ACTUAL */
int main(void) {
    for (unsigned i = 0; i < 100000; ++i) {
        dsbuf_t *b = calloc(1, sizeof *b); assert(b);
        buffers = b;
        void_com_wrap(&b->com, &buffer_class, 0); b->com.destroy = buffer_destroy;
        b->f3d.owner = b; b->notify.owner = b;
        void_com_wrap(&b->f3d.com, &ds3d_class, 0); b->f3d.com.refs = 1000000;
        void_com_wrap(&b->notify.com, &notify_class, 0); b->notify.com.refs = 1000000;
        assert(void_com_addref(&b->com) == 2 && void_com_addref(&b->com) == 3);
        assert(void_com_release(&b->com) == 2);
        assert(void_com_release(&b->com) == 1);
        assert(void_com_release(&b->com) == 0);
        assert(!live && !buffers);
    }
    for (unsigned i = 0; i < MAX_OBJECTS; ++i) assert(!objects[i]);
    assert(high == 3 && returned == 3);
    puts("PASS DirectSound: 100000 buffer + 3D + notify lifetimes, 300000 COM registrations, all guest wrappers/table slots reclaimed, peak live wrappers 3");
    return 0;
}
'''

FMOD = r'''
#define FMOD_READ_FROM_MIXER 0x10E8CE53u
#define FMOD_OK 0u
static uint32_t channels = 2, scratch;
static uint64_t read_errors, stats_at, rendered_frames;
static int fail_read, reports;
static uint32_t got_voices, got_slots, got_streaming, got_buffers;
static uint32_t void_call_guest(uint32_t fn, unsigned count, const uint32_t *args, int stdcall) {
    assert(fn == FMOD_READ_FROM_MIXER && count == 3 && stdcall && args[0] == 8192);
    if (fail_read) return 59;
    memset(GPTR(args[1]), 0x12, (size_t)args[2] * channels * 2u); return 0;
}
static void void_audio_log_fmod_stats(uint32_t voices, uint32_t slots, uint32_t streaming,
                                     uint32_t bufs, uint64_t errors, uint64_t frames) {
    (void)errors; (void)frames; ++reports;
    got_voices = voices; got_slots = slots; got_streaming = streaming; got_buffers = bufs;
}
/* ACTUAL */
int main(void) {
    memset(guest_window, 0x5A, sizeof guest_window);
    fail_read = 1; read_mix(8192, 4096, 480);
    for (unsigned i = 4096; i < 4096 + 480*4; ++i) assert(guest_window[i] == 0);
    assert(guest_window[4095] == 0x5A && guest_window[4096 + 480*4] == 0x5A && read_errors == 1);
    channels = 8; read_mix(8192, 4096, 480);
    for (unsigned i = 4096; i < 4096 + 480*16; ++i) assert(guest_window[i] == 0);
    assert(guest_window[4096 + 480*16] == 0x5A && read_errors == 2);
    channels = 2; fail_read = 0; read_mix(8192, 4096, 480);
    for (unsigned i = 4096; i < 4096 + 480*4; ++i) assert(guest_window[i] == 0x12);
    assert(read_errors == 2);
    memset(guest_window, 0, sizeof guest_window);
    uint32_t sys = 16384, pool = 65536, sound = 131072;
    MEM32(8192 + 0x10) = sys;
    MEM32(sys + 0xFC) = 4; MEM32(sys + 0x100) = pool;
    MEM32(pool + 0x30) = sound; MEM32(sound + 0x64) = 0x80;
    MEM32(sound + 0x18) = 0x80; /* incidental bits in another field */
    MEM32(pool + 0x19C + 0x30) = sound + 4096;
    MEM32(sound + 4096 + 0x18) = 0x80; /* not the voice's mode field */
    tick = ((uint64_t)UINT32_MAX + 1u) * 1000000u;
    report_stats(8192);
    assert(reports == 1 && got_voices == 2 && got_slots == 4 && got_streaming == 1 && got_buffers == 1);
    tick += 59999999999ull; report_stats(8192); assert(reports == 1);
    tick += 1; report_stats(8192); assert(reports == 2);
    MEM32(sys + 0xFC) = 4097; tick += 60000000000ull; report_stats(8192);
    assert(reports == 3 && !got_slots && !got_voices);
    tick += 60000000000ull; report_stats(UINT32_MAX); assert(reports == 4 && !got_slots);
    puts("PASS FMOD: failed reads silence only their region, successful PCM unchanged, bounded guest voice/stream counters, 60 s rate limit beyond 32-bit milliseconds");
    return 0;
}
'''

BINK = r'''
/* Deterministic callback interleaving; atomics on the Android callback path
   are covered by the FIFO probe. This fixture checks the lifecycle order. */
#define atomic_load(p) (*(p))
#define atomic_store(p, v) ((void)(*(p) = (v)))
#define SND_ONOFF 0x64u
typedef struct { int on, started; uint64_t in, out; uint32_t snd; int stream; } bink_snd;
static bink_snd slot;
static uint32_t args[2], g_eax, g_esp;
static uint64_t saved_out;
#define ARG(i) args[(i)]
static int closes;
static bink_snd *slot_of(uint32_t snd) { return snd == slot.snd ? &slot : NULL; }
static void void_blocking_begin(void) {}
static void void_blocking_end(void) {}
static void stream_close(bink_snd *s) {
    if (!s->stream) return;
    /* A callback loaded the previous read cursor before the toggle and
       completes its consume while close joins it. */
    s->out = saved_out + 240; s->stream = 0; ++closes;
}
/* ACTUAL */
int main(void) {
    slot.snd = 4096; args[0] = slot.snd;
    for (unsigned i = 0; i < 100000; ++i) {
        slot.on = i & 1u; args[1] = !slot.on;
        slot.in = (uint64_t)UINT32_MAX + i * 480ull; slot.out = slot.in - 480;
        saved_out = slot.out;
        slot.started = slot.stream = 1;
        snd_onoff();
        if (slot.stream) slot.out = saved_out + 240; /* unjoined callback completes */
        assert(slot.out == slot.in && slot.on == (int)args[1] && !slot.started && !slot.stream);
        assert(MEM32(slot.snd + SND_ONOFF) == args[1] && g_eax == args[1]);
        snd_onoff(); assert(closes == (int)i + 1); /* unchanged status is inert */
    }
    assert(closes == 100000);
    puts("PASS Bink: 100000 toggle/callback interleavings, discard applied after callback joins, no unsigned ring drift");
    return 0;
}
'''


class AudioLifetimeTest(unittest.TestCase):
    def build_and_run(self, name, source):
        OUT.mkdir(parents=True, exist_ok=True)
        probe = OUT / (name + ".c")
        probe.write_bytes((COMMON + source).encode())
        env, linker = environment("x64")
        obj, binary = OUT / (name + ".obj"), OUT / (name + ".exe")
        commands = ([str(CLANG), "/nologo", "/O2", "/std:c11", "/W4", "/WX",
                     "/clang:-Wno-unused-function", "/clang:-Wno-unused-variable",
                     "/clang:--target=x86_64-pc-windows-msvc", "/c", str(probe), "/Fo" + str(obj)],
                    [str(linker), "/nologo", str(obj), "/OUT:" + str(binary)], [str(binary)])
        for command in commands:
            result = subprocess.run(command, cwd=ROOT, env=env, capture_output=True, text=True, timeout=180)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            if command == [str(binary)]:
                print(result.stdout.strip())
        result = subprocess.run([str(CLANG.with_name("clang.exe")), "--target=aarch64-linux-android29",
                                 "-O2", "-std=gnu11", str(probe), "-Wl,-z,max-page-size=16384",
                                 "-o", str(OUT / ("test-" + name))],
                                cwd=ROOT, capture_output=True, text=True, timeout=60)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_fifo_reopen_and_long_session(self):
        source = (ROOT / "android/host/audio_native.c").read_text()
        globals_ = source[source.index("static uint32_t burst_frames;"):source.index("static void stat_max_us(")]
        actual = "\n".join(function(source, signature) for signature in (
            "static uint32_t fifo_level(", "static uint32_t fifo_consume(",
            "static void stat_max_us(", "static uint32_t mixer_tick(",
            "static void set_watermarks(", "static void margin_raise(", "static uint64_t response_margin_us(",
            "uint32_t void_audio_open(", "uint32_t void_audio_want(", "uint32_t void_audio_region(",
            "void void_audio_commit(", "uint32_t void_audio_pending_ms("))
        self.build_and_run("audio-fifo-lifetime", FIFO.replace("/* PRODUCER_GLOBALS */", globals_).replace("/* ACTUAL */", actual))

    def test_dsound_facet_reclamation(self):
        source = (ROOT / "android/host/dsound.c").read_text()
        com = (ROOT / "android/host/com.c").read_text()
        struct = "struct dsbuf {" + source.split("struct dsbuf {", 1)[1].split("\n};", 1)[0] + "\n};"
        actual = "\n".join(function(com, signature) for signature in (
            "uint32_t void_com_wrap(", "uint32_t void_com_addref(", "uint32_t void_com_release("))
        actual += "\n" + "\n".join(function(source, signature) for signature in (
            "static void facet_destroy(", "static void facet_unregister(", "static void buffer_destroy("))
        self.build_and_run("audio-dsound-lifetime", COM.replace("/* DSBUF */", struct).replace("/* ACTUAL */", actual))

    def test_fmod_failed_reads_and_diagnostics(self):
        source = (ROOT / "android/host/bioshock_fmod_output.c").read_text()
        actual = "\n".join(function(source, signature) for signature in (
            "static void read_mix(", "static void report_stats("))
        self.build_and_run("audio-fmod-lifetime", FMOD.replace("/* ACTUAL */", actual))

    def test_bink_toggle_callback_lifetime(self):
        source = (ROOT / "android/host/bioshock_bink_audio.c").read_text()
        actual = function(source, "static void snd_onoff(")
        self.build_and_run("audio-bink-lifetime", BINK.replace("/* ACTUAL */", actual))


if __name__ == "__main__":
    unittest.main()
