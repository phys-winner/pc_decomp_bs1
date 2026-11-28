#include "../android/host/data_obb.h"

#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <zlib.h>

void void_log(const char *format, ...) { (void)format; }

int main(int argc, char **argv)
{
    assert(argc == 3);
    int fd = open(argv[1], O_RDONLY);
    FILE *expected = fopen(argv[2], "rb");
    unsigned char *want = malloc(1u << 20), *actual = malloc(1u << 20);
    assert(fd >= 0 && expected && want && actual);
    size_t length = fread(want, 1, 1u << 20, expected);
    assert(length && feof(expected) && !fclose(expected));
    uint32_t crc = (uint32_t)crc32(0, want, length);
    static const char path[] = "Builds/Release/BioshockSaveImage.PNG";
    assert(!void_zip_read_deflated(fd, path, length, crc, actual));
    assert(!memcmp(want, actual, length));
    assert(void_zip_read_deflated(fd, path, length, crc ^ 1u, actual));
    assert(void_zip_read_deflated(fd, path, length - 1, crc, actual));
    assert(void_zip_read_deflated(fd, "other/BioshockSaveImage.PNG", length, crc, actual));
    free(actual);
    free(want);
    assert(!close(fd));
    return 0;
}
