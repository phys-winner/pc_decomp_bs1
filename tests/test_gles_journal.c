/* Host fixture for test_gles_journal.py. Each invocation has a private working directory. */
#define _POSIX_C_SOURCE 200809L
#define _CRT_SECURE_NO_WARNINGS
#define _CRT_NONSTDC_NO_WARNINGS
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int deny_replace;
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <io.h>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/stat.h>
typedef SRWLOCK pthread_mutex_t;
#define PTHREAD_MUTEX_INITIALIZER SRWLOCK_INIT
#define pthread_mutex_lock AcquireSRWLockExclusive
#define pthread_mutex_unlock ReleaseSRWLockExclusive
#define ftruncate _chsize_s
static int mkstemp(char *path)
{
    if (_mktemp_s(path, strlen(path) + 1)) return -1;
    return _open(path, _O_BINARY | _O_RDWR | _O_CREAT | _O_EXCL, _S_IREAD | _S_IWRITE);
}
#else
#include <pthread.h>
#endif

/* The Windows CRT rename cannot replace a file as POSIX rename does. */
static int journal_rename(const char *from, const char *to)
{
    if (deny_replace) return -1;
#ifdef _WIN32
    return MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING) ? 0 : -1;
#else
    return rename(from, to);
#endif
}
#define rename journal_rename
#include "r10_journal.h"
#include "r10_shaderlib.h"

#define R10_LOG(...) ((void)0)
static uint64_t key = UINT64_C(0x1122334455667788);
static const char *profile = ".";
static uint64_t now = 123;
static uint64_t r10_shaderlib_key(void) { return key; }
static const char *void_data_dir(void) { return profile; }
static uint64_t r10_now_ns(void) { return now; }
/* Distinct groups catch a swapped shader stage. A zero pixel shader is permitted. */
static const r10_lib_shader *r10_shaderlib_by_hash(uint64_t hash, int vertex)
{
    static const r10_lib_shader shader = {0};
    int present = vertex ? (hash && hash < 65536) : (hash >= 65536 && hash < 131072);
    return present ? &shader : NULL;
}

/* Inject a short append after one success. The initial header still uses real I/O. */
static int fail_append;
static size_t append_record(const void *src, size_t size, size_t count, FILE *file)
{
    return fail_append ? 0 : fwrite(src, size, count, file);
}
#define fwrite append_record
@JOURNAL@
#undef fwrite

static void check_closed(void)
{
    assert(!gl_journal_file && !gl_journal_count && !gl_journal_records);
    assert(!gl_journal_dirty && !gl_journal_flush_at);
    for (unsigned i = 0; i < GL_JOURNAL_SLOTS; ++i) assert(!gl_journal_slots[i]);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    const char *mode = argv[1];
    r10_warm_pair a = {1, 65536}, b = {1, 98304}, c = {2, 0}, d = {3, 0};
    if (!strcmp(mode, "disabled")) {
        profile = NULL;
        gl_journal_open();
        check_closed();
        profile = "missing/directory";
        gl_journal_open();
        check_closed();
        profile = ".";
        key = 0;
        gl_journal_open();
        gl_journal_record(a);
        r10_gles_journal_pause();
        check_closed();
        return 0;
    }
    deny_replace = !strcmp(mode, "deny");
    gl_journal_open();
    if (deny_replace) {
        check_closed();
        gl_journal_record(a);
        gl_journal_close();
        return 0;
    }
    assert(gl_journal_file && !gl_journal_dirty);
    if (!strcmp(mode, "short_write")) {
        gl_journal_record(a);
        fail_append = 1;
        gl_journal_record(b);
        r10_gles_journal_pause();
        assert(!gl_journal_file && !gl_journal_dirty && gl_journal_records == 1);
        gl_journal_close();
        check_closed();
        gl_journal_open();
        assert(gl_journal_file && gl_journal_count == 1 && gl_journal[0].vs == a.vs);
        fail_append = 0;
        gl_journal_record(b);
    } else if (!strcmp(mode, "write")) {
        assert(!gl_journal_count && !gl_journal_records);
        assert(gl_pair_hash(a) == gl_pair_hash(b));
        gl_journal_record(a);
        gl_journal_record(b);
        gl_journal_record(a);
        gl_journal_record((r10_warm_pair){0, 0});
        gl_journal_record((r10_warm_pair){1, 2});
        assert(gl_journal_count == 2 && gl_journal_records == 2 && gl_journal_dirty);
        r10_gles_journal_pause();
        assert(!gl_journal_dirty && gl_journal_flush_at == now);
        FILE *reader = fopen("r10-bs1-es-recipes-v1-1122334455667788.raw", "rb");
        assert(reader && !fseek(reader, 0, SEEK_END) && ftell(reader) == 48);
        assert(!fclose(reader));
        ++now;
        gl_journal_record(b);
        r10_gles_journal_pause();
        assert(!gl_journal_dirty && gl_journal_flush_at != now);
        gl_journal_record(c); /* close must flush even without another pause */
    } else if (!strcmp(mode, "append")) {
        assert(gl_journal_records == 3 && gl_journal_count == 2);
        assert(gl_journal[0].vs == c.vs && gl_journal[1].ps == a.ps);
        gl_journal_record(a);
        gl_journal_record(c);
        gl_journal_record(d);
        assert(gl_journal_records == 4 && gl_journal_count == 3);
    } else if (!strcmp(mode, "replace")) {
        assert(!gl_journal_count && !gl_journal_records);
        gl_journal_record(d);
    } else {
        if (!strcmp(mode, "fill"))
            for (unsigned i = 1; i <= R10_WARM_MAX; ++i) gl_journal_record((r10_warm_pair){i, 0});
        else assert(!strcmp(mode, "cap"));
        assert(gl_journal_records == R10_WARM_MAX && gl_journal_count == R10_WARM_MAX);
        gl_journal_record((r10_warm_pair){R10_WARM_MAX + 1, 0});
        assert(gl_journal_records == R10_WARM_MAX && gl_journal_count == R10_WARM_MAX);
    }
    uint32_t records = gl_journal_records, count = gl_journal_count;
    gl_journal_close();
    check_closed();
    gl_journal_record(a);
    r10_gles_journal_pause();
    check_closed();
    gl_journal_open();
    assert(gl_journal_file && gl_journal_count == count && gl_journal_records == records);
    for (uint32_t i = 0; i < count; ++i) gl_journal_record(gl_journal[i]);
    assert(!gl_journal_dirty && gl_journal_records == records);
    gl_journal_close();
    gl_journal_close();
    check_closed();
    return 0;
}
