/* The port's render scale on BioShock's Direct3D 10 renderer, and the few Direct3D 9 / D3DX9 imports that
 * game code outside the Direct3D 9 renderer still reaches.
 *
 * Render scale (port setting "renderScale", 50-100 %): FD3DSceneRenderInterface10's scene begin
 * (sub_109B6FA0) shrinks the scene viewport inside the unchanged full-size HDR targets; the final
 * tonemap quad of its scene end (sub_109A66D0 at 0x109B7B69, a seam of tools/build_android.py) gets the
 * full output size, so it upscales the smaller scene into the back buffer before the HUD; the end
 * (sub_109B75A0) restores the viewport and re-applies it (sub_109A47D0) for the Flash HUD.  This is
 * the Direct3D 9 hook of bioshock_render.c with the offsets of the D3D10 classes
 * (research/d3d10-census.md: the scene object's +48 viewport and +52 render device, the render
 * device's back buffer size at +548/+552). */
#include "host.h"
#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

extern void sub_109B6FA0(void);
extern void sub_109B75A0(void);
extern void sub_109A66D0(void);
extern void sub_109B9CE0(void);

static int scene_percent = 100;
static int upscaler_mode;
static struct {
    uint32_t owner, renderer, viewport, dimensions[4], scaled[2];
    int output_resolved;
} scene;
/* The selected fullscreen dimensions when DXGI has allocated a native UI back buffer. */
extern int r10_scene_base_size(uint32_t w, uint32_t h, uint32_t base[2]) __attribute__((weak));
/* The native renderer's AMD FSR1 (android/render10). */
extern int r10_upscale_available(void) __attribute__((weak));
extern int r10_upscale_scene(uint32_t sw, uint32_t sh) __attribute__((weak));
/* The scene area while the scaled scene draws (passes on full-size targets keep to it). */
extern void r10_scene_area(uint32_t w, uint32_t h, uint32_t full_w, uint32_t full_h) __attribute__((weak));
static int scene_resolving;

void void_bioshock_render_scale(int percent)
{
    if (percent >= 50 && percent <= 100)
        __atomic_store_n(&scene_percent, percent, __ATOMIC_RELEASE);
}

/* 0 off (bilinear), 1 AMD FSR1. */
void void_bioshock_upscaler(int mode)
{
    if (mode >= 0 && mode <= 1 && __atomic_exchange_n(&upscaler_mode, mode, __ATOMIC_ACQ_REL) != mode)
        void_log("[render] upscaler %s", mode ? "FSR1" : "off");
}
int void_bioshock_upscaler_mode(void) { return __atomic_load_n(&upscaler_mode, __ATOMIC_ACQUIRE); }
int void_bioshock_scene_resolving(void) { return scene_resolving; }
int void_bioshock_scene_percent(void) { return scene.owner ? __atomic_load_n(&scene_percent, __ATOMIC_ACQUIRE) : 100; }

static int render_member(uint32_t address, uint32_t bytes)
{
    return address >= 0x10000u && address <= UINT32_MAX - bytes && void_vm_writable(address, bytes);
}

/* FCameraSceneNode's second perspective matrix draws the weapon and plasmid. The stock
 * Hor+ world view must not widen this authored horizontal framing: doing so exposes
 * the ends of the first-person arms and makes the weapon appear too far away. */
void void_bioshock_weapon_projection(uint32_t node, uint32_t args)
{
    if (!render_member(node, 20) || !render_member(args, 16)) return;
    uint32_t viewport = MEM32(node + 16);
    if (!render_member(viewport, 136)) return;
    uint32_t config = MEM32(viewport + 132);
    if (!render_member(config, 148) || MEM32(config + 144)) return;
    float half_angle = MEMF(args), aspect = MEMF(args + 12);
    if (!(half_angle > 0 && half_angle < 1.57f && aspect > 0 && isfinite(aspect))) return;
    float scaled = atanf(tanf(half_angle) * ((4.0f / 3.0f) / aspect));
    MEMF(args) = MEMF(args + 4) = scaled;
}

static uint32_t scene_divisor(uint32_t width, uint32_t height)
{
    while (height) {
        uint32_t remainder = width % height;
        width = height;
        height = remainder;
    }
    return width;
}

/* FD3DRenderDevice10 has obtained the physical texture description. Propagate that
 * extent to the depth buffer, scene targets and UWindowsViewport::ResizeViewport.
 * The chosen mode was already stored separately by the game before creating DXGI. */
void void_bioshock_native_viewport(uint32_t frame)
{
    uint32_t width = MEM32(frame - 0x108), height = MEM32(frame - 0x104), base[2];
    if (!r10_scene_base_size || !r10_scene_base_size(width, height, base)) return;
    MEM32(frame - 0x68) = MEM32(frame - 0x24) = width;
    MEM32(frame - 0x64) = MEM32(frame - 0x1C) = height;
}

/* UWindowsViewport writes its fullscreen dimensions to the client just before
 * SaveConfig. Keep the mode that the player selected in FullscreenViewportX/Y. */
void void_bioshock_store_fullscreen_mode(uint32_t client, uint32_t width, uint32_t height)
{
    uint32_t base[2] = {width, height};
    if (r10_scene_base_size) (void)r10_scene_base_size(width, height, base);
    MEM32(client + 0x88) = base[0];
    MEM32(client + 0x8C) = base[1];
}

static void scene_begin(void)
{
    uint32_t owner = g_ecx;
    int percent = __atomic_load_n(&scene_percent, __ATOMIC_ACQUIRE);
    if (!scene.owner && render_member(owner, 56) && !MEM32(owner + 4) &&
        void_vm_readable(g_esp, 8) && MEM32(g_esp + 4)) {
        uint32_t viewport = MEM32(owner + 48), renderer = MEM32(owner + 52);
        if (render_member(viewport, 36) && render_member(renderer, 568) &&
            !MEM32(viewport + 12) && !MEM32(viewport + 16) &&
            MEM32(viewport + 20) == MEM32(renderer + 548) &&
            MEM32(viewport + 24) == MEM32(renderer + 552) &&
            MEM32(viewport + 20) >= 8 && MEM32(viewport + 24) >= 8 &&
            MEM32(viewport + 20) <= 8192 && MEM32(viewport + 24) <= 8192) {
            uint32_t width = MEM32(viewport + 20), height = MEM32(viewport + 24);
            uint32_t base[2] = {width, height};
            if (r10_scene_base_size) (void)r10_scene_base_size(width, height, base);
            uint32_t divisor = scene_divisor(base[0], base[1]);
            uint32_t units = (divisor * (uint32_t)percent + 50) / 100;
            uint32_t w = base[0] / divisor * units, h = base[1] / divisor * units;
            if (w == width && h == height) { sub_109B6FA0(); return; }
            scene.owner = owner; scene.renderer = renderer; scene.viewport = viewport;
            scene.output_resolved = 0;
            memcpy(scene.dimensions, GPTR(viewport + 12), sizeof scene.dimensions);
            MEM32(viewport + 20) = w;
            MEM32(viewport + 24) = h;
            scene.scaled[0] = w; scene.scaled[1] = h;
            if (r10_scene_area) r10_scene_area(w, h, scene.dimensions[2], scene.dimensions[3]);
            static uint32_t reported[5];
            uint32_t sizes[] = {base[0], base[1], width, height, (uint32_t)percent};
            if (memcmp(sizes, reported, sizeof sizes)) {
                void_log("[render] scene scale %d%%: %ux%u -> %ux%u; HUD %ux%u",
                         percent, base[0], base[1], w, h, width, height);
                memcpy(reported, sizes, sizeof sizes);
            }
        }
    }
    sub_109B6FA0();
}

/* The seam at 0x109B7B69: the scene end's final tonemap quad, before the HUD.  Bilinear: the quad gets the
 * full output size and stretches the scene.  FSR1: the quad keeps the scene's size (the top-left of the
 * back buffer) and the native renderer upscales that region into the whole back buffer. */
void void_bioshock_resolve_quad10(void)
{
    int ours = scene.owner && scene_resolving && g_ecx == scene.viewport;
    int fsr = ours && __atomic_load_n(&upscaler_mode, __ATOMIC_ACQUIRE) >= 1 && r10_upscale_available && r10_upscale_scene &&
              r10_upscale_available();
    if (ours && !fsr && void_vm_writable(g_esp, 68)) {
        MEM32(g_esp + 28) = scene.dimensions[2];
        MEM32(g_esp + 32) = scene.dimensions[3];
        scene.output_resolved = 1;
    }
    if (ours && r10_scene_area) r10_scene_area(0, 0, 0, 0);   /* the quad writes the whole back buffer */
    int previous = scene_resolving;
    scene_resolving = 2;
    sub_109A66D0();
    scene_resolving = previous;
    if (fsr) {
        static int reported = -1;
        int done = r10_upscale_scene(scene.scaled[0], scene.scaled[1]);
        scene.output_resolved = done;
        if (reported != done) {
            void_log("[render] FSR1 %ux%u -> %ux%u %s", scene.scaled[0], scene.scaled[1], scene.dimensions[2], scene.dimensions[3],
                     done ? "upscaled" : "FAILED");
            reported = done;
        }
    }
}

static int full_effects(void)
{
    const char *flag = getenv("BIOSHOCK_R10_FULL_EFFECTS");
    return !flag || strcmp(flag, "0");
}

/* After the tonemap has filled the back buffer, a viewport, scissor or copy box that is still the
 * scaled scene rectangle on a full-size target belongs to a pass the scene-size ri would clip to
 * the top-left quarter. sub_109A66D0 reloads the device viewport from the live ri immediately
 * before every blit, so the guest ri has to stay at the output size as well (scene_end writes the
 * saved full dimensions back before the HUD). Bloom targets whose own size is the scene size are
 * left alone: target_w/h must be the output. */
int void_bioshock_expand_output_rect(const char *kind, uint32_t x, uint32_t y, uint32_t *w, uint32_t *h,
                                    uint32_t target_w, uint32_t target_h)
{
    if (!kind || !w || !h || !scene.owner || !scene.output_resolved) return 0;
    if (target_w != scene.dimensions[2] || target_h != scene.dimensions[3]) return 0;
    int scaled = !x && !y && *w == scene.scaled[0] && *h == scene.scaled[1] &&
                 (scene.scaled[0] != scene.dimensions[2] || scene.scaled[1] != scene.dimensions[3]);
    int expand = scaled && scene_resolving != 2 && full_effects();
    static struct { char kind[12]; uint32_t x, y, w, h, tw, th, expand; } seen[16];
    static unsigned nseen;
    static uint32_t seen_for_w, seen_for_h;
    if (seen_for_w != scene.dimensions[2] || seen_for_h != scene.dimensions[3]) {
        nseen = 0;
        seen_for_w = scene.dimensions[2];
        seen_for_h = scene.dimensions[3];
    }
    unsigned i;
    for (i = 0; i < nseen; ++i)
        if (!strncmp(seen[i].kind, kind, sizeof seen[i].kind) && seen[i].x == x && seen[i].y == y &&
            seen[i].w == *w && seen[i].h == *h && seen[i].tw == target_w && seen[i].th == target_h &&
            seen[i].expand == (uint32_t)expand)
            break;
    if (i == nseen && nseen < sizeof seen / sizeof seen[0]) {
        strncpy(seen[nseen].kind, kind, sizeof seen[nseen].kind - 1);
        seen[nseen].x = x; seen[nseen].y = y; seen[nseen].w = *w; seen[nseen].h = *h;
        seen[nseen].tw = target_w; seen[nseen].th = target_h; seen[nseen].expand = (uint32_t)expand;
        void_log("[render] post-resolve %s %u,%u %ux%u on %ux%u%s", kind, x, y, *w, *h, target_w, target_h,
                 expand ? " -> output" : "");
        ++nseen;
    }
    if (!expand) return 0;
    *w = scene.dimensions[2];
    *h = scene.dimensions[3];
    return 1;
}

/* EndScene's post-tonemap effects copy from, then draw into, the resolved back buffer.
 * Give their context the output extent and leave the guest viewport there: the blit resets the
 * device viewport from this ri, so restoring the scene size draws each pass into the top-left quarter. */
void void_bioshock_post_effect_context10(void)
{
    uint32_t viewport = scene.viewport;
    uint32_t context = g_ecx;
    int expand = scene.owner && scene_resolving == 1 && scene.output_resolved && full_effects() &&
        void_vm_readable(g_esp, 12) && MEM32(g_esp + 4) == viewport &&
        MEM32(viewport + 20) == scene.scaled[0] && MEM32(viewport + 24) == scene.scaled[1];
    if (expand) {
        MEM32(viewport + 20) = scene.dimensions[2];
        MEM32(viewport + 24) = scene.dimensions[3];
    }
    sub_109B9CE0();
    if (expand && void_vm_readable(context, 0x28)) {
        static uint32_t reported[4];
        uint32_t sizes[] = {scene.dimensions[2], scene.dimensions[3], scene.scaled[0], scene.scaled[1]};
        if (memcmp(sizes, reported, sizeof sizes)) {
            void_log("[render] post-tonemap effects %ux%u (scene %ux%u, uv %.3fx%.3f, target %ux%u)",
                     MEM32(context + 0x10), MEM32(context + 0x14), scene.scaled[0], scene.scaled[1],
                     MEMF(context + 0x20), MEMF(context + 0x24), MEM32(context + 0x18), MEM32(context + 0x1C));
            memcpy(reported, sizes, sizeof sizes);
        }
    }
}

static void scene_end(void)
{
    uint32_t owner = g_ecx;
    scene_resolving = 1;
    sub_109B75A0();
    scene_resolving = 0;
    if (r10_scene_area) r10_scene_area(0, 0, 0, 0);
    if (scene.owner != owner) return;
    memcpy(GPTR(scene.viewport + 12), scene.dimensions, sizeof scene.dimensions);
    /* Write the saved full viewport back and re-apply it before the HUD draws. */
    void_regs saved;
    void_regs_save(&saved);
    (void)void_call_guest_this(0x109A47D0u, scene.viewport, 0, NULL);
    void_regs_load(&saved);
    scene.owner = 0;
}

void void_bioshock_render_register(void)
{
    if (!void_dispatch_find(0x109B6FA0u) || !void_dispatch_find(0x109B75A0u))
        void_fatal("original D3D10 scene render interface is not lifted");
    void_dispatch_add(0x109B6FA0u, scene_begin);
    void_dispatch_add(0x109B75A0u, scene_end);
}

/* ------------------------------------------------------------------ Direct3D 9 and D3DX9 leftovers */
/* The Direct3D 9 renderer is not used: Direct3DCreate9 fails, so the engine's DX9 probe reports no
 * Direct3D 9 (the renderer of the profile is D3DDrv10.D3DRenderDevice10). */
WINAPI_EXPORT("d3d9.dll", Direct3DCreate9, 1)
{
    void_log("[render] Direct3DCreate9(%u): the port renders with Direct3D 10 only", ARG(0));
    return 0;
}

/* BioShock's August 2007 D3DX33 imports outside the Direct3D 9 renderer. */
WINAPI_EXPORT("d3dx9_33.dll", D3DXVec3Normalize, 2)
{
    uint32_t out = ARG(0), in = ARG(1);
    if (!out || !in || !void_vm_readable(in, 12) || !void_vm_writable(out, 12)) return 0;
    float v[3];
    memcpy(v, GPTR(in), sizeof v);
    float square = v[0] * v[0] + v[1] * v[1] + v[2] * v[2];
    if (!(square >= FLT_EPSILON * FLT_EPSILON)) {
        memset(GPTR(out), 0, 12);
        return out;
    }
    if (isinf(square)) {
        /* D3DX33's reciprocal-square-root refinement yields indefinite. */
        uint32_t indefinite = 0xffc00000u;
        for (unsigned i = 0; i < 3; ++i) memcpy(GPTR(out + 4u * i), &indefinite, 4);
        return out;
    }
    float length = sqrtf(square);
    float scale = 1.0f / length;
    for (unsigned i = 0; i < 3; ++i) v[i] *= scale;
    memcpy(GPTR(out), v, sizeof v);
    return out;
}

WINAPI_EXPORT("d3dx9_33.dll", D3DXFloat16To32Array, 3)
{
    uint32_t out = ARG(0), in = ARG(1), count = ARG(2);
    if (count && (!out || !in || !void_vm_readable(in, count * 2u) || !void_vm_writable(out, count * 4u)))
        return 0;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t half = MEM16(in + 2u * i), sign = (half & 0x8000u) << 16;
        uint32_t exponent = (half >> 10) & 31u, mantissa = half & 1023u, value;
        if (!exponent) {
            if (!mantissa) value = sign;
            else {
                int adjusted = -14;
                while (!(mantissa & 0x400u)) { mantissa <<= 1; --adjusted; }
                mantissa &= 1023u;
                value = sign | ((uint32_t)(adjusted + 127) << 23) | (mantissa << 13);
            }
        } else {
            value = sign | ((exponent + 112u) << 23) | (mantissa << 13);
        }
        MEM32(out + 4u * i) = value;
    }
    return out;
}

/* The seam of the Direct3D 9 renderer's tonemap (tools/lift_game.py, 0x10D81097) stays in its lifted,
 * never reached code; it calls the original. */
extern void sub_10D72190(void);
void void_bioshock_resolve_quad(void) { sub_10D72190(); }
