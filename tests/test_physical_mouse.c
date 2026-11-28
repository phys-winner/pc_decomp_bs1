/* Reuse the SceneClient fixture, keeping its touch regression cases intact. */
#define main touch_ui_main
#include "test_touch_ui.c"
#undef main
#include "physical_mouse_geometry.h"

static void menu_mouse(void)
{
    uint64_t context = fixture();
    processed_button = 0;
    assert(void_input_physical_mouse(context, 1, 100, 120, 1, 1, 0));
    assert(void_input_physical_mouse(context, 1, 100, 120, 1, 0, 0));
    void_input_pump();
    assert(!messages(DOWN) && !messages(UP));
    ack(100, 120);
    void_input_pump();
    assert(messages(DOWN) == 1 && !messages(UP) && physical_buttons[0]);
    void_input_pump();
    assert(!messages(UP));
    processed_button = 1;
    void_input_pump();
    assert(messages(UP) == 1 && !physical_buttons[0]);
    processed_button = 0;
    assert(void_input_physical_mouse(context, 1, 100, 120, 1, 0, -120));
    void_input_pump();
    assert(messages(0x20A) == 1 && mouse_dz == -120);

    unsigned before = messages(DOWN);
    assert(void_input_physical_mouse(context, 1, 0, 120, 0, 1, 0));
    assert(void_input_physical_mouse(context, 1, 1, 120, 1, 1, 0));
    assert(void_input_physical_mouse(context, 1, 1, 120, 1, 0, 0));
    ack(1, 120);
    void_input_pump();
    assert(messages(DOWN) == before);

    assert(void_input_physical_mouse(context, 1, 1, 120, 1, 1, 0));
    void_input_physical_release(1);
    void_input_pump();
    assert(messages(DOWN) == before && !physical_buttons[0]);
}

static void gameplay_mouse(void)
{
    uint64_t menu = fixture();
    game_mode = 1;
    void_input_pump();
    uint64_t world = touch_cursor_context;
    assert((world & 3) == 2 && world != menu);
    assert(!void_input_physical_mouse(menu, 1, 100, 120, 1, 1, 0));
    assert(!void_input_physical_mouse(world, 1, 100, 120, 1, 1, 0));
    assert(void_input_physical_mouse(world, 0, 0.1f, -0.1f, 1, 0, 0));
    assert(void_input_physical_mouse(world, 0, 2.4f, -1.4f, 1, 0, 0));
    assert(void_input_touch_pc_mouse());
    void_input_event axes[2];
    assert(void_input_mouse_events(axes, 2, 0) == 2);
    assert(axes[0].ofs == 0 && axes[1].ofs == 4);
    float dx = (int32_t)axes[0].data * void_input_mouse_record_unit();
    float dy = (int32_t)axes[1].data * void_input_mouse_record_unit();
    assert(dx == 2.5f && dy == -1.5f);
    /* The lifted reader applies the original sensitivity after this scale. */
    assert(dx * 2.f == 5.f && dy * 0.5f == -0.75f);

    assert(void_input_physical_mouse(world, 0, 0, 0, 1, 31, 120));
    void_input_pump();
    assert(messages(0x201) == 1 && messages(0x204) == 1 && messages(0x207) == 1);
    assert(messages(0x20B) == 2 && messages(0x20A) == 1);
    int32_t x, y, z;
    uint8_t buttons[8];
    void_input_mouse_snapshot(&x, &y, &z, buttons);
    assert(x == 2 && y == -1 && z == 120);
    for (int i = 0; i < 5; ++i) assert(buttons[i] == 0x80);
    assert(void_input_key_state(0x05) < 0 && void_input_key_state(0x06) < 0);

    assert(touch_submit(0, 0, 0, 0, 1, world));
    void_input_key('W', 1);
    void_input_physical_release(1);
    assert(mouse_buttons[0] && !mouse_buttons[1] && !mouse_buttons[4]);
    assert(void_input_key_state('W') >= 0);
    assert(touch_submit(0, 0, 0, 0, 0, world));
    assert(!mouse_buttons[0]);
    assert(void_vk_to_dik('W') == 0x11 && void_vk_to_dik('E') == 0x12);
    assert(void_vk_to_dik(27) == 1 && void_vk_to_dik(0xA2) == 0x1D);

    while (void_input_mouse_events(axes, 2, 0)) { }
    assert(void_input_physical_mouse(world, 0, 400, -300, 1, 0, 0));
    game_mode = 2;
    void_input_pump();
    int count;
    while ((count = void_input_mouse_events(axes, 2, 0)) > 0)
        for (int i = 0; i < count; ++i) assert(axes[i].ofs >= 8);
}

static void geometry(void)
{
    float x = 1000, y = 500;
    assert(mouse_output_point(&x, &y, 2000, 1000, 800, 400) && x == 400 && y == 200);
    x = 100; y = 500;
    assert(!mouse_output_point(&x, &y, 2000, 1000, 960, 640) && x == 0 && y == 320);
    x = 1750; y = 999;
    assert(!mouse_output_point(&x, &y, 2000, 1000, 960, 640) && x == 959 && y == 639);
    x = 960; y = 59;
    assert(!mouse_output_point(&x, &y, 1920, 1200, 1280, 720) && x == 640 && y == 0);
    x = 960; y = 600;
    assert(mouse_output_point(&x, &y, 1920, 1200, 1280, 720) && x == 640 && y == 360);
}

static void pad_mouse_coexistence(void)
{
    fixture();
    game_mode = 1;
    void_input_pump();
    uint64_t world = touch_cursor_context;
    assert(pad_set(1, 0, 0x1000, 120, 210, 17000, -18000, 19000, -20000));
    assert(!void_input_expected_pad_removal());
    assert(!void_input_touch_pc_mouse());
    assert(void_input_physical_mouse(world, 0, 3, -2, 1, 1, 0));
    assert(void_input_touch_pc_mouse());
    /* Pointer capture loss/device removal must release only mouse/keyboard ownership. */
    void_input_physical_release(1);
    assert(pad_present && pad_buttons == 0x1000 && pad_left_trigger == 120 && pad_right_trigger == 210);
    assert(pad_lx == 17000 && pad_ly == -18000 && pad_rx == 19000 && pad_ry == -20000);
    assert(!physical_buttons[0] && !void_input_touch_pc_mouse());
    /* A later pad action reclaims the original UseController mouse gate. */
    assert(void_input_physical_mouse(world, 0, 1, 0, 1, 0, 0));
    assert(void_input_touch_pc_mouse());
    assert(pad_set(1, 0, 0x2000, 0, 0, 0, 0, 0, 0));
    assert(!void_input_touch_pc_mouse());
    assert(pad_set(0, 0, 0, 0, 0, 0, 0, 0, 0));
    assert(void_input_expected_pad_removal());
    assert(!pad_present && !pad_buttons && !pad_left_trigger && !pad_right_trigger);
}

int main(void)
{
    assert(void_vk_to_dik(0x6C) == 0xB3);
    for (unsigned vk = 'A'; vk <= 'Z'; ++vk) assert(void_vk_to_dik(vk));
    for (unsigned vk = '0'; vk <= '9'; ++vk) assert(void_vk_to_dik(vk));
    for (unsigned vk = 0x60; vk <= 0x7B; ++vk) assert(void_vk_to_dik(vk));
    const uint8_t bindings[][2] = {
        {0x08,0x0E},{0x09,0x0F},{0x0D,0x1C},{0x14,0x3A},{0x1B,0x01},{0x20,0x39},
        {0x21,0xC9},{0x22,0xD1},{0x23,0xCF},{0x24,0xC7},{0x25,0xCB},{0x26,0xC8},
        {0x27,0xCD},{0x28,0xD0},{0x2D,0xD2},{0x2E,0xD3},{0xA0,0x2A},{0xA1,0x36},
        {0xA2,0x1D},{0xA3,0x9D},{0xA4,0x38},{0xA5,0xB8},{0xBB,0x0D},{0xBC,0x33},
        {0xBD,0x0C},{0xBE,0x34},{0xBF,0x35},{0xC0,0x29},{0xDB,0x1A},{0xDC,0x2B},{0xDD,0x1B}
    };
    for (unsigned i = 0; i < sizeof bindings / sizeof bindings[0]; ++i)
        assert(void_vk_to_dik(bindings[i][0]) == bindings[i][1]);
    geometry();
    menu_mouse();
    gameplay_mouse();
    pad_mouse_coexistence();
    return 0;
}
