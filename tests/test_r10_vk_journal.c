/* Host adapter for the Android fixed-size Vulkan journal. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <io.h>
#include <fcntl.h>
#include <sys/stat.h>

static int mkstemp(char *path)
{
    if (_mktemp_s(path, strlen(path) + 1)) return -1;
    return _open(path, _O_RDWR | _O_BINARY | _O_CREAT | _O_EXCL, _S_IREAD | _S_IWRITE);
}
#define ftruncate _chsize_s
#define fileno _fileno
#define fdopen _fdopen
#define close _close
#define unlink _unlink
#define pthread_mutex_t int
#define PTHREAD_MUTEX_INITIALIZER 0
#define pthread_mutex_lock(p) assert(!(*(p))++)
#define pthread_mutex_unlock(p) assert(--(*(p)) == 0)
#define R10_LOG(...) ((void)0)
#define void_data_dir() "."
#define r10_shaderlib_key() 1234ull
static uint32_t port_crc32_ieee(uint32_t seed, const void *data, size_t size)
{
    const uint8_t *p = data;
    uint32_t crc = ~seed;
    while (size--) {
        crc ^= *p++;
        for (int i = 0; i < 8; ++i) crc = (crc >> 1) ^ ((crc & 1) ? 0xEDB88320u : 0);
    }
    return ~crc;
}
typedef struct { uint8_t data[1088]; } warm_pipeline;
#include "journal.inc"

int main(void)
{
    warm_pipeline first = {{1}}, second = {{2}}, read = {{0}};
    uint32_t count;
    learned_file = learned_open(&count);
    assert(learned_file && !count);
    assert(learned_append(&first) && learned_append(&second));
    r10_vk_journal_pause();
    assert(!learned_lock);
    learned_close();
    assert(!learned_file && !learned_records);
    r10_vk_journal_pause();

    /* A torn write does not affect the preceding complete records. */
    FILE *f = fopen("r10-learned.bin", "ab");
    assert(f && fwrite(&first, 1, 23, f) == 23 && !fclose(f));
    f = learned_open(&count);
    assert(f && count == 2);
    assert(learned_read(&f, 0, &read) && !memcmp(&first, &read, sizeof read));
    assert(learned_read(&f, 1, &read) && !memcmp(&second, &read, sizeof read));
    /* Damage a full record, then repair and resume writing. */
    assert(!fseek(f, sizeof(learned_header) + sizeof(learned_record) + 1, SEEK_SET));
    assert(fputc(99, f) == 99 && !fclose(f));
    f = learned_open(&count);
    assert(f && count == 2 && learned_read(&f, 0, &read));
    assert(!learned_read(&f, 1, &read) && f);
    assert(!fseek(f, 0, SEEK_END));
    assert(ftell(f) == sizeof(learned_header) + sizeof(learned_record));
    learned_file = f;
    learned_records = 1;
    assert(learned_append(&second));
    learned_records = LEARNED_MAX;
    assert(!learned_append(&second));
    learned_close();
    f = learned_open(&count);
    assert(f && count == 2 && learned_read(&f, 0, &read) && learned_read(&f, 1, &read));
    assert(!memcmp(&second, &read, sizeof read));
    assert(!fclose(f));
    puts("PASS Vulkan journal: pause, partial tail, checksum failure, repair and capacity");
}
