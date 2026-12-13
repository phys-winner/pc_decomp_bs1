/* Input state: what Android touch controls (or a test script) produce, kept
 * as Win32 virtual keys, DirectInput scan codes, a relative mouse and an
 * absolute cursor. Host threads record events; guest message APIs and
 * DirectInput read them under the machine lock. */
#include "host.h"
#include "input.h"
#include <math.h>
#ifdef UT3_ANDROID_APP
#include <jni.h>
#endif

static pthread_mutex_t input_lock = PTHREAD_MUTEX_INITIALIZER;
static int screen_w = 1280, screen_h = 720;
static int cursor_x = 640, cursor_y = 360;
static int cursor_clip_active;
static int32_t cursor_clip[4];
static int pointer_seen;
static uint64_t pointer_moved_ns;
static uint8_t vk_down[256], vk_toggle[256];
static uint8_t dik_down[256];
static uint8_t physical_keys[256], touch_keys[256], touch_key_ledger[256];
static uint8_t physical_buttons[8], touch_buttons[8], touch_button_ledger[8];
/* UI intent may be released before its ordered DOWN reaches the guest. */
static uint8_t ui_mouse_buttons[8];
static uint8_t touch_key_latched[256], touch_mouse_latched[8];
static int touch_dispatch;
static float touch_remainder_x, touch_remainder_y;
/* DirectInput mouse X/Y records carry 1/MOUSE_SUBCOUNTS counts. The lifted
 * consumer scales its per-axis gains by the same exact power of two (seam
 * 0x10D9EEAD in tools/lift_game.py), so a whole count yields the original
 * float, while touch look keeps the fraction of a count that used to wait for
 * the next whole step (one count turns the camera 0.34 degrees). Touch look
 * reaches the game as one X and one Y record per read; the cursor and window
 * messages keep whole counts. */
#define MOUSE_SUBCOUNTS 16
#define TOUCH_LOOK_LIMIT (1 << 24)
static int32_t touch_look_x, touch_look_y, touch_whole_x, touch_whole_y;
float void_input_mouse_record_unit(void) { return 1.0f / MOUSE_SUBCOUNTS; }
static int32_t touch_mouse_dx, touch_mouse_dy;
static int16_t touch_stick_x, touch_stick_y;
/* Held action bits from Java; bit 27 is BioShock's PC weapon-selection Shift. */
#define TOUCH_ACTION_BITS 32u
#define TOUCH_PICKER (1u << 27)
static uint16_t touch_pad_buttons;
/* The HUD radial pauses the game. The shoulder stays down until the VM pump
 * closes the movie, so a lost release cannot leave ForcePause stuck. */
static int radial_commit, radial_close_pending, radial_reopen;
static int radial_mode = -1, radial_mode_request = -1;
extern void void_bioshock_radial_close(int commit) __attribute__((weak));
extern void void_bioshock_radial_drive(int mode) __attribute__((weak));
static int16_t touch_right_x, touch_right_y;
static int32_t touch_gyro_x, touch_gyro_y;
/* The stick as Java sent it, before the axis dead-zone compensation, and the
 * left stick the pad last reported (look steering recomputes it per read). */
static float touch_move_x, touch_move_y;
static int16_t touch_pad_x, touch_pad_y;
static int16_t touch_pad_rx, touch_pad_ry;
/* Script details which never reset input: weapon bar slots, vehicle flags. */
static uint32_t touch_weapon_slots, touch_vehicle_flags, touch_ios_choices[2];
extern void void_touch_ios_choices(uint32_t out[2]) __attribute__((weak));
extern unsigned void_touch_inventory(uint32_t out[TOUCH_INVENTORY_WORDS], uint32_t flags) __attribute__((weak));
extern int void_touch_inventory_request(uint32_t request, uint32_t expected_class) __attribute__((weak));
static struct {
    uint32_t words[TOUCH_INVENTORY_WORDS];
    unsigned size;
    uint64_t context;
} touch_inventory;
static uint32_t weapon_item_class;
static uint64_t weapon_item_context, weapon_item_serial;
/* Weapon mailbox request waiting for the VM-owned pump; a preview is shown. */
static uint32_t weapon_pending;
static int weapon_previewing;
extern int void_touch_game_details(uint32_t out[2]) __attribute__((weak));
extern int void_bioshock_touch_enabled(void) __attribute__((weak));
/* Overlay visibility. Turning it off releases a gesture that was holding a
 * now-hidden button. Later touches still look, move, and drive the virtual pad. */
static int touch_overlay_shown(void)
{
    return !void_bioshock_touch_enabled || void_bioshock_touch_enabled();
}
extern int void_touch_weapon_request(uint32_t request) __attribute__((weak));
extern int void_touch_steer(float out[3], uint32_t *flags) __attribute__((weak));
static uint32_t touch_packet, touch_held;
/* Last touch input (input.c pad section compares it with the physical pad's). */
static uint64_t touch_active_ns;
/* WM_KEYDOWN delivered to the guest queue without a later WM_KEYUP, by the
 * posted wParam. Original WndProc 00A1139C sends InputKey(IE_Released) for
 * every WM_KEYUP, so a release ledger UP for a key the guest already saw
 * released reaches whichever original scene opened in between: the
 * MidGameMenu opened by Escape's own release closes on that second release. */
static uint8_t guest_key_down[256];
static int touch_connected;
static int touch_pad_announced;
static uint32_t touch_epoch = 1;
static int touch_blocked;
static int32_t touch_wheel;
static int32_t touch_wheel_pending;
static uint64_t touch_wheel_ready_ns;
static uint64_t touch_cursor_context;
static int touch_game_active, touch_game_seen, touch_game_logged;
static int touch_vehicle = -1;
static uint32_t touch_game_snapshot[4];
extern int void_touch_game_read(uint32_t out[4]) __attribute__((weak));
extern int void_touch_shader_menu(void) __attribute__((weak));
extern int r10_shader_warm_progress(uint32_t *done, uint32_t *total) __attribute__((weak));
extern int void_touch_gamepad_present(void) __attribute__((weak));
extern int void_touch_ui_mouse(uint32_t out[2]) __attribute__((weak));
extern int void_touch_ui_position(int x, int y) __attribute__((weak));
extern int void_touch_ui_button_state(void) __attribute__((weak));
extern void void_bioshock_settings_poll(void) __attribute__((weak));
extern int void_touch_ui_control(void) __attribute__((weak));
extern int void_touch_ui_scroll(int steps) __attribute__((weak));
extern int void_machine_is_owned(void) __attribute__((weak));
static void touch_observe_game(void);
static void touch_reset_locked(void);
static int touch_releasing;
static int ui_logical_x, ui_logical_y, ui_waiting, ui_wait_x, ui_wait_y;
static int ui_wait_physical, ui_button_physical;
static uint32_t ui_wait_epoch;
static uint64_t ui_logical_context, ui_wait_context, ui_wait_started;
static int ui_probe_status=-1,ui_scroll_pending;
static uint64_t ui_probe_context;
static uint32_t ui_probe_epoch;
static int ui_target_clear;
static uint32_t ui_ack_x, ui_ack_y;
static uint64_t ui_ack_context;
static int ui_ack_valid;
static int ui_button_waiting, ui_button_expected, ui_button_x, ui_button_y;
static uint32_t ui_button_epoch;
static uint64_t ui_button_context, ui_button_started;
#define UI_PROBE UINT32_C(0x40000000)
#define UI_SCROLL UINT32_C(0x40000001)
#define UI_SCROLL_ACK UINT32_C(0x40000002)
#define UI_END UINT32_C(0x40000003)
/* Pressed since the last snapshot: a tap shorter than a frame (a touch
 * button, a slow map frame) is still seen once by a game that polls with
 * GetDeviceState, as GetAsyncKeyState's "pressed since" bit does on Windows. */
static uint8_t dik_latched[256], mouse_latched[8];
static int32_t mouse_dx, mouse_dy, mouse_dz;
static uint8_t mouse_buttons[8];
static uint64_t physical_mouse_ns;
static uint64_t physical_mouse_context;
static unsigned physical_mouse_seen_buttons, physical_mouse_target_buttons;
static float physical_mouse_x_fraction, physical_mouse_y_fraction;
static int32_t physical_mouse_look_x, physical_mouse_look_y;
static int32_t physical_mouse_dx, physical_mouse_dy;
static uint32_t sequence;

#define RING 256
typedef struct { void_input_event e[RING]; uint8_t touch[RING]; int head, count, overflow; } ring_t;
static ring_t key_ring, mouse_ring;

typedef struct { uint32_t msg, wparam, lparam; int touch; uint64_t context; } pending_t;
static pending_t pending[512];
static int pending_count;
static int ui_message(uint32_t message)
{ return (message>=UI_PROBE && message<=UI_END) || (message>=0x200u && message<=0x208u); }

static int pointer_ui_message(pending_t event)
{
    return (event.context & 3u) == 3u && (ui_message(event.msg) ||
        (!event.touch && event.msg >= 0x20Au && event.msg <= 0x20Cu));
}

static void clip_bounds_locked(int32_t rect[4])
{
    rect[0] = rect[1] = 0; rect[2] = screen_w; rect[3] = screen_h;
    if (!cursor_clip_active) return;
    if (cursor_clip[0] > rect[0]) rect[0] = cursor_clip[0];
    if (cursor_clip[1] > rect[1]) rect[1] = cursor_clip[1];
    if (cursor_clip[2] < rect[2]) rect[2] = cursor_clip[2];
    if (cursor_clip[3] < rect[3]) rect[3] = cursor_clip[3];
    if (rect[0] > rect[2] || rect[1] > rect[3]) {
        rect[0] = rect[1] = 0; rect[2] = screen_w; rect[3] = screen_h;
    }
}

static void clamp_point_locked(int64_t x, int64_t y, int *out_x, int *out_y)
{
    int32_t rect[4]; clip_bounds_locked(rect);
    /* Ordered branches reproduce Win32's zero-width rectangle behavior:
     * below left maps to left; at/above right maps to right-1. */
    if (x < rect[0]) x = rect[0]; else if (x >= rect[2]) x = (int64_t)rect[2] - 1;
    if (y < rect[1]) y = rect[1]; else if (y >= rect[3]) y = (int64_t)rect[3] - 1;
    *out_x = x < 0 ? 0 : x >= screen_w ? screen_w - 1 : (int)x;
    *out_y = y < 0 ? 0 : y >= screen_h ? screen_h - 1 : (int)y;
}

static void clamp_cursor_locked(int64_t x, int64_t y)
{
    clamp_point_locked(x,y,&cursor_x,&cursor_y);
}

/* Private user32/input interface: host pointers, no new shared header. */
int void_input_clip_cursor(const int32_t *rect)
{
    if (rect && (rect[0] > rect[2] || rect[1] > rect[3])) return 0;
    pthread_mutex_lock(&input_lock);
    cursor_clip_active = rect != NULL;
    if (rect) memcpy(cursor_clip, rect, sizeof cursor_clip);
    clamp_cursor_locked(cursor_x, cursor_y);
    pthread_mutex_unlock(&input_lock);
    return 1;
}

void void_input_clip_bounds(int32_t rect[4])
{
    pthread_mutex_lock(&input_lock); clip_bounds_locked(rect); pthread_mutex_unlock(&input_lock);
}

void void_input_screen_size(int *w, int *h)
{
    pthread_mutex_lock(&input_lock);
    *w = screen_w; *h = screen_h;
    pthread_mutex_unlock(&input_lock);
}
void void_input_set_screen_size(int w, int h)
{
    if (w <= 0 || h <= 0) return;
    pthread_mutex_lock(&input_lock);
    int changed = screen_w != w || screen_h != h;
    /* Reset may follow a guest SetWindowPos, so its old render extent is a
     * stronger full-window clip reference than the already changed window. */
    if (cursor_clip_active && !cursor_clip[0] && !cursor_clip[1] &&
        cursor_clip[2] == screen_w && cursor_clip[3] == screen_h) {
        cursor_clip[2] = w; cursor_clip[3] = h;
    }
    screen_w = w; screen_h = h;
    /* A new backbuffer (graphics apply) must not keep a stall block forever.
     * The same size is a no-op: tests set the size often without a reset. */
    if (changed) touch_blocked = 0;
    clamp_cursor_locked(cursor_x, cursor_y);
    pthread_mutex_unlock(&input_lock);
}

void void_input_resize_window_clip(int x, int y, int old_w, int old_h, int w, int h)
{
    pthread_mutex_lock(&input_lock);
    if (cursor_clip_active && cursor_clip[0] == x && cursor_clip[1] == y &&
        cursor_clip[2] == (int64_t)x + old_w && cursor_clip[3] == (int64_t)y + old_h) {
        cursor_clip[0] = cursor_clip[1] = 0;
        cursor_clip[2] = w; cursor_clip[3] = h;
        clamp_cursor_locked(cursor_x, cursor_y);
    }
    pthread_mutex_unlock(&input_lock);
}

void void_input_cursor(uint32_t *x, uint32_t *y)
{
    pthread_mutex_lock(&input_lock);
    *x = (uint32_t)cursor_x; *y = (uint32_t)cursor_y;
    pthread_mutex_unlock(&input_lock);
}

int void_input_pointer(uint32_t *x, uint32_t *y, uint64_t *moved_ns)
{
    pthread_mutex_lock(&input_lock);
    *x = (uint32_t)cursor_x; *y = (uint32_t)cursor_y; *moved_ns = pointer_moved_ns;
    int seen = pointer_seen;
    pthread_mutex_unlock(&input_lock);
    return seen;
}

void void_input_set_cursor(int x, int y)
{
    pthread_mutex_lock(&input_lock);
    clamp_cursor_locked(x, y);
    pthread_mutex_unlock(&input_lock);
}

int16_t void_input_key_state(uint32_t vk)
{
    pthread_mutex_lock(&input_lock);
    int16_t s = (int16_t)((vk_down[vk & 0xFF] ? 0x8000 : 0) | (vk_toggle[vk & 0xFF] & 1));
    pthread_mutex_unlock(&input_lock);
    return s;
}

void void_input_set_keyboard(const uint8_t keys[256])
{
    pthread_mutex_lock(&input_lock);
    memset(dik_down, 0, sizeof dik_down);
    for (int i = 0; i < 256; ++i) {
        vk_down[i] = (uint8_t)(keys[i] >> 7);
        vk_toggle[i] = (uint8_t)(keys[i] & 1);
        uint32_t dik = void_vk_to_dik((uint32_t)i);
        if (dik) dik_down[dik] = keys[i] & 0x80;
    }
    pthread_mutex_unlock(&input_lock);
}

uint32_t void_input_vk_char(uint32_t vk)
{
    int shift = vk_down[0x10] != 0;
    if (vk >= 'A' && vk <= 'Z') return shift ? vk : vk + 32;
    if (vk >= '0' && vk <= '9') return vk;
    switch (vk) {
    case 0x20: return ' ';
    case 0x0D: return '\r';
    case 0x08: return 8;
    case 0x1B: return 27;
    case 0x09: return '\t';
    case 0xBD: return shift ? '_' : '-';
    case 0xBB: return shift ? '+' : '=';
    case 0xBE: return shift ? '>' : '.';
    case 0xBC: return shift ? '<' : ',';
    case 0xBF: return shift ? '?' : '/';
    case 0xBA: return shift ? ':' : ';';
    case 0xDE: return shift ? '"' : '\'';
    case 0xC0: return shift ? '~' : '`';
    default: return 0;
    }
}

/* Virtual key -> DirectInput scan code (DIK_*). */
uint32_t void_vk_to_dik(uint32_t vk)
{
    static const uint8_t letters[26] = {
        0x1E,0x30,0x2E,0x20,0x12,0x21,0x22,0x23,0x17,0x24,0x25,0x26,0x32,
        0x31,0x18,0x19,0x10,0x13,0x1F,0x14,0x16,0x2F,0x11,0x2D,0x15,0x2C };
    static const uint8_t digits[10] = { 0x0B,0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0A };
    if (vk >= 'A' && vk <= 'Z') return letters[vk - 'A'];
    if (vk >= '0' && vk <= '9') return digits[vk - '0'];
    if (vk >= 0x70 && vk <= 0x79) return 0x3B + (vk - 0x70);   /* F1..F10 */
    static const uint8_t numpad[10] = {0x52,0x4F,0x50,0x51,0x4B,0x4C,0x4D,0x47,0x48,0x49};
    if (vk >= 0x60 && vk <= 0x69) return numpad[vk - 0x60];
    switch (vk) {
    case 0x90: return 0x45;   /* NUMLOCK */
    case 0x91: return 0x46;   /* SCROLL */
    case 0x14: return 0x3A;   /* CAPSLOCK */
    case 0x2C: return 0xB7;   /* SYSRQ */
    case 0x6A: return 0x37;   /* MULTIPLY */
    case 0x6B: return 0x4E;   /* ADD */
    case 0x6C: return 0xB3;   /* SEPARATOR (DIK_NUMPADCOMMA) */
    case 0x6D: return 0x4A;   /* SUBTRACT */
    case 0x6E: return 0x53;   /* DECIMAL */
    case 0x6F: return 0xB5;   /* DIVIDE */
    case 0x0C: return 0x9C;   /* NUM_ENTER (private VK, distinct from RETURN) */
    case 0x7A: return 0x57;   /* F11 */
    case 0x7B: return 0x58;   /* F12 */
    case 0x1B: return 0x01;   /* ESCAPE */
    case 0x0D: return 0x1C;   /* RETURN */
    case 0x20: return 0x39;   /* SPACE */
    case 0x09: return 0x0F;   /* TAB */
    case 0x08: return 0x0E;   /* BACK */
    case 0x10: case 0xA0: return 0x2A;   /* LSHIFT */
    case 0xA1: return 0x36;   /* RSHIFT */
    case 0x11: case 0xA2: return 0x1D;   /* LCONTROL */
    case 0xA3: return 0x9D;   /* RCONTROL */
    case 0x12: case 0xA4: return 0x38;   /* LMENU */
    case 0xA5: return 0xB8;   /* RMENU */
    case 0x25: return 0xCB;   /* LEFT */
    case 0x26: return 0xC8;   /* UP */
    case 0x27: return 0xCD;   /* RIGHT */
    case 0x28: return 0xD0;   /* DOWN */
    case 0x21: return 0xC9;   /* PRIOR (Page Up) */
    case 0x22: return 0xD1;   /* NEXT (Page Down) */
    case 0x24: return 0xC7;   /* HOME */
    case 0x23: return 0xCF;   /* END */
    case 0x2D: return 0xD2;   /* INSERT */
    case 0x2E: return 0xD3;   /* DELETE */
    case 0xBD: return 0x0C;   /* MINUS */
    case 0xBB: return 0x0D;   /* EQUALS */
    case 0xC0: return 0x29;   /* GRAVE */
    case 0xBA: return 0x27;   /* SEMICOLON */
    case 0xDE: return 0x28;   /* APOSTROPHE */
    case 0xBC: return 0x33;   /* COMMA */
    case 0xBE: return 0x34;   /* PERIOD */
    case 0xBF: return 0x35;   /* SLASH */
    case 0xDB: return 0x1A;   /* LBRACKET */
    case 0xDD: return 0x1B;   /* RBRACKET */
    case 0xDC: return 0x2B;   /* BACKSLASH */
    case 0x13: return 0xC5;   /* PAUSE */
    default: return 0;
    }
}

static void ring_push(ring_t *r, uint32_t ofs, uint32_t data)
{
    /* Buffered DI history never blocks messages or immediate device state.
     * Preserve the unread prefix and report any omitted newer history. */
    if (r->count == RING) { r->overflow = 1; return; }
    void_input_event *e = &r->e[(r->head + r->count) % RING];
    r->touch[(r->head + r->count) % RING] = (uint8_t)(touch_dispatch != 0);
    e->ofs = ofs; e->data = data; e->time = void_tick_ms(); e->seq = ++sequence;
    ++r->count;
}

static void touch_wheel_flush_locked(void);

static int ring_take(ring_t *r, void_input_event *out, int max, int peek, int *overflow)
{
    pthread_mutex_lock(&input_lock);
    if (r == &mouse_ring) touch_wheel_flush_locked();
    if (r == &mouse_ring && (physical_mouse_look_x || physical_mouse_look_y)) {
        if (physical_mouse_look_x) ring_push(r, 0, (uint32_t)physical_mouse_look_x);
        if (physical_mouse_look_y) ring_push(r, 4, (uint32_t)physical_mouse_look_y);
        physical_mouse_look_x = physical_mouse_look_y = 0;
    }
    if (r == &mouse_ring && (touch_look_x || touch_look_y)) {
        int was = touch_dispatch;
        touch_dispatch = (int)touch_epoch;
        if (touch_look_x) ring_push(r, 0, (uint32_t)touch_look_x);
        if (touch_look_y) ring_push(r, 4, (uint32_t)touch_look_y);
        touch_dispatch = was;
        touch_look_x = touch_look_y = 0;
    }
    if (max < 0) max = 0;
    int n = r->count < max ? r->count : max;
    if (out) for (int i = 0; i < n; ++i) out[i] = r->e[(r->head + i) % RING];
    if (overflow) *overflow = r->overflow;
    if (!peek) { r->head = (r->head + n) % RING; r->count -= n; r->overflow = 0; }
    pthread_mutex_unlock(&input_lock);
    return n;
}

static void pend(uint32_t msg, uint32_t wparam, uint32_t lparam)
{
    if (pending_count < 512) {
        uint64_t context=0;
        if (touch_dispatch && !touch_releasing && touch_game_active &&
            (touch_cursor_context&3u)==3u && msg>=0x200u && msg<=0x208u)
            context=touch_cursor_context;
        pending[pending_count]=(pending_t){msg,wparam,lparam,touch_dispatch,context};++pending_count;
    }
}

static uint32_t ui_point_locked(void)
{
    if (ui_logical_context!=touch_cursor_context) {
        ui_logical_context=touch_cursor_context;
        ui_logical_x=cursor_x;ui_logical_y=cursor_y;
    }
    return ((uint32_t)(ui_logical_y&0xFFFF)<<16)|(uint32_t)(ui_logical_x&0xFFFF);
}

static int ui_near(int a, int b)
{
    return a >= b - 2 && a <= b + 2;
}

static void ui_feedback_motion_locked(int target_x, int target_y, const uint32_t xy[2])
{
    int dx = target_x - (int)xy[0], dy = target_y - (int)xy[1];
    if (ui_near(dx, 0) && ui_near(dy, 0)) return;
    int old_dispatch = touch_dispatch;
    touch_dispatch = (int)touch_epoch;
    int mx = dx < 0 ? -1 : dx > 0, my = dy < 0 ? -1 : dy > 0;
    mouse_dx += mx; mouse_dy += my;
    touch_mouse_dx += mx; touch_mouse_dy += my;
    if (mx) ring_push(&mouse_ring, 0, (uint32_t)(mx * MOUSE_SUBCOUNTS));
    if (my) ring_push(&mouse_ring, 4, (uint32_t)(my * MOUSE_SUBCOUNTS));
    touch_dispatch = old_dispatch;
}

/* WM_MOUSE* low-word flags describe the state after this event. */
static uint32_t mouse_wparam_locked(void)
{
    return (mouse_buttons[0] ? 0x0001u : 0) | (mouse_buttons[1] ? 0x0002u : 0) |
           (vk_down[0x10] ? 0x0004u : 0) | (vk_down[0x11] ? 0x0008u : 0) |
           (mouse_buttons[2] ? 0x0010u : 0) | (mouse_buttons[3] ? 0x0020u : 0) |
           (mouse_buttons[4] ? 0x0040u : 0);
}

static uint32_t ui_mouse_wparam_locked(void)
{
    uint32_t flags=mouse_wparam_locked()&~(1u|2u|16u|32u|64u);
    static const uint8_t bits[5]={1,2,16,32,64};
    for(unsigned i=0;i<5;++i)
        if(physical_buttons[i] || touch_buttons[i]) flags|=bits[i];
    return flags;
}

/* A modifier arrives as its generic VK (VK_CONTROL from a scan code or a
 * script) or a sided one; a keyboard's key is a sided key. Windows keeps the
 * sided and the generic state (GetAsyncKeyState answers both) and posts the
 * generic VK in WM_KEYDOWN/UP. */
static uint32_t key_message_vk(uint32_t vk)
{
    return vk >= 0xA0 && vk <= 0xA5 ? 0x10 + (vk - 0xA0) / 2 : vk == 0x0C ? 0x0D : vk;
}

static void key_locked(uint32_t vk, int down)
{
    int was = vk_down[vk];
    vk_down[vk] = (uint8_t)(down != 0);
    uint32_t message_vk = key_message_vk(vk);
#ifdef RECOMP_TRACE
    if (message_vk == 'M')
        void_log("[help-key] state down=%d was=%d touch=%d epoch=%u pending=%d",
            down, was, touch_dispatch, touch_epoch, pending_count);
#endif
    if (down && !was) vk_toggle[vk] ^= 1;
    uint32_t dik = void_vk_to_dik(vk);
    if (dik) {
        dik_down[dik] = down ? 0x80 : 0;
        if (down) (touch_dispatch ? touch_key_latched : dik_latched)[dik] = 0x80;
        ring_push(&key_ring, dik, down ? 0x80u : 0u);
    }
    if (vk == 0xA0 || vk == 0xA1) vk_down[0x10] = vk_down[0xA0] | vk_down[0xA1];
    if (vk == 0xA2 || vk == 0xA3) vk_down[0x11] = vk_down[0xA2] | vk_down[0xA3];
    if (vk == 0xA4 || vk == 0xA5) vk_down[0x12] = vk_down[0xA4] | vk_down[0xA5];
    uint32_t lparam = 1u | (dik << 16) | (down ? 0u : 0xC0000000u) | (was && down ? 0x40000000u : 0u);
    pend(down ? 0x0100u : 0x0101u, message_vk, lparam);
}

void void_input_key(uint32_t vk, int down)
{
    vk &= 0xFF;
    if (vk >= 0x10 && vk <= 0x12) vk = 0xA0 + 2 * (vk - 0x10);
    pthread_mutex_lock(&input_lock);
    physical_keys[vk] = down != 0;
    uint32_t dik = void_vk_to_dik(vk);
    if (down && dik) dik_latched[dik] = 0x80;
    if (!touch_keys[vk]) key_locked(vk, down);
    pthread_mutex_unlock(&input_lock);
}

/* Immediate state, cursor and WM_MOUSEMOVE in whole counts; no DI records. */
static void mouse_cursor_locked(int dx, int dy)
{
    int old_x = cursor_x, old_y = cursor_y;
    mouse_dx += dx; mouse_dy += dy;
    if (touch_dispatch) { touch_mouse_dx += dx; touch_mouse_dy += dy; }
    clamp_cursor_locked((int64_t)cursor_x + dx, (int64_t)cursor_y + dy);
    if (cursor_x != old_x || cursor_y != old_y) pointer_moved_ns = void_monotonic_ns();
    pointer_seen = 1;
    pend(0x0200u, mouse_wparam_locked(), ((uint32_t)(cursor_y & 0xFFFF) << 16) | (uint32_t)(cursor_x & 0xFFFF));
}

static void mouse_move_locked(int dx, int dy)
{
    if (dx) ring_push(&mouse_ring, 0, (uint32_t)(dx * MOUSE_SUBCOUNTS));
    if (dy) ring_push(&mouse_ring, 4, (uint32_t)(dy * MOUSE_SUBCOUNTS));
    mouse_cursor_locked(dx, dy);
}

void void_input_mouse_move(int dx, int dy)
{
    pthread_mutex_lock(&input_lock);
    mouse_move_locked(dx, dy);
    pthread_mutex_unlock(&input_lock);
}

void void_input_mouse_warp(int x, int y)
{
    pthread_mutex_lock(&input_lock);
    int old_x = cursor_x, old_y = cursor_y;
    if (touch_game_active && (touch_cursor_context&3u)==3u) {
        clamp_point_locked(x,y,&ui_logical_x,&ui_logical_y);
        ui_logical_context=touch_cursor_context;
        pending_t event={0x200u,ui_mouse_wparam_locked(),ui_point_locked(),(int)touch_epoch,touch_cursor_context};
        /* Only undelivered adjacent moves may collapse. A DOWN/UP between
         * points must retain both targets, even for a tap shorter than Tick. */
        pending_t *last=pending_count ? &pending[pending_count-1] : NULL;
        if (last && last->msg==event.msg && last->context==event.context &&
            last->touch==event.touch && last->wparam==event.wparam) *last=event;
        else if (pending_count<464) pending[pending_count++]=event;
        else { touch_reset_locked();touch_blocked=1; }
    } else {
        clamp_cursor_locked(x, y);
        if (cursor_x != old_x || cursor_y != old_y) pointer_moved_ns = void_monotonic_ns();
        pointer_seen = 1;
        pend(0x0200u, mouse_wparam_locked(), ((uint32_t)(cursor_y & 0xFFFF) << 16) | (uint32_t)(cursor_x & 0xFFFF));
    }
    int dx = cursor_x - old_x, dy = cursor_y - old_y;
    if (dx || dy) {
        static unsigned warp_trace;
        if (warp_trace++ < 16) void_log("[cursor] warp_target=%d,%d dx=%d dy=%d", x, y, dx, dy);
    }
    mouse_dx += dx; mouse_dy += dy;
    if (touch_dispatch) { touch_mouse_dx += dx; touch_mouse_dy += dy; }
    if (dx) ring_push(&mouse_ring, 0, (uint32_t)(dx * MOUSE_SUBCOUNTS));
    if (dy) ring_push(&mouse_ring, 4, (uint32_t)(dy * MOUSE_SUBCOUNTS));
    pthread_mutex_unlock(&input_lock);
}

static const uint16_t mouse_down_message[5] = {0x201, 0x204, 0x207, 0x20B, 0x20B};
static const uint16_t mouse_up_message[5] = {0x202, 0x205, 0x208, 0x20C, 0x20C};

static void mouse_button_state_locked(int button, int down)
{
    mouse_buttons[button] = down ? 0x80 : 0;
    if (down) (touch_dispatch ? touch_mouse_latched : mouse_latched)[button] = 0x80;
    static const uint8_t vks[5] = { 0x01, 0x02, 0x04, 0x05, 0x06 };
    if (button < 5) vk_down[vks[button]] = (uint8_t)(down != 0);
    ring_push(&mouse_ring, 12u + (uint32_t)button, down ? 0x80u : 0u);
}

static void mouse_button_locked(int button, int down)
{
    int ordered=button==0 && touch_dispatch && !touch_releasing && touch_game_active && (touch_cursor_context&3u)==3u;
    /* Flash reads DirectInput before Advance. Publishing both JNI edges here
     * would bypass the same queue that holds WM_UP until Flash consumes DOWN. */
    if(!ordered) mouse_button_state_locked(button,down);
    uint32_t point=((uint32_t)(cursor_y&0xFFFF)<<16)|(uint32_t)(cursor_x&0xFFFF);
    if (touch_dispatch && !touch_releasing && touch_game_active && (touch_cursor_context&3u)==3u)
        point=ui_point_locked();
    if (button < 5) pend(down ? mouse_down_message[button] : mouse_up_message[button],
        (ordered ? ui_mouse_wparam_locked() : mouse_wparam_locked()) |
        (button >= 3 ? (uint32_t)(button - 2) << 16 : 0), point);
}

static int physical_button_state_locked(int button, int down)
{
    if (physical_buttons[button] == down) return 0;
    physical_buttons[button] = (uint8_t)down;
    return !(button == 0 && touch_game_active && (touch_cursor_context & 3u) == 3u ?
        ui_mouse_buttons[button] : touch_buttons[button]);
}

void void_input_mouse_button(int button, int down)
{
    if (button < 0 || button > 7) return;
    pthread_mutex_lock(&input_lock);
    if (down) mouse_latched[button] = 0x80;
    if (physical_button_state_locked(button, down != 0)) mouse_button_locked(button, down);
    pthread_mutex_unlock(&input_lock);
}

static void mouse_wheel_state_locked(int delta)
{
    mouse_dz += delta;
    ring_push(&mouse_ring, 8, (uint32_t)delta);
}

static void mouse_wheel_locked(int delta)
{
    mouse_wheel_state_locked(delta);
    pend(0x020Au, ((uint32_t)(delta & 0xFFFF) << 16) | mouse_wparam_locked(), ((uint32_t)(cursor_y & 0xFFFF) << 16) | (uint32_t)(cursor_x & 0xFFFF));
}

void void_input_mouse_wheel(int delta)
{
    pthread_mutex_lock(&input_lock);
    mouse_wheel_locked(delta);
    pthread_mutex_unlock(&input_lock);
}

static void physical_mouse_release_locked(void)
{
    int kept = 0;
    for (int i = 0; i < pending_count; ++i)
        if (pending[i].touch || !pointer_ui_message(pending[i])) pending[kept++] = pending[i];
    pending_count = kept;
    if (ui_wait_physical) ui_waiting = 0;
    if (ui_button_physical) ui_button_waiting = 0;
    for (int i = 0; i < 5; ++i)
        if (physical_mouse_target_buttons & (1u << i) || physical_buttons[i]) {
            mouse_latched[i] = 0;
            if (physical_button_state_locked(i, 0)) mouse_button_locked(i, 0);
        }
    physical_mouse_seen_buttons = physical_mouse_target_buttons = 0;
    physical_mouse_x_fraction = physical_mouse_y_fraction = 0;
    physical_mouse_look_x = physical_mouse_look_y = 0;
    physical_mouse_dx = physical_mouse_dy = 0;
    physical_mouse_context = physical_mouse_ns = 0;
}

void void_input_physical_release(int keyboard)
{
    pthread_mutex_lock(&input_lock);
    physical_mouse_release_locked();
    if (keyboard) {
        memset(dik_latched, 0, sizeof dik_latched);
        for (unsigned vk = 1; vk < 256; ++vk)
            if (physical_keys[vk]) {
                physical_keys[vk] = 0;
                if (!touch_keys[vk]) key_locked(vk, 0);
            }
    }
    pthread_mutex_unlock(&input_lock);
}

/* The lifted DI reader multiplies each record by 1/16 before applying
 * BioShock's own sensitivity. Preserve fractional Android counts there. */
static void physical_mouse_delta_locked(float dx, float dy)
{
    float sx = dx * MOUSE_SUBCOUNTS + physical_mouse_x_fraction;
    float sy = dy * MOUSE_SUBCOUNTS + physical_mouse_y_fraction;
    int x = (int)sx, y = (int)sy;
    physical_mouse_x_fraction = sx - x;
    physical_mouse_y_fraction = sy - y;
    physical_mouse_look_x += x;
    physical_mouse_look_y += y;
    physical_mouse_dx += x;
    physical_mouse_dy += y;
}

/* Coordinates are render pixels in menus and raw relative counts in gameplay. */
int void_input_physical_mouse(uint64_t context, int absolute, float x, float y, int inside,
                              unsigned buttons, int wheel)
{
    pthread_mutex_lock(&input_lock);
    unsigned mode = (unsigned)(context & 3u);
    if (context != touch_cursor_context || mode < 2 || absolute != (mode == 3)) {
        pthread_mutex_unlock(&input_lock);
        return 0;
    }
    if (physical_mouse_context && physical_mouse_context != context) physical_mouse_release_locked();
    physical_mouse_context = context;
    physical_mouse_ns = void_monotonic_ns();
    unsigned changed = buttons ^ physical_mouse_seen_buttons;
    physical_mouse_seen_buttons = buttons;
    unsigned target = (physical_mouse_target_buttons & buttons) | (inside ? changed & buttons : 0);
    changed = physical_mouse_target_buttons ^ target;
    if (mode == 3) {
        if (pending_count >= 464) {
            physical_mouse_release_locked();
            pthread_mutex_unlock(&input_lock);
            return 0;
        }
        int px = (int)x, py = (int)y;
        clamp_point_locked(px, py, &px, &py);
        uint32_t point = (uint32_t)px | (uint32_t)py << 16;
        uint32_t flags = mouse_wparam_locked();
        pending_t *last = pending_count ? &pending[pending_count - 1] : NULL;
        if (last && !last->touch && last->context == context && last->msg == 0x200u)
            last->lparam = point;
        else
            pending[pending_count++] = (pending_t){0x200u, flags, point, 0, context};
        for (int button = 0; button < 5; ++button)
            if (changed & (1u << button)) {
                unsigned down = (target >> button) & 1u;
                uint32_t msg = down ? mouse_down_message[button] : mouse_up_message[button];
                uint32_t id = button >= 3 ? (uint32_t)(button - 2) : 0;
                pending[pending_count++] = (pending_t){msg, id << 16, point, 0, context};
            }
        if (wheel && inside)
            pending[pending_count++] = (pending_t){0x20Au, (uint32_t)(uint16_t)wheel << 16, point, 0, context};
    } else {
        if (x || y) physical_mouse_delta_locked(x, y);
        for (int button = 0; button < 5; ++button)
            if ((changed & (1u << button)) && physical_button_state_locked(button, (target >> button) & 1u))
                mouse_button_locked(button, (target >> button) & 1u);
        if (wheel) mouse_wheel_locked(wheel);
    }
    physical_mouse_target_buttons = target;
    pthread_mutex_unlock(&input_lock);
    return 1;
}

void void_input_keyboard_snapshot(uint8_t keys[256])
{
    touch_observe_game();
    pthread_mutex_lock(&input_lock);
    for (int i = 0; i < 256; ++i) keys[i] = dik_down[i] | dik_latched[i] | touch_key_latched[i];
#ifdef RECOMP_TRACE
    if (keys[0x32])
        void_log("[help-key] snapshot dik=%u physical_latch=%u touch_latch=%u epoch=%u",
            dik_down[0x32], dik_latched[0x32], touch_key_latched[0x32], touch_epoch);
#endif
    memset(dik_latched, 0, sizeof dik_latched);
    memset(touch_key_latched, 0, sizeof touch_key_latched);
    pthread_mutex_unlock(&input_lock);
}

void void_input_mouse_snapshot(int32_t *dx, int32_t *dy, int32_t *dz, uint8_t buttons[8])
{
    touch_observe_game();
    pthread_mutex_lock(&input_lock);
    touch_wheel_flush_locked();
    int32_t physical_dx = physical_mouse_dx / MOUSE_SUBCOUNTS, physical_dy = physical_mouse_dy / MOUSE_SUBCOUNTS;
    physical_mouse_dx %= MOUSE_SUBCOUNTS;
    physical_mouse_dy %= MOUSE_SUBCOUNTS;
    *dx = mouse_dx + physical_dx; *dy = mouse_dy + physical_dy; *dz = mouse_dz;
    mouse_dx = mouse_dy = mouse_dz = 0;
    touch_mouse_dx = touch_mouse_dy = touch_wheel = 0;
    for (int i = 0; i < 8; ++i) buttons[i] = mouse_buttons[i] | mouse_latched[i] | touch_mouse_latched[i];
    memset(mouse_latched, 0, sizeof mouse_latched);
    memset(touch_mouse_latched, 0, sizeof touch_mouse_latched);
    pthread_mutex_unlock(&input_lock);
}

int void_input_keyboard_events(void_input_event *out, int max, int peek) { return ring_take(&key_ring, out, max, peek, NULL); }
int void_input_mouse_events(void_input_event *out, int max, int peek) { return ring_take(&mouse_ring, out, max, peek, NULL); }
/* Private DirectInput reader: count, data and overflow acknowledgement are
 * one transaction. NULL output still obeys DIGDD_PEEK/count-query semantics. */
int void_input_buffered_events(int mouse, void_input_event *out, int max, int peek, int *overflow)
{ return ring_take(mouse ? &mouse_ring : &key_ring, out, max, peek, overflow); }

/* JNI records only intent. Original UI metadata is read by the VM-owned pump. */
static int ui_begin(uint64_t context)
{
    pthread_mutex_lock(&input_lock);
    int valid=context==touch_cursor_context && (context&3u)==3u && touch_game_active &&
        !touch_blocked && !touch_held && !physical_buttons[0] && pending_count<464;
    if (valid) {
        ui_probe_context=context;ui_probe_epoch=touch_epoch;ui_probe_status=0;
        pending[pending_count++]=(pending_t){UI_PROBE,ui_mouse_wparam_locked(),ui_point_locked(),(int)touch_epoch,context};
        touch_active_ns=void_monotonic_ns();
    }
#ifdef RECOMP_TRACE
    void_log("[ui-begin] context=%llX active=%d held=%u blocked=%d valid=%d",
        (unsigned long long)context, touch_game_active, touch_held, touch_blocked, valid);
#endif
    pthread_mutex_unlock(&input_lock);return valid;
}

static int ui_control(uint64_t context)
{
    pthread_mutex_lock(&input_lock);
    int result=context==touch_cursor_context && context==ui_probe_context &&
        ui_probe_epoch==touch_epoch && !touch_blocked ? ui_probe_status : -1;
    static unsigned control_logs;
    if (control_logs++ < 64)
        void_log("[ui-control] context=%llX probe=%d/%u epoch=%u blocked=%d result=%d",
            (unsigned long long)context, ui_probe_status, ui_probe_epoch, touch_epoch, touch_blocked, result);
    pthread_mutex_unlock(&input_lock);return result;
}

/* Probe flags: 1 a tap clicks, 2 rows follow the finger (target claimed),
 * 4 a drag adjusts the widget, 8 a tap changes the option row. Requests for
 * the claimed list: -8..8 rows, 64 highlight the row under the cursor, 65 tap
 * the option row under the cursor; 0 retires the gesture. */
#define UI_HOVER 64
#define UI_OPTION_TAP 65
static int ui_scroll(int steps,uint64_t context)
{
    pthread_mutex_lock(&input_lock);
    int command=steps==UI_HOVER || steps==UI_OPTION_TAP;
    int cost=command ? 1 : abs(steps);
    int allowed=steps==UI_OPTION_TAP ? (ui_probe_status&10)==10 : steps ? (ui_probe_status&2)!=0 : ui_probe_status>0;
    /* One unread highlight request is enough: the script reads the live cursor. */
    if (steps==UI_HOVER)
        for (int i=0;i<pending_count;++i)
            if (pending[i].msg==UI_SCROLL && pending[i].wparam==UI_HOVER && pending[i].context==context)
                allowed=0;
    int valid=(command || (steps>=-8 && steps<=8)) && context==touch_cursor_context &&
        context==ui_probe_context && ui_probe_epoch==touch_epoch && ui_probe_status>0 && allowed &&
        !touch_blocked && !touch_held && !physical_buttons[0] && pending_count<464 &&
        ui_scroll_pending+cost<=64;
    if (valid) {
        pending[pending_count++]=(pending_t){steps ? UI_SCROLL : UI_END,(uint32_t)steps,ui_point_locked(),(int)touch_epoch,context};
        ui_scroll_pending+=cost;
    }
#ifdef RECOMP_TRACE
    static unsigned scroll_logs;
    if (scroll_logs++ < 48)
        void_log("[ui-scroll] steps=%d context=%llX probe=%d/%u held=%u blocked=%d valid=%d", steps,
            (unsigned long long)context, ui_probe_status, ui_probe_epoch, touch_held, touch_blocked, valid);
#endif
    pthread_mutex_unlock(&input_lock);
    /* A highlight request already queued is not a failure of the gesture. */
    return valid || (steps==UI_HOVER && context==touch_cursor_context && ui_probe_status>0 && (ui_probe_status&2));
}

static void touch_weapon_deliver(void);

static void radial_service(void)
{
    pthread_mutex_lock(&input_lock);
    int close = radial_close_pending;
    int commit = radial_commit;
    int held = (touch_held & TOUCH_PICKER) != 0;
    int want = radial_mode; /* Category was latched on the touch picker DOWN. */
    pthread_mutex_unlock(&input_lock);
    int owned = void_machine_is_owned && void_machine_is_owned();
    if (close) {
        if (owned && void_bioshock_radial_close) void_bioshock_radial_close(commit);
        pthread_mutex_lock(&input_lock);
        if (radial_close_pending) {
            int keep = (touch_held & TOUCH_PICKER) && radial_reopen &&
                (radial_mode == 0 || radial_mode == 1);
            touch_right_x = touch_right_y = 0;
            radial_close_pending = 0;
            radial_commit = 0;
            radial_reopen = 0;
            if (!keep) {
                touch_pad_buttons = 0;
                radial_mode = -1;
                radial_mode_request = -1;
            }
            ++touch_packet;
        }
        held = (touch_held & TOUCH_PICKER) != 0 && !radial_close_pending;
        want = radial_mode;
        pthread_mutex_unlock(&input_lock);
    }
    if (!held || want < 0) return;
    if (owned && void_bioshock_radial_drive) void_bioshock_radial_drive(want);
    pthread_mutex_lock(&input_lock);
    if (!radial_close_pending && (touch_held & TOUCH_PICKER)) {
        uint16_t shoulder = want == 1 ? 0x0100u : 0x0200u;
        if (touch_pad_buttons != shoulder || radial_mode != want) {
            touch_pad_buttons = shoulder;
            ++touch_packet;
        }
        radial_mode = want;
        radial_mode_request = -1;
    }
    pthread_mutex_unlock(&input_lock);
}

void void_input_pump(void)
{
    touch_observe_game();
    radial_service();
    if (void_bioshock_settings_poll) void_bioshock_settings_poll();
    touch_weapon_deliver();
    pending_t local[512];
    int n=0,ui_present=0;
    pthread_mutex_lock(&input_lock);
#ifdef RECOMP_TRACE
    for (int i = 0; i < pending_count; ++i) {
        if ((pending[i].msg == 0x0100u || pending[i].msg == 0x0101u) && pending[i].wparam == 'M') {
            static unsigned pending_help_logs;
            if (pending_help_logs++ < 32)
                void_log("[help-key] queued msg=%04X touch=%d/%u context=%llX active=%d",
                    pending[i].msg, pending[i].touch, touch_epoch,
                    (unsigned long long)pending[i].context, touch_game_active);
        }
    }
#endif
    if (ui_target_clear && void_touch_ui_scroll && void_machine_is_owned && void_machine_is_owned()) {
        (void)void_touch_ui_scroll(INT32_MIN);ui_target_clear=0;
    }
    if ((touch_cursor_context&3u)==3u) {
        /* The last physical MOVE can leave the queue before the movie
         * consumes its position. Keep driving it even when the mouse stops. */
        ui_present = ui_waiting && ui_wait_physical;
        for (int i=0;i<pending_count;++i)
            if (pointer_ui_message(pending[i])) { ui_present=1;break; }
    }
    if (pending_count) {
        static unsigned pending_logs;
        if (pending_logs++ < 96)
            void_log("[ui-pending] msg=%08X touch=%d/%u context=%llX/%llX active=%d present=%d",
                pending[0].msg, pending[0].touch, touch_epoch,
                (unsigned long long)pending[0].context, (unsigned long long)touch_cursor_context,
                touch_game_active, ui_present);
    }
    if (!ui_present) {
        n=pending_count;
        memcpy(local,pending,sizeof(pending_t)*(size_t)n);
        pending_count=0;
        pthread_mutex_unlock(&input_lock);
        goto post_pending;
    }
    uint64_t feedback_context = touch_cursor_context;
    uint32_t feedback_epoch = touch_epoch;
    int feedback = ui_waiting, target_x = ui_wait_x, target_y = ui_wait_y;
    if (ui_button_waiting && ui_button_context == touch_cursor_context && ui_button_epoch == touch_epoch) {
        feedback = 1; target_x = ui_button_x; target_y = ui_button_y;
    }
    for (int i = 0; !feedback && i < pending_count; ++i) {
        pending_t event = pending[i];
        if ((!event.touch || event.touch == (int)touch_epoch) &&
            event.context == touch_cursor_context && pointer_ui_message(event)) {
            target_x = (uint16_t)event.lparam; target_y = (uint16_t)(event.lparam >> 16); feedback = 1;
        }
    }
    pthread_mutex_unlock(&input_lock);
    /* A render-thread Present can precede the next UI Tick. Read the original
     * SceneClient's consumed point instead of sleeping or counting presents. */
    uint32_t xy[2]={0,0};
    int owned=void_machine_is_owned && void_machine_is_owned();
    int positioned = feedback && owned && void_touch_ui_position ? void_touch_ui_position(target_x, target_y) : 0;
    owned = owned && void_machine_is_owned();
    int ack=ui_present && owned && void_touch_ui_mouse ? void_touch_ui_mouse(xy) : -1;
    int button_ack=ui_present && owned && void_touch_ui_button_state ? void_touch_ui_button_state() : -1;
    uint64_t now=ui_present && owned ? void_monotonic_ns() : 0;
    pthread_mutex_lock(&input_lock);
    if (feedback_context != touch_cursor_context || feedback_epoch != touch_epoch) {
        pthread_mutex_unlock(&input_lock); return;
    }
    if (ui_button_waiting && (ui_button_context != touch_cursor_context || ui_button_epoch != touch_epoch))
        ui_button_waiting = 0;
    if (ui_button_waiting && owned && button_ack == ui_button_expected) ui_button_waiting = 0;
    if (ui_button_waiting && owned && (button_ack < 0 || now - ui_button_started > UINT64_C(2000000000))) {
        touch_reset_locked(); touch_blocked = 1;
    }
    if (ack==1) {
        int progressed=ui_ack_valid && ui_ack_context==touch_cursor_context &&
            (ui_ack_x!=xy[0] || ui_ack_y!=xy[1]);
        if (ui_waiting && progressed) ui_wait_started=now;
        ui_ack_valid=1;ui_ack_context=touch_cursor_context;ui_ack_x=xy[0];ui_ack_y=xy[1];
    } else ui_ack_valid=0;
    if (ui_present && owned && feedback && !positioned && ack==1)
        ui_feedback_motion_locked(target_x, target_y, xy);
    if (ui_waiting && ui_wait_physical && (ack==2 || (ack==1 &&
        ui_near((int)xy[0], ui_wait_x) && ui_near((int)xy[1], ui_wait_y))))
        ui_waiting=0;
    if (ui_present) {
        static unsigned ui_logs;
        if (ui_logs++ < 160)
            void_log("[ui-pump] ack=%d xy=%u,%u wait=%d/%d,%d logical=%d,%d pending=%d button=%d/%d/%d", ack, xy[0], xy[1],
                ui_waiting, ui_wait_x, ui_wait_y, ui_logical_x, ui_logical_y, pending_count,
                ui_button_waiting,ui_button_expected,button_ack);
    }
    if (ui_present && owned && (ack==0 || (ui_waiting && ack==1 &&
        (!ui_near((int)xy[0], ui_wait_x) || !ui_near((int)xy[1], ui_wait_y)) &&
        now-ui_wait_started>UINT64_C(2000000000)))) {
        /* A missing publisher, clipping mismatch or stalled UI must not leave
         * its previous pressed widget held forever. This is a cancel bound,
         * never a timer which permits an unacknowledged click. */
        touch_reset_locked();touch_blocked=1;
    }
    int kept=0,blocked=0,failed=0;
    for (int i=0;i<pending_count;++i) {
        pending_t event=pending[i];
        if (event.touch && (uint32_t)event.touch!=touch_epoch) continue;
        if (event.context && event.context!=touch_cursor_context) continue;
        int ui=pointer_ui_message(event);
        if (ui && failed)continue;
        if (ui) {
            if (ui_waiting && (ui_wait_epoch!=touch_epoch || ui_wait_context!=touch_cursor_context))
                ui_waiting=0;
            if (!owned || ack<0 || blocked || ui_button_waiting || (ui_waiting && ack==1 &&
                (!ui_near((int)xy[0], ui_wait_x) || !ui_near((int)xy[1], ui_wait_y)))) {
                pending[kept++]=event;blocked=1;continue;
            }
            ui_waiting=0;
            int x=(uint16_t)event.lparam,y=(uint16_t)(event.lparam>>16);
            int moved=cursor_x!=x || cursor_y!=y;
            clamp_cursor_locked(x,y);
            if (moved) pointer_moved_ns=now;
            pointer_seen=1;
            int ready=ack==2 || (ack==1 && ui_near((int)xy[0], x) && ui_near((int)xy[1], y));
            if (!ready) {
                ui_waiting=1;ui_wait_x=x;ui_wait_y=y;
                ui_wait_epoch=touch_epoch;ui_wait_context=touch_cursor_context;ui_wait_started=now;
                ui_wait_physical = !event.touch;
            }
            {
                static unsigned ui_event_logs;
                if (ui_event_logs++ < 160)
                    void_log("[ui-event] msg=%08X xy=%u,%u target=%d,%d ready=%d moved=%d blocked=%d",
                        event.msg, xy[0], xy[1], x, y, ready, moved, blocked);
            }
            if (event.msg==0x200u) {
                if (!event.touch) event.wparam = mouse_wparam_locked();
                local[n++]=event;
                if (!ready) blocked=1;
                continue;
            }
            if (!ready || moved) {
                /* An edge without a preceding MOVE still exposes its target
                 * before waiting. Keep the edge and every later UI point. */
                pending_t move=event;move.msg=0x200u;
                if (!event.touch) move.wparam=mouse_wparam_locked();
                else if (event.msg>=UI_PROBE)move.wparam=ui_mouse_wparam_locked();
                if (event.msg==0x201u) move.wparam&=~1u;
                local[n++]=move;
                pending[kept++]=event;blocked=1;continue;
            }
            if (event.msg==UI_PROBE) {
                int control=ack==2 ? 1 : void_touch_ui_control ? void_touch_ui_control() : 1;
                if (control==0) { pending[kept++]=event;blocked=1;continue; }
                if (ui_probe_context==event.context && ui_probe_epoch==(uint32_t)event.touch)
                    ui_probe_status=control;
                continue;
            }
            if (event.msg==UI_END) {
                if (void_touch_ui_scroll)(void)void_touch_ui_scroll(INT32_MIN);
                continue;
            }
            if (event.msg==UI_SCROLL || event.msg==UI_SCROLL_ACK) {
                /* A mailbox write and its script ACK precede every later UI
                 * point, including a new gesture. No guest widget is retained
                 * by the host. Reflection cannot call back into input here. */
                int steps=event.msg==UI_SCROLL ? (int32_t)event.wparam : 0;
                int result=!physical_buttons[0] && void_touch_ui_scroll ? void_touch_ui_scroll(steps) : -1;
                if (result<0) { failed=1;continue; }
                if (result>0 && event.msg==UI_SCROLL_ACK) {
                    ui_scroll_pending-=event.wparam==UI_HOVER || event.wparam==UI_OPTION_TAP ? 1 : abs((int32_t)event.wparam);continue;
                }
                if (result>0)event.msg=UI_SCROLL_ACK;
                pending[kept++]=event;blocked=1;continue;
            }
            if (!event.touch) {
                if (event.msg == 0x20Au) {
                    mouse_wheel_state_locked((int16_t)(event.wparam >> 16));
                } else {
                    int button = event.msg >= 0x20Bu ? 2 + (int)(event.wparam >> 16) :
                        ((int)event.msg - 0x201) / 3;
                    int down = event.msg == mouse_down_message[button];
                    if (!physical_button_state_locked(button, down)) continue;
                    mouse_button_state_locked(button, down);
                }
                event.wparam = (event.wparam & 0xFFFF0000u) | mouse_wparam_locked();
            } else if(event.msg==0x201u || event.msg==0x202u) {
                int down=event.msg==0x201u;
                ui_mouse_buttons[0]=(uint8_t)down;
                if(down)touch_button_ledger[0]=1;
                if(!physical_buttons[0]) {
                    int old_dispatch=touch_dispatch;touch_dispatch=event.touch;
                    mouse_button_state_locked(0,down);
                    touch_dispatch=old_dispatch;
                }
            }
            local[n++]=event;
            if (button_ack >= 0 && (event.msg == 0x201u || event.msg == 0x202u)) {
                ui_button_waiting = 1; ui_button_expected = event.msg == 0x201u;
                ui_button_x = x; ui_button_y = y; ui_button_context = touch_cursor_context;
                ui_button_epoch = touch_epoch; ui_button_started = now;
                ui_button_physical = !event.touch;
            }
            /* Keep a later drag point out of the same pump as its DOWN/UP.
             * The normal message loop dispatches this edge before UI Tick. */
            if (ack==1) blocked=1;
        } else local[n++]=event;
    }
    pending_count=kept;
    if (failed) { touch_reset_locked();touch_blocked=1; }
    pthread_mutex_unlock(&input_lock);
post_pending:;
    uint32_t hwnd = void_window_main();
    if (!hwnd) {
        static unsigned no_window_logs;
        if (n && no_window_logs++ < 12) void_log("[input] pump has %u messages but no main window", n);
        return;
    }
    for (int i = 0; i < n; ++i) {
        if (local[i].wparam == 13 && (local[i].msg == 0x0100u || local[i].msg == 0x0101u))
            void_log("[input] pump Enter msg=%04X hwnd=%08X", local[i].msg, hwnd);
        if (local[i].msg>=UI_PROBE && local[i].msg<=UI_END)continue;
        if (local[i].touch && (uint32_t)local[i].touch != __atomic_load_n(&touch_epoch, __ATOMIC_ACQUIRE)) continue;
        if (local[i].context && local[i].context != __atomic_load_n(&touch_cursor_context, __ATOMIC_ACQUIRE)) continue;
        if (local[i].msg == 0x0100u || local[i].msg == 0x0101u) {
            /* Decide and record under the lock a reset holds: a reset either
             * sees this DOWN as delivered or drops it as stale. A touch UP the
             * guest has no DOWN for is a repeated ledger release; drop it. */
            uint32_t vk = local[i].wparam & 0xFFu;
            pthread_mutex_lock(&input_lock);
            int deliver = (!local[i].touch || (uint32_t)local[i].touch == touch_epoch) &&
                          !(local[i].touch && local[i].msg == 0x0101u && !guest_key_down[vk]);
            if (deliver) guest_key_down[vk] = local[i].msg == 0x0100u;
#ifdef RECOMP_TRACE
            if (vk == 'M')
                void_log("[help-key] pump msg=%04X touch=%d epoch=%u deliver=%d",
                    local[i].msg, local[i].touch, touch_epoch, deliver);
#endif
            pthread_mutex_unlock(&input_lock);
            if (!deliver) continue;
        }
        void_post_message(hwnd, local[i].msg, local[i].wparam, local[i].lparam);
    }
}

static int text_queue(const uint16_t *text, int length, uint64_t context)
{
    pthread_mutex_lock(&input_lock);
    uint64_t current=__atomic_load_n(&touch_cursor_context, __ATOMIC_RELAXED);
    if (!touch_game_active || (current&3u)!=3u || context!=current || pending_count>512-length) {
        pthread_mutex_unlock(&input_lock);return 0;
    }
    /* Text belongs to the UI scene, independently of pointer-cancel epochs. */
    for (int i=0;i<length;++i)pending[pending_count++]=(pending_t){0x0102u,text[i],1,0,context};
    pthread_mutex_unlock(&input_lock);return 1;
}

static int text_submit(const uint16_t *text, int length, uint64_t context)
{
    if (length<0 || length>256 || (length&&!text)) return 0;
    for (int i=0;i<length;++i) {
        uint16_t value=text[i];
        if (value<32 || (value>=0x7F && value<=0x9F) || value==0x2028 || value==0x2029) return 0;
        if (value>=0xD800 && value<=0xDBFF) {
            if (++i>=length || text[i]<0xDC00 || text[i]>0xDFFF) return 0;
        } else if (value>=0xDC00 && value<=0xDFFF) return 0;
    }
    return text_queue(text,length,context);
}

static int text_delete(int before, uint64_t context)
{
    if (before<0 || before>256) return 0;
    pthread_mutex_lock(&input_lock);
    uint64_t current=__atomic_load_n(&touch_cursor_context,__ATOMIC_RELAXED);
    if (!touch_game_active || (current&3u)!=3u || context!=current || pending_count>512-before*2) {
        pthread_mutex_unlock(&input_lock);return 0;
    }
    uint32_t parameter=1u|(void_vk_to_dik(8)<<16);
    for (int i=0;i<before;++i) {
        pending[pending_count++]=(pending_t){0x0100u,8,parameter,0,context};
        pending[pending_count++]=(pending_t){0x0101u,8,parameter|0xC0000000u,0,context};
    }
    pthread_mutex_unlock(&input_lock);return 1;
}

static void touch_key_locked(uint32_t vk, int down)
{
    touch_keys[vk] = down != 0;
    if (down) touch_key_ledger[vk] = 1;
    if (!physical_keys[vk]) key_locked(vk, down);
}

static void touch_button_locked(int button, int down)
{
    touch_buttons[button] = down != 0;
    /* Native UI touch packets accept only LMB; other buttons keep their
     * existing immediate path rather than entering the LMB ACK protocol. */
    int ui=button==0 && touch_game_active && (touch_cursor_context&3u)==3u;
    if (down && !ui) touch_button_ledger[button] = 1;
    /* The ledger alone releases published UI ownership during a reset. An
     * intent cancelled before its DOWN was published must not generate UP. */
    if(ui && touch_releasing)return;
    if (ui || !physical_buttons[button]) mouse_button_locked(button, down);
}

static void touch_actions_locked(uint32_t mask)
{
    uint32_t changed = touch_held ^ mask;
    for (unsigned bit = 0; bit < TOUCH_ACTION_BITS; ++bit) {
        if (!(changed & (1u << bit))) continue;
        int down = (mask & (1u << bit)) != 0;
        if (bit < 2) touch_button_locked((int)bit, down);
        else if (bit == 5 || bit == 6) {
            if (down) touch_wheel_pending += bit == 5 ? 120 : -120;
        } else if (bit == 27) {
            /* Retail OpenAbilityMenu/OpenWeaponMenu. The release stays latched until the
             * pump runs PortTouchRadialClose, including when this reset dropped the finger. */
            if (down) {
                int mode = radial_mode_request == 0 || radial_mode_request == 1 ? radial_mode_request :
                    (__atomic_load_n(&touch_vehicle_flags, __ATOMIC_ACQUIRE) & (1u << 28) ? 1 : 0);
                radial_mode = mode;
                radial_mode_request = -1;
                if (radial_close_pending) radial_reopen = 1;
                touch_pad_buttons = mode == 1 ? 0x0100u : 0x0200u;
            } else {
                radial_close_pending = 1;
                radial_reopen = 0;
                touch_right_x = touch_right_y = 0;
            }
            ++touch_packet;
            void_log("[touch-radial] %s shoulder=%04X mode=%d packet=%u", down ? "open" : "close",
                touch_pad_buttons, radial_mode, touch_packet);
        } else {
            static const uint8_t keys[32] = {
                0,0,32,'C','E',0,0,27,0x77,0x78,'Q','L','M',
                0x70,0x71,0x72,0x73,0x74,0x75,'B','T','Z',0xA2,
                'R','F','V','H',0,0xA0,0,0,0
            };
            if (keys[bit]) touch_key_locked(keys[bit], down);
        }
    }
    touch_held = mask;
}

static void touch_wheel_flush_locked(void)
{
    if (!touch_wheel_pending) return;
    /* The original wheel script indexes the old ActiveHoldable while a new weapon unequips. */
    if (__atomic_load_n(&touch_weapon_slots, __ATOMIC_ACQUIRE) & (1u << 22)) return;
    uint64_t now = void_monotonic_ns();
    if (now < touch_wheel_ready_ns) return;
    int delta = touch_wheel_pending > 0 ? 120 : -120;
    touch_wheel_pending -= delta;
    touch_wheel_ready_ns = now + UINT64_C(25000000); /* Separate repeated buffered reads in one engine tick. */
    mouse_dz += delta; touch_wheel += delta;
    int was = touch_dispatch;
    touch_dispatch = (int)touch_epoch;
    ring_push(&mouse_ring, 8, (uint32_t)delta);
    pend(0x020Au, ((uint32_t)(delta & 0xFFFF) << 16) | mouse_wparam_locked(),
         ((uint32_t)(cursor_y & 0xFFFF) << 16) | (uint32_t)(cursor_x & 0xFFFF));
    touch_dispatch = was;
}

static void touch_remove_events_locked(ring_t *ring)
{
    int count = 0;
    for (int i = 0; i < ring->count; ++i) {
        int src = (ring->head + i) % RING, dst = (ring->head + count) % RING;
        if (ring->touch[src]) continue;
        ring->e[dst] = ring->e[src]; ring->touch[dst] = 0; ++count;
    }
    ring->count = count;
}

static void touch_reset_locked(void)
{
    __atomic_add_fetch(&touch_epoch, 1, __ATOMIC_RELEASE);
    touch_dispatch = (int)touch_epoch;
    ui_waiting=0;ui_logical_context=0;ui_ack_valid=0;ui_button_waiting=0;
    ui_probe_status=-1;ui_probe_context=0;ui_probe_epoch=0;ui_scroll_pending=0;
    ui_target_clear=1;
    touch_releasing=1;
    touch_remove_events_locked(&key_ring); touch_remove_events_locked(&mouse_ring);
    int count = 0;
    for (int i = 0; i < pending_count; ++i) if (!pending[i].touch) pending[count++] = pending[i];
    pending_count = count;
    touch_actions_locked(0);
    /* A reset is never a selection. The shoulder stays down until the pump unpauses. */
    radial_commit = 0;
    radial_reopen = 0;
    /* Re-issue neutral for the release ledger even after repeated cancels:
     * a preceding generation's UP may already be in a consumer's local queue.
     * Window-message keys are re-released only while the guest's queue holds
     * their DOWN without an UP; the pump drops any remaining duplicate. */
    /* shortcut: an original UI widget which already consumed DOWN may treat
     * this UP as OnClicked. Preserve the existing release ledger until the
     * original focus/capture cancellation route is verified; no UI cancel
     * side-effect acceptance is claimed by the host ownership fixtures. */
    for (unsigned i = 0; i < 256; ++i)
        if (touch_key_ledger[i] && guest_key_down[key_message_vk(i)] && !physical_keys[i]) key_locked(i, 0);
    for (unsigned i = 0; i < 8; ++i)
        if (touch_button_ledger[i] && !physical_buttons[i]) mouse_button_locked((int)i, 0);
    memset(ui_mouse_buttons,0,sizeof ui_mouse_buttons);
    memset(touch_key_latched, 0, sizeof touch_key_latched);
    memset(touch_mouse_latched, 0, sizeof touch_mouse_latched);
    mouse_dx -= touch_mouse_dx; mouse_dy -= touch_mouse_dy; mouse_dz -= touch_wheel;
    touch_mouse_dx = touch_mouse_dy = touch_wheel = 0;
    touch_wheel_pending = 0; touch_wheel_ready_ns = 0;
    touch_remainder_x = touch_remainder_y = 0;
    touch_look_x = touch_look_y = touch_whole_x = touch_whole_y = 0;
    if (touch_connected || touch_stick_x || touch_stick_y || touch_pad_buttons || touch_right_x || touch_right_y || touch_gyro_x || touch_gyro_y)
        ++touch_packet;
    touch_connected = 0; touch_stick_x = touch_stick_y = 0;
    touch_move_x = touch_move_y = 0;
    if (!radial_close_pending) { touch_pad_buttons = 0; touch_right_x = touch_right_y = 0; }
    touch_gyro_x = touch_gyro_y = 0;
    /* A cancelled swipe must not leave the original bar showing its preview. */
    if (weapon_previewing) { weapon_pending = 3u << 8; weapon_previewing = 0; }
    touch_blocked = 0; touch_dispatch = 0;touch_releasing=0;
}

void void_input_touch_reset(void)
{
    pthread_mutex_lock(&input_lock); touch_reset_locked(); pthread_mutex_unlock(&input_lock);
}

static void touch_observe_game(void)
{
    if (!void_touch_game_read) return;
    uint32_t snapshot[4], details[2] = {0, 0};
    int result=void_touch_game_read(snapshot);
    if (result < 0) return; /* Android lifecycle snapshots do not own the VM. */
    if (result > 0 && void_touch_game_details) (void)void_touch_game_details(details);
    __atomic_store_n(&touch_weapon_slots, details[0], __ATOMIC_RELEASE);
    __atomic_store_n(&touch_vehicle_flags, details[1], __ATOMIC_RELEASE);
    uint32_t choices[2] = {0, 0};
    if (result > 0 && void_touch_ios_choices) void_touch_ios_choices(choices);
    for (unsigned i = 0; i < 2; ++i) __atomic_store_n(&touch_ios_choices[i], choices[i], __ATOMIC_RELEASE);
    int log_context=0;
    int inventory_allowed = result > 0 && snapshot[0] == 1 && !(details[1] & ((1u << 12) | (1u << 14)));
    pthread_mutex_lock(&input_lock);
    static int previously_overlay = 1;
    int overlay = touch_overlay_shown();
    if (overlay != previously_overlay) {
        touch_reset_locked();
        previously_overlay = overlay;
    }
    if (result > 0) {
        int changed = !touch_game_active || memcmp(snapshot, touch_game_snapshot, sizeof snapshot);
        uint64_t before=__atomic_load_n(&touch_cursor_context, __ATOMIC_RELAXED);
        uint64_t flags=snapshot[0]==1 ? 2u : snapshot[0]==2 ? 3u : 1u;
        /* Low bits can drift from the snapshot without the four words changing
         * (a graphics reset stalls the movie, then gameplay resumes). A pure
         * mismatch must not drop a press that is still held. */
        int drift = (before & 3u) != flags;
        if (changed) {
            touch_reset_locked();
            memcpy(touch_game_snapshot, snapshot, sizeof snapshot);
            touch_game_active=touch_game_seen=1;
            __atomic_store_n(&touch_vehicle, (int)snapshot[2], __ATOMIC_RELEASE);
        } else if (drift) touch_blocked = 0;
        if ((changed || drift) && physical_mouse_context) physical_mouse_release_locked();
        if (changed || drift)
            __atomic_store_n(&touch_cursor_context, (((before>>2)+1)<<2)|flags, __ATOMIC_RELEASE);
        if (!touch_game_logged && snapshot[0]) { touch_game_logged=1;log_context=1; }
    } else if (touch_game_active) {
        if (physical_mouse_context) physical_mouse_release_locked();
        touch_reset_locked();touch_game_active=0;
        __atomic_store_n(&touch_vehicle, -1, __ATOMIC_RELEASE);
        uint64_t before=__atomic_load_n(&touch_cursor_context, __ATOMIC_RELAXED);
        __atomic_store_n(&touch_cursor_context, (((before>>2)+1)<<2)|1u, __ATOMIC_RELEASE);
    }
    uint64_t context = touch_cursor_context;
    static uint64_t inventory_at;
    uint64_t now = void_monotonic_ns();
    int sample_inventory = inventory_allowed && void_touch_inventory &&
        (touch_inventory.context != context || now - inventory_at >= 50000000u);
    if (!inventory_allowed || touch_inventory.context != context) touch_inventory.size = 0;
    if (!inventory_allowed) touch_inventory.context = 0;
    pthread_mutex_unlock(&input_lock);
    if (sample_inventory) {
        uint32_t words[TOUCH_INVENTORY_WORDS];
        unsigned size = void_touch_inventory(words, details[1]);
        pthread_mutex_lock(&input_lock);
        if (touch_cursor_context == context) {
            if (size) memcpy(touch_inventory.words, words, size * sizeof *words);
            touch_inventory.size = size;
            touch_inventory.context = context;
        }
        inventory_at = now;
        pthread_mutex_unlock(&input_lock);
    }
    if (log_context)
        void_log("[touch] script context mode=%u epoch=%u vehicle=%u viewport=%08X",
                 snapshot[0], snapshot[1], snapshot[2], snapshot[3]);
}

/* Original ShowCursor is the engine's explicit viewport cursor request.
 * Unknown remains zero until the engine publishes its first request. */
void void_input_cursor_visible(int shown)
{
    pthread_mutex_lock(&input_lock);
    if (touch_game_active || touch_game_seen) { pthread_mutex_unlock(&input_lock);return; }
    uint64_t previous = __atomic_load_n(&touch_cursor_context, __ATOMIC_RELAXED);
    uint64_t flags = 2u | (shown ? 1u : 0u);
    if ((previous & 3u) != flags) {
        if (physical_mouse_context) physical_mouse_release_locked();
        touch_reset_locked();
        __atomic_store_n(&touch_cursor_context, (((previous >> 2) + 1) << 2) | flags, __ATOMIC_RELEASE);
    }
    pthread_mutex_unlock(&input_lock);
}

static int touch_submit(float x, float y, float dx, float dy, uint32_t held, uint64_t expected_context)
{
#ifdef RECOMP_TRACE
    if (((touch_held ^ held) & (1u << 25)) != 0)
        void_log("[help-key] submit held=%u previous=%u expected=%llX actual=%llX",
            held, touch_held, (unsigned long long)expected_context,
            (unsigned long long)__atomic_load_n(&touch_cursor_context, __ATOMIC_RELAXED));
    if (((touch_held ^ held) & (1u << 25)) != 0)
        void_log("[help-key] gate blocked=%d pending=%d active=%d epoch=%u",
            touch_blocked, pending_count, touch_game_active, touch_epoch);
#endif
    if (!isfinite(x) || !isfinite(y) || !isfinite(dx) || !isfinite(dy) ||
        fabsf(x) > 1.001f || fabsf(y) > 1.001f || fabsf(dx) > 32767 || fabsf(dy) > 32767
#if TOUCH_ACTION_BITS < 32
        || (held >> TOUCH_ACTION_BITS)
#endif
        ) {
        void_input_touch_reset(); return 0;
    }
    pthread_mutex_lock(&input_lock);
    uint64_t context=__atomic_load_n(&touch_cursor_context, __ATOMIC_RELAXED);
    static unsigned action_submit_logs;
    if ((x != 0 || y != 0 || held) && action_submit_logs++ < 64)
        void_log("[touch-submit] x=%.3f y=%.3f held=%u expected=%llX actual=%llX",
            x, y, held, (unsigned long long)expected_context, (unsigned long long)context);
#ifdef RECOMP_TRACE
    static unsigned submit_logs;
    if (submit_logs++ < 48)
        void_log("[input-submit] held=%u expected=%llX actual=%llX active=%d", held,
            (unsigned long long)expected_context, (unsigned long long)context, touch_game_active);
#endif
    if (expected_context != UINT64_MAX && expected_context != context) {
#ifdef RECOMP_TRACE
        void_log("[input-stale] held=%u expected=%llX actual=%llX", held,
            (unsigned long long)expected_context, (unsigned long long)context);
#endif
        touch_reset_locked(); pthread_mutex_unlock(&input_lock); return 0;
    }
    /* Snapshot mode3 is the original non-Flash photo-grading input context.
     * It hides every overlay control, but still accepts its PC dismiss click.
     * Loading/unknown flags1 remain blocked; neither UI accepts game axes. */
    int photo_ui = touch_game_active && touch_game_snapshot[0] == 3u;
    if (((context&3u)==1u && !photo_ui) || (touch_game_active && ((context&3u)==3u || photo_ui) &&
        (x!=0 || y!=0 || dx!=0 || dy!=0 || (held&~1u)))) {
        touch_reset_locked();pthread_mutex_unlock(&input_lock);return 0;
    }
    /* A stall sets the block after reset, so touch_held is already 0 and the
     * matching UP never arrives. Accept that next press. A block raised while
     * a finger is still down keeps rejecting until the release. */
    if (touch_blocked && held && touch_held) { pthread_mutex_unlock(&input_lock); return 0; }
    touch_blocked = 0;
    /* DI consumers may poll only immediate state and leave history unread.
     * Only the ordered message queue owns touch packet backpressure. */
    if (pending_count > 464) {
        touch_reset_locked(); touch_blocked = held != 0;
        pthread_mutex_unlock(&input_lock); return 0;
    }
    if (x != 0 || y != 0 || dx != 0 || dy != 0 || held) touch_active_ns = void_monotonic_ns();
    touch_dispatch = (int)touch_epoch;
    float length = hypotf(x, y);
    if (length > 1) { x /= length; y /= length; }
    /* Compensate for DefaultInput's 0.2 dead zone only on nonzero axes.
     * Java supplies exact zero within the configured radial dead zone. */
    float out_x = x == 0 ? 0 : copysignf(0.2f + 0.8f * fabsf(x), x);
    float out_y = y == 0 ? 0 : copysignf(0.2f + 0.8f * fabsf(y), y);
    int16_t sx = (int16_t)lrintf(out_x * 32767), sy = (int16_t)lrintf(out_y * 32767);
    /* A UI mouse click must not create axes. Menus with UseController=0
     * disconnect the virtual pad for original PC pointer input; gameplay
     * keeps it neutral, and legacy unknown starts on movement. */
    int present = void_touch_gamepad_present && void_touch_gamepad_present();
    int connected = (present && (context & 3u) != 2u ? touch_connected : present ||
                    (context & 3u) == 2u ||
                    ((context & 3u) == 0u && (touch_connected || sx || sy || (held & TOUCH_PICKER))));
    if (connected != touch_connected || sx != touch_stick_x || sy != touch_stick_y) ++touch_packet;
    touch_connected = connected; touch_stick_x = sx; touch_stick_y = sy;
    touch_move_x = x; touch_move_y = y;
    float rx = dx * MOUSE_SUBCOUNTS + touch_remainder_x, ry = dy * MOUSE_SUBCOUNTS + touch_remainder_y;
    int32_t look_x = (int32_t)rx, look_y = (int32_t)ry;
    touch_remainder_x = rx - (float)look_x; touch_remainder_y = ry - (float)look_y;
    /* Finger motion is a displacement, never a speed-limited controller axis. */
    if (abs(touch_look_x + look_x) < TOUCH_LOOK_LIMIT) touch_look_x += look_x;
    if (abs(touch_look_y + look_y) < TOUCH_LOOK_LIMIT) touch_look_y += look_y;
    touch_whole_x += look_x; touch_whole_y += look_y;
    int mx = touch_whole_x / MOUSE_SUBCOUNTS, my = touch_whole_y / MOUSE_SUBCOUNTS;
    touch_whole_x -= mx * MOUSE_SUBCOUNTS; touch_whole_y -= my * MOUSE_SUBCOUNTS;
    if (mx || my) mouse_cursor_locked(mx, my);
    touch_actions_locked(held);
    touch_dispatch = 0;
    pthread_mutex_unlock(&input_lock);
    return 1;
}

void void_input_touch(float x, float y, float dx, float dy, uint32_t held)
{
    (void)touch_submit(x, y, dx, dy, held, UINT64_MAX);
}

/* Quick-pick direction, up and right positive. Accepted only while the picker
 * shoulder is held in the same gameplay context: original UTPlayerInput then
 * consumes and zeroes aTurn/aLookup, so a stray stick cannot turn the camera.
 * Original 00A0FECE negates RightY; UTHUD cell 0 is drawn at the top. */
static int touch_stick(float x, float y, uint64_t expected_context)
{
    if (!isfinite(x) || !isfinite(y) || fabsf(x) > 1.001f || fabsf(y) > 1.001f) {
        void_input_touch_reset(); return 0;
    }
    pthread_mutex_lock(&input_lock);
    uint64_t context=__atomic_load_n(&touch_cursor_context, __ATOMIC_RELAXED);
    if (expected_context != context) { touch_reset_locked(); pthread_mutex_unlock(&input_lock); return 0; }
    if ((context&3u)==1u || (context&3u)==3u || !(touch_held & TOUCH_PICKER)) {
        pthread_mutex_unlock(&input_lock); return x == 0 && y == 0;
    }
    float length = hypotf(x, y);
    if (length > 1) { x /= length; y /= length; }
    /* The same per-axis 0.2 dead zone compensation as the left stick. */
    float out_x = x == 0 ? 0 : copysignf(0.2f + 0.8f * fabsf(x), x);
    float out_y = y == 0 ? 0 : copysignf(0.2f + 0.8f * fabsf(y), y);
    int16_t sx = (int16_t)lrintf(out_x * 32767), sy = (int16_t)lrintf(out_y * 32767);
    if (sx != touch_right_x || sy != touch_right_y) ++touch_packet;
    touch_right_x = sx; touch_right_y = sy;
    pthread_mutex_unlock(&input_lock);
    return 1;
}

/* One axis for DefaultInput's per-axis 0.2 dead zone, as the left stick sends it. */
static int16_t touch_axis(float value)
{
    if (!(fabsf(value) > 0)) return 0;
    value = fminf(1.0f, fabsf(value)) * (value < 0 ? -1.0f : 1.0f);
    return (int16_t)lrintf(copysignf(0.2f + 0.8f * fabsf(value), value) * 32767);
}

/* The console branch of UTVehicle.SetInputs for look-steered vehicles, which
 * the PC driving path skips: the stick's deflection is the throttle (pulled
 * into the reverse region it reverses) and the view steers. PlayerDriving's
 * ProcessDrive passes -aStrafe as steering, so the pad's X carries -steering.
 * Steering stays neutral while the stick rests: looking around never drives. */
static void touch_look_steer(float x, float y, const float steer[3], uint32_t flags,
                             int16_t *out_x, int16_t *out_y)
{
    float strafe = fmaxf(-1.0f, fminf(1.0f, -x * steer[2])), throttle = y;
    if (flags & 16u) {
        int reverse = y < steer[1] || (y < 0 && fabsf(strafe) < -y);
        throttle = fminf(1.0f, sqrtf(y * y + strafe * strafe));
        if (reverse) throttle = -throttle;
    }
    float steering = throttle < 0 && (flags & 32u) ? -steer[0] : steer[0];
    *out_x = touch_axis(-steering); *out_y = touch_axis(throttle);
}

/* A physical gamepad (GameActivity.nativeGamepad) is the original XInput
 * controller 0 in every context the original UpdateInput 10DA2EA0 polls:
 * gameplay uses the User.ini XENON_* bindings, every *UIActive context its own
 * (UIHighlight*, AcceptOrSelect, CancelOrExit), so menus need no arrow keys.
 * A press made and released between two polls still shows in the next one;
 * a trigger keeps its peak until the poll that reports it. */
static int pad_present;
static int pad_playstation;
static uint16_t pad_buttons, pad_pressed;
static uint8_t pad_left_trigger, pad_right_trigger, pad_left_peak, pad_right_peak;
static int16_t pad_lx, pad_ly, pad_rx, pad_ry;
/* Last use of the pad; the PC mouse and PC prompts follow the later of it and touch_active_ns. */
static uint64_t pad_active_ns;
static uint32_t pad_rumble;
static uint64_t pad_rumble_ns;
static unsigned pad_state_logs, pad_shown_logs;
enum { PAD_MENU_BUTTONS = 0x301f };
static int pad_menu_active;
static uint16_t pad_menu_previous, pad_menu_release;

int void_input_pad_present(void)
{
    return __atomic_load_n(&pad_present, __ATOMIC_ACQUIRE);
}

int void_input_pad_firing(void)
{
    pthread_mutex_lock(&input_lock);
    /* Primary and secondary fire are the two XInput triggers; match the game's 90 threshold. */
    int firing = pad_present && (pad_left_trigger > 90 || pad_right_trigger > 90);
    pthread_mutex_unlock(&input_lock);
    return firing;
}

static __attribute__((unused)) int touch_gyro_submit(float x,float y,float dx,float dy,uint32_t held,uint64_t expected_context)
{
    int physical = void_input_pad_present();
    if (!touch_submit(x,y,physical?0.f:dx,physical?0.f:dy,held,expected_context)) return 0;
    if (!physical) return 1;
    float fx=dx*MOUSE_SUBCOUNTS,fy=dy*MOUSE_SUBCOUNTS;
    if (!isfinite(fx)||!isfinite(fy)||fabsf(fx)>TOUCH_LOOK_LIMIT||fabsf(fy)>TOUCH_LOOK_LIMIT) return 1;
    pthread_mutex_lock(&input_lock);
    uint64_t context=__atomic_load_n(&touch_cursor_context,__ATOMIC_RELAXED);
    if (pad_present&&context==expected_context&&(context&3u)==2u) {
        int32_t gx=(int32_t)lrintf(fx),gy=(int32_t)lrintf(fy);
        int64_t next_x=(int64_t)touch_gyro_x+gx,next_y=(int64_t)touch_gyro_y+gy;
        if(llabs(next_x)<TOUCH_LOOK_LIMIT)touch_gyro_x=(int32_t)next_x;
        if(llabs(next_y)<TOUCH_LOOK_LIMIT)touch_gyro_y=(int32_t)next_y;
        if(gx||gy)++touch_packet;
    }
    pthread_mutex_unlock(&input_lock);
    return 1;
}

int void_input_pad_prompt(void)
{
    pthread_mutex_lock(&input_lock);
    int mode = pad_present && pad_active_ns >= touch_active_ns ? 2 + pad_playstation : 0;
    pthread_mutex_unlock(&input_lock);
    return mode;
}

/* The PC Pause movie has an incomplete controller binding table. Its direct
 * menu commands own these buttons while the movie is on top. */
unsigned void_input_pad_menu(int enabled)
{
    pthread_mutex_lock(&input_lock);
    unsigned pressed = 0;
    if (enabled && pad_present) {
        uint16_t now = pad_buttons & PAD_MENU_BUTTONS;
        if (pad_ly > 16384) now |= 1;
        if (pad_ly < -16384) now |= 2;
        if (pad_lx < -16384) now |= 4;
        if (pad_lx > 16384) now |= 8;
        if (pad_menu_active) pressed = (now | (pad_pressed & PAD_MENU_BUTTONS)) & ~pad_menu_previous;
        pad_menu_previous = now;
        pad_menu_release |= pad_buttons & PAD_MENU_BUTTONS;
        pad_pressed &= ~PAD_MENU_BUTTONS;
    } else pad_menu_previous = 0;
    pad_menu_active = enabled && pad_present;
    pthread_mutex_unlock(&input_lock);
    return pressed;
}

static int16_t touch_aim_axis(float value)
{
    return value == 0.f ? 0 : (int16_t)lrintf(copysignf(0.225f + 0.775f * fabsf(value), value) * 32767.f);
}

/* Called by the JNI entry below; host fixtures build this file without UT3_ANDROID_APP. */
static int android_pad_removed;

int void_input_expected_pad_removal(void)
{
    return __atomic_load_n(&android_pad_removed, __ATOMIC_ACQUIRE);
}

static __attribute__((unused)) int pad_set(int present, int playstation, uint32_t buttons, uint32_t left_trigger, uint32_t right_trigger,
                   int lx, int ly, int rx, int ry)
{
    if (buttons > 0xFFFFu || left_trigger > 255 || right_trigger > 255 || lx < -32768 || lx > 32767 ||
        ly < -32768 || ly > 32767 || rx < -32768 || rx > 32767 || ry < -32768 || ry > 32767) return 0;
    if (!present) buttons = left_trigger = right_trigger = 0, lx = ly = rx = ry = 0;
    pthread_mutex_lock(&input_lock);
    int arrived = present && !pad_present, removed = !present && pad_present;
    if (arrived || removed) __atomic_store_n(&android_pad_removed, removed, __ATOMIC_RELEASE);
    /* Log edges the original consumer sees: buttons and the trigger threshold 90. */
    int edge = buttons != pad_buttons || (left_trigger > 90) != (pad_left_trigger > 90) ||
        (right_trigger > 90) != (pad_right_trigger > 90);
    if (arrived || removed || buttons != pad_buttons || left_trigger != pad_left_trigger ||
        right_trigger != pad_right_trigger || lx != pad_lx || ly != pad_ly || rx != pad_rx || ry != pad_ry)
        ++touch_packet;
    if (present) {
        pad_pressed |= (uint16_t)(buttons & ~(uint32_t)pad_buttons);
        if (left_trigger > pad_left_peak) pad_left_peak = (uint8_t)left_trigger;
        if (right_trigger > pad_right_peak) pad_right_peak = (uint8_t)right_trigger;
        /* Activity beyond the original thresholds: 0.225 stick dead zone, 8689, trigger 90. */
        if (arrived || buttons || left_trigger > 90 || right_trigger > 90 || abs(lx) > 7373 || abs(ly) > 7373 ||
            abs(rx) > 8689 || abs(ry) > 8689) pad_active_ns = void_monotonic_ns();
    } else {
        pad_pressed = 0; pad_left_peak = pad_right_peak = 0; pad_active_ns = 0;
        touch_gyro_x = touch_gyro_y = 0;
    }
    /* A failed poll clears the gate 111299F0 (10DA333B); only WndProc case
     * WM_DEVICECHANGE (10DA290F) sets it again, as Windows does on arrival. */
    if (arrived && pending_count < 512) pend(0x0219u, 0x8000u, 0);
    __atomic_store_n(&pad_present, present != 0, __ATOMIC_RELEASE);
    pad_playstation = playstation;
    pad_menu_release &= (uint16_t)buttons;
    pad_buttons = (uint16_t)buttons;
    pad_left_trigger = (uint8_t)left_trigger; pad_right_trigger = (uint8_t)right_trigger;
    pad_lx = (int16_t)lx; pad_ly = (int16_t)ly; pad_rx = (int16_t)rx; pad_ry = (int16_t)ry;
    unsigned context = (unsigned)(__atomic_load_n(&touch_cursor_context, __ATOMIC_RELAXED) & 3u);
    int log_state = present && edge && pad_state_logs < 64;
    if (log_state) ++pad_state_logs;
    pthread_mutex_unlock(&input_lock);
    if (arrived) void_log("[pad] physical gamepad connected; WM_DEVICECHANGE arrival queued");
    if (removed) void_log("[pad] physical gamepad disconnected");
    if (log_state)
        void_log("[pad] state buttons=%04X lt=%u rt=%u lx=%d ly=%d rx=%d ry=%d context=%u",
                 buttons, left_trigger, right_trigger, lx, ly, rx, ry, context);
    return 1;
}

/* XINPUT_VIBRATION of controller 0 (original rumble update 10A3ECD0, every
 * tick while UseController is set; stop 10A3F600). Java polls it. */
void void_input_pad_rumble(uint32_t index, uint16_t left, uint16_t right)
{
    static int logged;
    if (index) return;
    pthread_mutex_lock(&input_lock);
    pad_rumble = (uint32_t)left << 16 | right;
    pad_rumble_ns = void_monotonic_ns();
    int first = (left || right) && !logged++;
    pthread_mutex_unlock(&input_lock);
    if (first) void_log("[pad] first rumble: motors %u/%u", left, right);
}

/* Original UpdateInput suppresses its PC mouse when UseController is set.
 * Our gameplay pad supplies movement while the touch surface still supplies
 * original mouse bindings. This pure host query changes only that one gate;
 * it does not poll, consume, reconnect, or inspect guest state. A physical pad
 * keeps UseController set in menus too, so a finger there needs the same
 * exception; while the pad was used last, the original controller behavior
 * (no PC mouse, console prompts through 10A7354E) stays. */
int void_input_touch_pc_mouse(void)
{
    pthread_mutex_lock(&input_lock);
    uint64_t context = __atomic_load_n(&touch_cursor_context, __ATOMIC_RELAXED);
    int touch_owns = !pad_present || touch_active_ns >= pad_active_ns;
    int mouse_owns = physical_mouse_context == context && physical_mouse_ns && physical_mouse_ns >= pad_active_ns;
    int enabled = mouse_owns || (touch_game_active && !touch_blocked && touch_owns &&
        ((context & 3u) == 2u ? touch_connected : (context & 3u) == 3u && pad_present));
    pthread_mutex_unlock(&input_lock);
    return enabled;
}

/* XINPUT_STATE is exactly 16 little-endian bytes. Movement and the weapon
 * picker use the pad; mouse deltas and original PC action bindings keep the
 * game's own behavior. consume=0 (XInputSetState) leaves latched presses
 * and trigger peaks for the next XInputGetState. */
static int xinput_state(uint32_t index, uint8_t out[16], int consume)
{
    float steer[3];
    uint32_t steer_flags = 0;
    /* Script values are read on this VM-owned XInput poll, before the lock. */
    int steering = index == 0 && void_touch_steer && void_touch_steer(steer, &steer_flags) == 1;
    pthread_mutex_lock(&input_lock);
    uint64_t context=__atomic_load_n(&touch_cursor_context,__ATOMIC_RELAXED);
    /* Menus with UseController=0 disconnect the virtual pad for the original
     * PC pointer; gameplay retains a connected neutral device. */
    int present = index == 0 && void_touch_gamepad_present && void_touch_gamepad_present();
    /* A physical pad stays connected in every context: a menu or a load must
     * neither clear the gate 111299F0 nor raise the original ReconnectController. */
    int physical = index == 0 && pad_present;
    int connected = physical || (index == 0 && (present || (context&3u)==2u ? touch_game_active||touch_connected :
                                  (context&3u)==0u&&touch_connected));
    if (connected) {
        if (!touch_pad_announced && pending_count < 512) {
            pend(0x0219u, 0x8000u, 0);
            touch_pad_announced = 1;
            void_log("[input] virtual XInput arrival queued");
        }
        int16_t x = touch_stick_x, y = touch_stick_y;
        int16_t rx = touch_right_x, ry = touch_right_y;
        uint16_t buttons = touch_pad_buttons;
        if ((touch_held & TOUCH_PICKER) || radial_close_pending) {
            static unsigned radial_logs;
            if (consume && radial_logs++ < 12) void_log("[touch-radial] XInput poll shoulder=%04X packet=%u",buttons,touch_packet);
            /* The game uses either stick for its active radial. Suppress walking while selecting
             * and while the release is waiting for the movie to unpause. */
            x = rx; y = ry;
        }
        uint8_t left = 0, right = 0;
        if (steering && (context&3u)==2u && (touch_move_x != 0 || touch_move_y != 0))
            touch_look_steer(touch_move_x, touch_move_y, steer, steer_flags, &x, &y);
        if (physical) {
            /* Raw values: the original bindings apply DeadZone=0.225 and the
             * directional thresholds 23547/8689 themselves. The stick in hand
             * wins over the touch stick once it leaves its rest. */
            if (!pad_menu_active && ((!x && !y) || abs(pad_lx) > 7373 || abs(pad_ly) > 7373)) { x = pad_lx; y = pad_ly; }
            if (pad_rx || pad_ry) { rx = pad_rx; ry = pad_ry; }
            uint16_t masked = pad_menu_active ? PAD_MENU_BUTTONS : pad_menu_release;
            buttons |= (pad_buttons | pad_pressed) & ~masked;
            left = pad_left_trigger > pad_left_peak ? pad_left_trigger : pad_left_peak;
            right = pad_right_trigger > pad_right_peak ? pad_right_trigger : pad_right_peak;
            if (touch_gyro_x || touch_gyro_y) {
                float magnitude = fmaxf(12.f * MOUSE_SUBCOUNTS,
                    hypotf((float)touch_gyro_x, (float)touch_gyro_y));
                int32_t look_x = (int32_t)rx + touch_aim_axis(touch_gyro_x / magnitude);
                int32_t look_y = (int32_t)ry + touch_aim_axis(-touch_gyro_y / magnitude);
                rx = (int16_t)(look_x < -32768 ? -32768 : look_x > 32767 ? 32767 : look_x);
                ry = (int16_t)(look_y < -32768 ? -32768 : look_y > 32767 ? 32767 : look_y);
                if (consume) touch_gyro_x = touch_gyro_y = 0;
            }
        }
        static unsigned axis_poll_logs;
        if ((x || y) && axis_poll_logs++ < 32)
            void_log("[touch-poll] connected=%d x=%d y=%d packet=%u", connected, x, y, touch_packet);
        if (x != touch_pad_x || y != touch_pad_y) { ++touch_packet; touch_pad_x = x; touch_pad_y = y; }
        if (consume && (rx != touch_pad_rx || ry != touch_pad_ry)) {
            ++touch_packet; touch_pad_rx = rx; touch_pad_ry = ry;
        }
        memset(out, 0, 16);
        memcpy(out, &touch_packet, 4);
        memcpy(out + 4, &buttons, 2);
        out[6] = left; out[7] = right;
        memcpy(out + 8, &x, 2); memcpy(out + 10, &y, 2);
        memcpy(out + 12, &rx, 2); memcpy(out + 14, &ry, 2);
        if (physical && consume) {
            /* A latched release reaches the next poll as a new packet. */
            if ((pad_pressed & ~pad_buttons) || left != pad_left_trigger || right != pad_right_trigger) ++touch_packet;
            if ((buttons || left > 90 || right > 90) && pad_shown_logs < 64) {
                ++pad_shown_logs;
                void_log("[pad] XInput0 shown packet=%u buttons=%04X lt=%u rt=%u lx=%d ly=%d rx=%d ry=%d context=%u",
                         touch_packet, buttons, left, right, x, y, rx, ry, (unsigned)(context & 3u));
            }
            pad_pressed &= pad_menu_active ? PAD_MENU_BUTTONS : 0;
            pad_left_peak = pad_right_peak = 0;
        }
    } else if (touch_game_seen && touch_game_active) {
        touch_pad_announced = 0;
    }
    pthread_mutex_unlock(&input_lock);
    return connected;
}

void void_input_radial_aim(int mode, int commit)
{
    pthread_mutex_lock(&input_lock);
    /* Only a new touch gesture chooses its category. Movement, selection and
     * the final UP cannot change the shoulder or re-open the opposite wheel. */
    if (!(touch_held & TOUCH_PICKER) && !radial_close_pending)
        radial_mode_request = mode == 0 || mode == 1 ? mode : -1;
    radial_commit = commit ? 1 : 0;
    pthread_mutex_unlock(&input_lock);
}

int void_input_touch_pad(uint32_t index, uint8_t out[16]) { return xinput_state(index, out, 1); }
int void_input_pad_peek(uint32_t index, uint8_t out[16]) { return xinput_state(index, out, 0); }

/* A weapon bar swipe: 1 preview a slot, 2 switch to it, 3 cancel. Only intent
 * is recorded here; the VM-owned pump writes the script's mailbox. */
static int touch_weapon(int phase, int slot, uint64_t context)
{
    if (phase < 1 || phase > 13 || phase == 11 || phase == 12 || slot < 0 || slot > (phase == 13 ? 1 : phase < 4 ? 9 : phase == 8 ? 7 : phase == 9 ? 21 : phase == 10 ? 0 : 30)) return 0;
    pthread_mutex_lock(&input_lock);
    int valid = context == touch_cursor_context && touch_game_active &&
        (((phase < 4 || phase >= 8) && (context&3u) == 2u) || (phase >= 4 && phase <= 7 && (context&3u) == 3u && (touch_weapon_slots & (1u << 21))));
    if (valid) {
        /* A switch already waiting is never replaced by a later preview. */
        if (!(((weapon_pending>>8) == 2 || (weapon_pending>>8) >= 6) && (phase == 1 || phase == 4 || phase == 5)))
            weapon_pending = phase == 3 ? 3u << 8 : ((uint32_t)phase << 8) | (uint32_t)(slot + 1);
        weapon_previewing = phase == 1;
    }
    pthread_mutex_unlock(&input_lock);
    return valid;
}

static void touch_weapon_deliver(void)
{
    if (!void_touch_weapon_request || !void_machine_is_owned || !void_machine_is_owned()) return;
    pthread_mutex_lock(&input_lock);
    uint32_t request = weapon_pending;
    uint32_t item_class = weapon_item_class;
    uint64_t serial = weapon_item_serial;
    int inventory = (request >> 8) >= 11;
    int current = !inventory || weapon_item_context == touch_cursor_context;
    pthread_mutex_unlock(&input_lock);
    if (!request) return;
    int result = inventory ? (current && void_touch_inventory_request ?
        void_touch_inventory_request(request, item_class) : -1) : void_touch_weapon_request(request);
    if (result == 0) return; /* The script has not read the previous switch yet. */
    pthread_mutex_lock(&input_lock);
    if (weapon_pending == request && weapon_item_serial == serial) weapon_pending = 0;
    pthread_mutex_unlock(&input_lock);
}

#ifdef UT3_ANDROID_APP
JNIEXPORT jboolean JNICALL Java_org_bioshock_port_GameActivity_nativeText(JNIEnv *env, jclass cls,
    jstring value, jlong context)
{
    (void)cls;
    if (!value) return JNI_FALSE;
    jsize length=(*env)->GetStringLength(env,value);
    if (length<0 || length>256) return JNI_FALSE;
    uint16_t text[256];
    (*env)->GetStringRegion(env,value,0,length,(jchar *)text);
    if ((*env)->ExceptionCheck(env)) return JNI_FALSE;
    return text_submit(text,length,(uint64_t)context) ? JNI_TRUE : JNI_FALSE;
}
JNIEXPORT jboolean JNICALL Java_org_bioshock_port_GameActivity_nativeDelete(JNIEnv *env, jclass cls,
    jint before, jlong context)
{
    (void)env;(void)cls;
    return text_delete(before,(uint64_t)context) ? JNI_TRUE : JNI_FALSE;
}
JNIEXPORT jboolean JNICALL Java_org_bioshock_port_GameActivity_nativeTouch(JNIEnv *env, jclass cls,
    jfloat x, jfloat y, jfloat dx, jfloat dy, jint held, jlong context)
{
    (void)env; (void)cls;
    return touch_submit(x, y, dx, dy, (uint32_t)held, (uint64_t)context) ? JNI_TRUE : JNI_FALSE;
}
JNIEXPORT jboolean JNICALL Java_org_bioshock_port_GameActivity_nativeTouchGyro(JNIEnv *env, jclass cls,
    jfloat x, jfloat y, jfloat dx, jfloat dy, jint held, jlong expected_context)
{
    (void)env; (void)cls;
    return touch_gyro_submit(x,y,dx,dy,(uint32_t)held,(uint64_t)expected_context) ? JNI_TRUE : JNI_FALSE;
}
JNIEXPORT jboolean JNICALL Java_org_bioshock_port_GameActivity_nativeTouchStick(JNIEnv *env, jclass cls,
    jfloat x, jfloat y, jlong context)
{
    (void)env; (void)cls;
    return touch_stick(x, y, (uint64_t)context) ? JNI_TRUE : JNI_FALSE;
}
JNIEXPORT void JNICALL Java_org_bioshock_port_GameActivity_nativeRadialAim(JNIEnv *env, jclass cls,
    jint mode, jint commit)
{
    (void)env; (void)cls;
    void_input_radial_aim(mode, commit);
}
/* XINPUT_GAMEPAD of the physical gamepad: wButtons, triggers 0-255, sticks with up positive. */
JNIEXPORT jboolean JNICALL Java_org_bioshock_port_GameActivity_nativeGamepad(JNIEnv *env, jclass cls,
    jboolean present, jboolean playstation, jint buttons, jint left_trigger, jint right_trigger, jint lx, jint ly, jint rx, jint ry)
{
    (void)env; (void)cls;
    return pad_set(present != JNI_FALSE, playstation != JNI_FALSE, (uint32_t)buttons, (uint32_t)left_trigger, (uint32_t)right_trigger,
                   lx, ly, rx, ry) ? JNI_TRUE : JNI_FALSE;
}
/* The game's latest rumble for controller 0: left (strong) motor in the high 16 bits, right in the low;
 * zero when the original manager stopped sending it (a menu, a load, UseController off). */
JNIEXPORT jint JNICALL Java_org_bioshock_port_GameActivity_nativeRumble(JNIEnv *env, jclass cls)
{
    (void)env; (void)cls;
    pthread_mutex_lock(&input_lock);
    /* The phone vibrator reads the same motors as a pad. The game writes them
     * for controller 0 even when only the virtual touch pad is connected. */
    uint32_t motors = void_monotonic_ns() - pad_rumble_ns < UINT64_C(250000000) ? pad_rumble : 0;
    pthread_mutex_unlock(&input_lock);
    return (jint)motors;
}
JNIEXPORT void JNICALL Java_org_bioshock_port_GameActivity_nativeTouchReset(JNIEnv *env, jclass cls)
{
    (void)env; (void)cls; void_input_touch_reset();
}
#include "shader_progress.h"
JNIEXPORT jlong JNICALL Java_org_bioshock_port_GameActivity_nativeShaderProgress(JNIEnv *env, jclass cls)
{
    (void)env; (void)cls;
    uint32_t done = 0, total = 0;
    int compiling = r10_shader_warm_progress ? r10_shader_warm_progress(&done, &total) : 0;
    int menu = void_touch_shader_menu ? void_touch_shader_menu() : 0;
    return (jlong)bioshock_shader_progress_pack(done, total, compiling, menu);
}
JNIEXPORT jlong JNICALL Java_org_bioshock_port_GameActivity_nativeTouchContext(JNIEnv *env, jclass cls)
{
    (void)env; (void)cls;
    return (jlong)__atomic_load_n(&touch_cursor_context, __ATOMIC_ACQUIRE);
}
JNIEXPORT jint JNICALL Java_org_bioshock_port_GameActivity_nativeTouchVehicle(JNIEnv *env, jclass cls)
{
    (void)env; (void)cls;
    return __atomic_load_n(&touch_vehicle, __ATOMIC_ACQUIRE);
}
JNIEXPORT jboolean JNICALL Java_org_bioshock_port_GameActivity_nativeTouchWeapon(JNIEnv *env, jclass cls,
    jint phase, jint slot, jlong context)
{
    (void)env; (void)cls;
    return touch_weapon(phase, slot, (uint64_t)context) ? JNI_TRUE : JNI_FALSE;
}
/* Weapon bar slots in the low word, vehicle flags in the high word. */
JNIEXPORT jlong JNICALL Java_org_bioshock_port_GameActivity_nativeTouchDetails(JNIEnv *env, jclass cls)
{
    (void)env; (void)cls;
    uint32_t flags = __atomic_load_n(&touch_vehicle_flags, __ATOMIC_ACQUIRE);
    if (void_input_pad_firing()) flags |= 1u << 15;
    return (jlong)(((uint64_t)flags << 32) |
                   __atomic_load_n(&touch_weapon_slots, __ATOMIC_ACQUIRE));
}
JNIEXPORT jlong JNICALL Java_org_bioshock_port_GameActivity_nativeTouchIosChoices(JNIEnv *env, jclass cls)
{
    (void)env; (void)cls;
    return (jlong)(((uint64_t)__atomic_load_n(&touch_ios_choices[1], __ATOMIC_ACQUIRE) << 32) |
                   __atomic_load_n(&touch_ios_choices[0], __ATOMIC_ACQUIRE));
}
JNIEXPORT jintArray JNICALL Java_org_bioshock_port_GameActivity_nativeTouchInventory(JNIEnv *env, jclass cls,
    jlong context)
{
    (void)cls;
    jint words[TOUCH_INVENTORY_WORDS];
    pthread_mutex_lock(&input_lock);
    unsigned size = (uint64_t)context == touch_cursor_context && (uint64_t)context == touch_inventory.context ?
        touch_inventory.size : 0;
    if (size) memcpy(words, touch_inventory.words, size * sizeof *words);
    pthread_mutex_unlock(&input_lock);
    jintArray result = (*env)->NewIntArray(env, (jsize)size);
    if (result && size) (*env)->SetIntArrayRegion(env, result, 0, (jsize)size, words);
    return result;
}
JNIEXPORT jboolean JNICALL Java_org_bioshock_port_GameActivity_nativeTouchInventorySelect(JNIEnv *env, jclass cls,
    jint phase, jint image, jint item_class, jlong context)
{
    (void)env; (void)cls;
    if ((phase != 11 && phase != 12) || !item_class || image < 1 || image > (phase == 11 ? 8 : 22))
        return JNI_FALSE;
    pthread_mutex_lock(&input_lock);
    int valid = (uint64_t)context == touch_cursor_context && (context & 3u) == 2u && touch_game_active &&
        (uint64_t)context == touch_inventory.context && touch_inventory.size;
    if (valid) {
        weapon_pending = ((uint32_t)phase << 8) | (uint32_t)image;
        weapon_item_class = (uint32_t)item_class;
        weapon_item_context = (uint64_t)context;
        ++weapon_item_serial;
        weapon_previewing = 0;
    }
    pthread_mutex_unlock(&input_lock);
    return valid ? JNI_TRUE : JNI_FALSE;
}
JNIEXPORT jboolean JNICALL Java_org_bioshock_port_GameActivity_nativeUiBegin(JNIEnv *env,jclass cls,jlong context)
{ (void)env;(void)cls;return ui_begin((uint64_t)context) ? JNI_TRUE : JNI_FALSE; }
JNIEXPORT jint JNICALL Java_org_bioshock_port_GameActivity_nativeUiControl(JNIEnv *env,jclass cls,jlong context)
{ (void)env;(void)cls;return ui_control((uint64_t)context); }
JNIEXPORT jboolean JNICALL Java_org_bioshock_port_GameActivity_nativeUiScroll(JNIEnv *env,jclass cls,jint steps,jlong context)
{ (void)env;(void)cls;return ui_scroll(steps,(uint64_t)context) ? JNI_TRUE : JNI_FALSE; }
#endif
