#ifndef BIOSHOCK_SHADER_PROGRESS_H
#define BIOSHOCK_SHADER_PROGRESS_H
#include <stdint.h>

/* One Java long: total[29:0], done[59:30], compiling[60], menu[61]. */
static inline uint64_t bioshock_shader_progress_pack(uint32_t done, uint32_t total, int compiling, int menu)
{
    const uint32_t mask = (UINT32_C(1) << 30) - 1;
    if (total > mask) total = mask;
    if (done > total) done = total;
    return total | ((uint64_t)done << 30) |
        ((uint64_t)(compiling && total && done < total) << 60) | ((uint64_t)!!menu << 61);
}
#endif
