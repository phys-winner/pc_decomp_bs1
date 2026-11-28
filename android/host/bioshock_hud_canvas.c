/* AShockHUD::RenderHealthBars draws the projected bar and its fill as Canvas tiles. */
#include "host.h"
#include "input.h"
#include "../render10/r10.h"
#include <stdlib.h>

void void_bioshock_target_bar_top(uint32_t canvas, uint32_t stack)
{
    /* At 0x10C6F3B3 all bar layers share these final x/y locals. */
    if (!void_vm_readable(stack, 0x98) || !void_vm_readable(canvas, 0x58)) return;
    uint32_t top_slot = stack + 0x24;
    float top = MEMF(top_slot);
    if (!isfinite(top) || top >= 0.0f) return;
    const char *flag = getenv("BIOSHOCK_HUD_TARGET_TOP");
    if (flag && !strcmp(flag, "0")) return;

    int width, height, display_width, display_height;
    void_input_screen_size(&width, &height);
    if (width <= 0 || height <= 0 || MEMF(canvas + 0x50) != (float)width ||
        MEMF(canvas + 0x54) != (float)height ||
        !void_android_display_size(&display_width, &display_height)) return;

    float anchor_x = MEMF(stack + 0x90), anchor_y = MEMF(stack + 0x94);
    float bar_height = MEMF(stack + 0x4C);
    if (!(anchor_x >= 0.0f && anchor_x < width && anchor_y >= 0.0f && anchor_y < height &&
          bar_height > 0.0f)) return;

    int32_t x, y, output_width, output_height;
    r10_fit((uint32_t)width, (uint32_t)height, (uint32_t)display_width, (uint32_t)display_height,
            &x, &y, &output_width, &output_height);
    if (output_height <= 0) return;
    float inset = (float)height / (float)output_height;
    if (bar_height > (float)height - inset || !void_vm_writable(top_slot, sizeof(float))) return;
    MEMF(top_slot) = inset;
    static int logged;
    if (!logged) {
        void_log("[hud] projected health bar top %.2f -> %.2f (canvas %dx%d, output %dx%d)",
                 (double)top, (double)inset, width, height, output_width, output_height);
        logged = 1;
    }
}
