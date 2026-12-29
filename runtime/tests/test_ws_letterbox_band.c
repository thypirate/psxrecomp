/* Native-wide full-width quads with a centred draw offset (Syphon Filter 3 draws at offset 192,120, so a
 * full-screen fade is -192..192 x -120..120). The full-screen quad is widened in screen space; an opaque
 * letterbox bar (-192..192 x -120..-70) is widened only with the band extension; a narrower quad and a
 * semi-transparent band are never widened; at 4:3 nothing is. */
#define main gpu_fixture_main
#include "test_gpu_textured_dot_nw_shift_exec.c"
#undef main

static void mono_quad(int16_t x0, int16_t y0, int16_t x1, int16_t y1, int semi) {
    gp0_cmd_buf[0] = (semi ? 0x2A000000u : 0x28000000u);
    gp0_cmd_buf[1] = pack_vertex(x0, y0);
    gp0_cmd_buf[2] = pack_vertex(x1, y0);
    gp0_cmd_buf[3] = pack_vertex(x0, y1);
    gp0_cmd_buf[4] = pack_vertex(x1, y1);
    memset(&last_flat_rect, 0, sizeof last_flat_rect);
    gp0_exec_mono_quad();
}

int main(void) {
    reset_gpu_state_for_test();
    configure_native_wide_16_9();
    const int W = (int)ws_disp_w(), H = (int)ws_disp_h();
    draw_offset_x = W / 2; draw_offset_y = H / 2;    /* centred, as SF3 (192,120 at 384x240) */
    draw_area_left = 0; draw_area_top = 0;
    assert(ws_native_wide_active());
    const int off = ws_nw_offset();
    assert(off > 0);
    const int16_t T = (int16_t)-(H / 2), B = (int16_t)(H / 2), BAR = (int16_t)(T + 50);

    /* Full-screen fade in screen space: widened by the reveal on both sides. */
    mono_quad((int16_t)-(W / 2), T, (int16_t)(W / 2), B, 1);
    assert(last_flat_rect.calls == 1);
    assert(last_flat_rect.x == -off && last_flat_rect.w == W + 2 * off);

    /* Letterbox bar: drawn as one rect at its own width while the extension is off... */
    mono_quad((int16_t)-(W / 2), T, (int16_t)(W / 2), BAR, 0);
    assert(last_flat_rect.calls == 0 || last_flat_rect.w == W);
    /* ...and widened when it is on. */
    gpu_ws_set_band_extension(1);
    uint64_t n0 = 0, n1 = 0;
    gpu_ws_band_extension(&n0);
    mono_quad((int16_t)-(W / 2), T, (int16_t)(W / 2), BAR, 0);
    assert(last_flat_rect.calls == 1 && last_flat_rect.w == W + 2 * off && last_flat_rect.h == 50);
    assert(last_flat_rect.x == -off && last_flat_rect.y == 0);
    gpu_ws_band_extension(&n1);
    assert(n1 == n0 + 1);

    /* Not the full width, or semi-transparent: never widened as a band. */
    mono_quad((int16_t)-(W / 2) + 8, T, (int16_t)(W / 2), BAR, 0);
    assert(last_flat_rect.calls == 0 || last_flat_rect.w < W);
    mono_quad((int16_t)-(W / 2), T, (int16_t)(W / 2), BAR, 1);
    assert(last_flat_rect.calls == 0 || last_flat_rect.w == W);

    /* Vertical split screen, each half with its own draw area, offset and fade quad (Syphon Filter 3's pause): the
     * fade reaches its half's outer margin and stops at the split. */
    split_recent_left_age = split_recent_right_age = 0;
    ws_fb_base[0] = 0; ws_fb_n = 1;
    draw_area_right = (uint32_t)(W / 2 - 1); draw_area_bottom = (uint32_t)(H - 1); draw_offset_x = W / 4;
    assert(ws_split_half() == 1);
    mono_quad((int16_t)-(W / 4), T, (int16_t)(W / 4 + 12), B, 1);
    assert(last_flat_rect.calls == 1 && last_flat_rect.x == -off && last_flat_rect.w == W / 2 + off);
    assert(last_flat_rect.y == 0 && last_flat_rect.h == H);
    draw_area_left = (uint32_t)(W / 2); draw_area_right = (uint32_t)(W - 1); draw_offset_x = W / 2 + W / 4;
    assert(ws_split_half() == 2);
    mono_quad((int16_t)-(W / 4 + 12), T, (int16_t)(W / 4), B, 1);
    assert(last_flat_rect.calls == 1 && last_flat_rect.x == W / 2 && last_flat_rect.w == W / 2 + off);
    /* The half's letterbox bars, top and bottom, opaque and semi-transparent (Syphon Filter 2's match start). */
    for (int semi = 0; semi < 2; semi++) {
        mono_quad((int16_t)-(W / 4 + 12), T, (int16_t)(W / 4), BAR, semi);
        assert(last_flat_rect.calls == 1 && last_flat_rect.x == W / 2 && last_flat_rect.w == W / 2 + off);
        assert(last_flat_rect.y == 0 && last_flat_rect.h == 50);
        mono_quad((int16_t)-(W / 4 + 12), (int16_t)(B - 50), (int16_t)(W / 4), B, semi);
        assert(last_flat_rect.calls == 1 && last_flat_rect.x == W / 2 && last_flat_rect.w == W / 2 + off);
        assert(last_flat_rect.y == H - 50 && last_flat_rect.h == 50);
    }
    /* Not the whole half: a panel short of the outer edge, or a strip that touches neither the top nor the bottom,
     * keeps its extent there. */
    mono_quad((int16_t)-(W / 4), T, (int16_t)(W / 4 - 8), B, 1);
    assert(last_flat_rect.x + last_flat_rect.w <= W - 8);
    mono_quad((int16_t)-(W / 4), (int16_t)(T + 10), (int16_t)(W / 4), BAR, 1);
    assert(last_flat_rect.x + last_flat_rect.w <= W);
    /* No split screen: the same draw area is no half. */
    split_recent_left_age = split_recent_right_age = 255;
    assert(ws_split_half() == 0);
    draw_area_left = 0; draw_offset_x = W / 2;

    /* 4:3: no reveal, nothing widened. */
    ws_mode = 0;
    mono_quad((int16_t)-(W / 2), T, (int16_t)(W / 2), BAR, 0);
    assert(last_flat_rect.calls == 0 || last_flat_rect.w == W);
    printf("ws_letterbox_band_test: OK\n");
    return 0;
}
