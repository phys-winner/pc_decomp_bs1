#ifndef R10_PANVK_OPTIONS_H
#define R10_PANVK_OPTIONS_H

#include <errno.h>
#include <stdint.h>
#include <stdlib.h>

enum panvk_option {
    PANVK_STATIC_INDICES = 0x002,
    PANVK_QUERY_BATCHES = 0x004,
    PANVK_ATTACHMENT_LOADS = 0x010,
    PANVK_QUERY_AVAILABILITY = 0x400
};

/* The launcher sends hexadecimal. QA profiles also accept decimal. */
static inline int r10_panvk_parse_options(const char *text, uint32_t *options)
{
    if (!text || *text < '0' || *text > '9') return 0;
    char *end;
    errno = 0;
    int base = text[0] == '0' && (text[1] == 'x' || text[1] == 'X') ? 16 : 10;
    unsigned long value = strtoul(text, &end, base);
    if (errno || *end || value > UINT32_MAX) return 0;
    *options = (uint32_t)value & (PANVK_STATIC_INDICES | PANVK_QUERY_BATCHES |
                                 PANVK_ATTACHMENT_LOADS | PANVK_QUERY_AVAILABILITY);
    return 1;
}

#endif
