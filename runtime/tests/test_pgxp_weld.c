/* PGXP vertex weld: two triangles share a vertex the PS1 draws at one integer
 * position, but their precise copies differ by a fraction of a pixel (as SF3's
 * face plate and head do). With the weld on, the second copy takes the first's
 * position within the frame; off by default, never across frames, never by a
 * pixel or more, and never for a native vertex. */
#define main gpu_fixture_main
#include "test_gpu_textured_dot_nw_shift_exec.c"
#undef main

int main(void) {
    reset_gpu_state_for_test();
    g_test_geometry_correction = 1;
    g_test_quad_base = 0x20000u;
    g_test_precise_words = 0x3Fu;                     /* words 0..5 precise */
    gp0_cmd_source_addr = g_test_quad_base;
    const int32_t ax[3] = {10, 20, 30}, ay[3] = {10, 40, 10};
    for (int i = 0; i < 3; i++) gp0_cmd_buf[1 + i] = pack_vertex((int16_t)ax[i], (int16_t)ay[i]);
    /* Vertex (20,40): word 2 carries +0.25 px y, word 3 (second triangle) +0.75 px y. */
    g_test_precise_dy[2] = 0x4000;
    g_test_precise_dy[3] = 0xC000;
    const int32_t bx[3] = {20, 40, 30}, by[3] = {40, 40, 70};

    /* Off: each copy keeps its own position. */
    prepare_precise_triangle(1, 2, 3, ax, ay);
    assert(fixture_precise_triangle.xy[3] == 40 * 65536 + 0x4000);
    for (int i = 0; i < 3; i++) gp0_cmd_buf[3 + i] = pack_vertex((int16_t)bx[i], (int16_t)by[i]);
    prepare_precise_triangle(3, 4, 5, bx, by);
    assert(fixture_precise_triangle.xy[1] == 40 * 65536 + 0xC000);
    uint64_t hits = 1;
    assert(!gpu_pgxp_weld_enabled(&hits) && hits == 0);

    /* On: the second triangle's copy of (20,40) welds onto the first's. */
    gpu_pgxp_weld_set(1);
    s_frame_count = 200;
    for (int i = 0; i < 3; i++) gp0_cmd_buf[1 + i] = pack_vertex((int16_t)ax[i], (int16_t)ay[i]);
    prepare_precise_triangle(1, 2, 3, ax, ay);
    const int32_t first_x = fixture_precise_triangle.xy[2], first_y = fixture_precise_triangle.xy[3];
    assert(first_y == 40 * 65536 + 0x4000);
    for (int i = 0; i < 3; i++) gp0_cmd_buf[3 + i] = pack_vertex((int16_t)bx[i], (int16_t)by[i]);
    prepare_precise_triangle(3, 4, 5, bx, by);
    assert(fixture_precise_triangle.xy[0] == first_x && fixture_precise_triangle.xy[1] == first_y);
    assert(gpu_pgxp_weld_enabled(&hits) && hits == 1);

    /* A new frame starts empty: the first copy seen there is kept as is. */
    s_frame_count = 201;
    prepare_precise_triangle(3, 4, 5, bx, by);
    assert(fixture_precise_triangle.xy[1] == 40 * 65536 + 0xC000);

    /* A copy a whole pixel or more away is not pulled. */
    s_frame_count = 202;
    g_test_precise_dy[3] = 0x14000;                   /* +1.25 px: integer 41 */
    for (int i = 0; i < 3; i++) gp0_cmd_buf[1 + i] = pack_vertex((int16_t)ax[i], (int16_t)ay[i]);
    prepare_precise_triangle(1, 2, 3, ax, ay);
    for (int i = 0; i < 3; i++) gp0_cmd_buf[3 + i] = pack_vertex((int16_t)bx[i], (int16_t)by[i]);
    prepare_precise_triangle(3, 4, 5, bx, by);
    assert(fixture_precise_triangle.xy[1] == 40 * 65536 + 0x14000);

    /* A native vertex is never moved. */
    s_frame_count = 203;
    g_test_precise_dy[3] = 0xC000;
    g_test_precise_words = 0x37u;                     /* word 3 native */
    for (int i = 0; i < 3; i++) gp0_cmd_buf[1 + i] = pack_vertex((int16_t)ax[i], (int16_t)ay[i]);
    prepare_precise_triangle(1, 2, 3, ax, ay);
    for (int i = 0; i < 3; i++) gp0_cmd_buf[3 + i] = pack_vertex((int16_t)bx[i], (int16_t)by[i]);
    prepare_precise_triangle(3, 4, 5, bx, by);
    assert(fixture_precise_triangle.xy[1] == 40 * 65536);

    /* Triangles under four pixels (a distant model) neither weld nor become a target. */
    s_frame_count = 204;
    g_test_precise_words = 0x3Fu;
    const int32_t sx[3] = {18, 20, 21}, sy[3] = {38, 40, 38}, tx[3] = {20, 22, 21}, ty[3] = {40, 40, 42};
    for (int i = 0; i < 3; i++) gp0_cmd_buf[1 + i] = pack_vertex((int16_t)sx[i], (int16_t)sy[i]);
    prepare_precise_triangle(1, 2, 3, sx, sy);
    for (int i = 0; i < 3; i++) gp0_cmd_buf[3 + i] = pack_vertex((int16_t)tx[i], (int16_t)ty[i]);
    prepare_precise_triangle(3, 4, 5, tx, ty);
    assert(fixture_precise_triangle.xy[1] == 40 * 65536 + 0xC000);
    assert(gpu_pgxp_weld_enabled(&hits) && hits == 1);

    /* Copies whose GTE depths differ by more than one are distinct vertices
     * sharing a pixel: left apart. Within one, they weld. */
    s_frame_count = 205;
    g_test_precise_sz[2] = 700;
    g_test_precise_sz[3] = 708;
    for (int i = 0; i < 3; i++) gp0_cmd_buf[1 + i] = pack_vertex((int16_t)ax[i], (int16_t)ay[i]);
    prepare_precise_triangle(1, 2, 3, ax, ay);
    for (int i = 0; i < 3; i++) gp0_cmd_buf[3 + i] = pack_vertex((int16_t)bx[i], (int16_t)by[i]);
    prepare_precise_triangle(3, 4, 5, bx, by);
    assert(fixture_precise_triangle.xy[1] == 40 * 65536 + 0xC000);
    assert(gpu_pgxp_weld_enabled(&hits) && hits == 1);
    s_frame_count = 206;
    g_test_precise_sz[3] = 701;
    for (int i = 0; i < 3; i++) gp0_cmd_buf[1 + i] = pack_vertex((int16_t)ax[i], (int16_t)ay[i]);
    prepare_precise_triangle(1, 2, 3, ax, ay);
    for (int i = 0; i < 3; i++) gp0_cmd_buf[3 + i] = pack_vertex((int16_t)bx[i], (int16_t)by[i]);
    prepare_precise_triangle(3, 4, 5, bx, by);
    assert(fixture_precise_triangle.xy[1] == 40 * 65536 + 0x4000);
    assert(gpu_pgxp_weld_enabled(&hits) && hits == 2);
    g_test_precise_sz[2] = g_test_precise_sz[3] = 0;

    /* Two corners of one triangle at one integer position are two vertices:
     * the second is not welded onto the first (that would collapse an edge). */
    s_frame_count = 207;
    const int32_t cx[3] = {20, 20, 40}, cy[3] = {40, 40, 70};
    g_test_precise_dy[1] = 0x2000;
    g_test_precise_dy[2] = 0xA000;
    for (int i = 0; i < 3; i++) gp0_cmd_buf[1 + i] = pack_vertex((int16_t)cx[i], (int16_t)cy[i]);
    prepare_precise_triangle(1, 2, 3, cx, cy);
    assert(fixture_precise_triangle.xy[1] == 40 * 65536 + 0x2000);
    assert(fixture_precise_triangle.xy[3] == 40 * 65536 + 0xA000);
    assert(gpu_pgxp_weld_enabled(&hits) && hits == 2);
    printf("pgxp_weld_test: OK\n");
    return 0;
}
