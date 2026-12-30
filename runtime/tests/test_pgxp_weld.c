/* PGXP vertex weld: two triangles share a vertex the PS1 draws at one integer
 * position, but their precise copies differ by a fraction of a pixel (as SF3's
 * face plate and head do). With the weld on, the second copy takes the first's
 * position within the frame; off by default, never across frames, never by a
 * pixel or more, and never for a native vertex. */
#define main gpu_fixture_main
#include "test_gpu_textured_dot_nw_shift_exec.c"
#undef main

static uint32_t s_random = 1;
static int32_t random_below(int32_t n) {
    s_random = s_random * 1664525u + 1013904223u;
    return (int32_t)((s_random >> 8) % (uint32_t)n);
}

/* A presentation provider runs the weld (pgxp_weld.h) over the GPU's triangles
 * with a table of its own: every corner must land where the GPU draws it.
 * Crowded random meshes, with draw offsets, native corners, depths and slivers. */
static void provider_matches_gpu(void) {
    static PgxpWeldTable table;
    uint64_t before, after, moved = 0, kept_apart = 0, native = 0;
    (void)gpu_pgxp_weld_enabled(&before);
    for (uint32_t frame = 1; frame <= 40; frame++) {
        s_frame_count = 1000 + frame;
        for (int n = 0; n < 400; n++) {
            const int32_t off_x = random_below(3) * 5, off_y = random_below(2) * 256;
            const int32_t left = random_below(60) - 10, top = random_below(40) - 10, size = n % 4 ? 24 : 4;
            int32_t vx[3], vy[3], x16[3], y16[3];
            uint16_t sz[3];
            g_test_precise_words = 0;
            for (int i = 0; i < 3; i++) {
                const int32_t raw_x = left + random_below(size), raw_y = top + random_below(size);
                const int precise = random_below(8) != 0;
                vx[i] = raw_x + off_x;
                vy[i] = raw_y + off_y;
                gp0_cmd_buf[1 + i] = pack_vertex((int16_t)raw_x, (int16_t)raw_y);
                g_test_precise_dx[1 + i] = random_below(131072) - 65536; /* the stub adds 0x4000 */
                g_test_precise_dy[1 + i] = random_below(131072) - 65536;
                g_test_precise_sz[1 + i] = (uint16_t)(random_below(4) ? 700 + random_below(4) : 0);
                if (precise) g_test_precise_words |= 2u << i;
                else native++;
                x16[i] = vx[i] * 65536 + (precise ? 0x4000 + g_test_precise_dx[1 + i] : 0);
                y16[i] = vy[i] * 65536 + (precise ? g_test_precise_dy[1 + i] : 0);
                sz[i] = precise ? g_test_precise_sz[1 + i] : 0;
            }
            const unsigned corners = pgxp_weld_corners(vx, vy, x16, y16);
            if (corners != 7u) kept_apart++;
            for (int i = 0; i < 3; i++)
                if ((g_test_precise_words >> (1 + i) & 1u) && (corners >> i & 1u))
                    moved += (uint64_t)pgxp_weld_vertex(&table, frame, vx[i], vy[i], &x16[i], &y16[i], sz[i]);
            prepare_precise_triangle(1, 2, 3, vx, vy);
            if (g_test_precise_words)
                for (int i = 0; i < 3; i++)
                    assert(fixture_precise_triangle.xy[i * 2] == x16[i] && fixture_precise_triangle.xy[i * 2 + 1] == y16[i]);
        }
    }
    (void)gpu_pgxp_weld_enabled(&after);
    assert(after - before == moved);
    assert(moved > 500 && kept_apart > 1000 && native > 1000); /* the meshes reach every rule */
}

/* A copy welds from just under a pixel away and not from a whole pixel, on
 * either axis and to either side. */
static void one_pixel_limit(void) {
    static PgxpWeldTable table;
    uint32_t frame = 0;
    for (int side = 0; side < 4; side++)
        for (int whole = 0; whole < 2; whole++) {
            const int32_t distance = (side & 1 ? -1 : 1) * (65535 + whole);
            int32_t x = 20 * 65536, y = 40 * 65536;
            const int32_t first_x = x + (side < 2 ? distance : 0), first_y = y + (side < 2 ? 0 : distance);
            int32_t to_x = first_x, to_y = first_y;
            frame++;
            assert(!pgxp_weld_vertex(&table, frame, 20, 40, &to_x, &to_y, 0));
            assert(pgxp_weld_vertex(&table, frame, 20, 40, &x, &y, 0) == !whole);
            assert(x == (whole ? 20 * 65536 : first_x) && y == (whole ? 40 * 65536 : first_y));
        }
}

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
    one_pixel_limit();
    provider_matches_gpu();
    printf("pgxp_weld_test: OK\n");
    return 0;
}
