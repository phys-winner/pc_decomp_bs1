/* Keep the lifted symbols for the reference paths and existing PGO data. */
#define BS1_RHI(va, fn)
#define BS1_FLASH(va, fn) \
    extern int void_bs1_##fn(void); \
    extern void sub_##va(void); \
    void void_bs1_wrap_##va(void) { if (!void_bs1_##fn()) sub_##va(); }
#define BS1_AUDIO BS1_FLASH
#include "bs1_native_leaves.h"
