/* Bounded fixed-record journals. The profile is owned by a single renderer.
 * Incompatible headers are replaced by rename, never by truncating the old file. */
#ifndef R10_JOURNAL_H
#define R10_JOURNAL_H
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>

static FILE *r10_journal_open(const char *path, const void *header, size_t header_size,
                              size_t stride, uint32_t max_records, uint32_t *records)
{
    *records = 0;
    if (!stride || !header_size || header_size > 64) return NULL;
    FILE *f = fopen(path, "r+b");
    if (!f && errno != ENOENT) return NULL;
    int replace = !f;
    unsigned char actual[64];
    if (f) {
        size_t got = fread(actual, 1, header_size, f);
        if (ferror(f)) { fclose(f); return NULL; }
        replace = got != header_size || memcmp(actual, header, header_size);
    }
    if (replace) {
        if (f) fclose(f);
        char tmp[1400];
        int n = snprintf(tmp, sizeof tmp, "%s.tmp.XXXXXX", path);
        if (n < 0 || (size_t)n >= sizeof tmp) return NULL;
        int fd = mkstemp(tmp);
        if (fd < 0) return NULL;
        f = fdopen(fd, "w+b");
        if (!f) { close(fd); unlink(tmp); return NULL; }
        int ok = fwrite(header, 1, header_size, f) == header_size && !fflush(f);
        if (fclose(f)) ok = 0;
        if (!ok || rename(tmp, path)) { unlink(tmp); return NULL; }
        f = fopen(path, "r+b");
        if (!f) return NULL;
    }
    if (fseek(f, 0, SEEK_END)) { fclose(f); return NULL; }
    long size = ftell(f);
    if (size < 0 || (size_t)size < header_size) { fclose(f); return NULL; }
    size_t bytes = (size_t)size - header_size;
    size_t complete = bytes / stride;
    if (complete > max_records) complete = max_records;
    size_t end = header_size + complete * stride;
    if ((size_t)size != end && ftruncate(fileno(f), (off_t)end)) { fclose(f); return NULL; }
    if (fseek(f, (long)end, SEEK_SET)) { fclose(f); return NULL; }
    *records = (uint32_t)complete;
    return f;
}
#endif
