/* PS1 dithering ([video] dithering, on by default) on a real, hidden OpenGL
 * context, driven through the renderer facade (gr_*) the way gpu.c drives it.
 *
 * Eligibility, with GP0(E1h) bit 9 set (hardware rule):
 *   - Gouraud polygon .................. dithered (also when its three
 *     vertex colours are equal and 5-bit exact: eligibility is the command,
 *     not the colour)
 *   - shaded line ...................... dithered
 *   - texture-modulated polygon ........ dithered (also at the neutral
 *     0x80 modulation, whose output is 5-bit exact), also an axis-aligned
 *     quad gpu.c draws through the rectangle path (gr_set_polygon_rect)
 *   - flat polygon, flat line, flat rect, raw-texture polygon,
 *     textured rectangle (modulated or not) ...... never dithered
 * With the bit clear nothing is dithered, and "off" is the true-colour
 * output whatever the bit. Each eligible case is compared against "off"
 * region by region in the native VRAM.
 * The default "on" puts the pattern on the native VRAM grid: the native VRAM
 * at 4x, stepped by dynamic resolution, equals 1x (no guest-visible change
 * across scales). "fine" (elective) dithers per internal pixel. Also: the render thread, PGXP depth
 * and native-wide margins give the same pixels; with accurate_blending the
 * dithered channels stay on the k*8 grid.
 * Original source-owned scene; no retail payload. */
#define main rt_fixture_main
#include "test_gl_render_thread.c"
#undef main

#define DW 320
#define DH 240
static uint16_t nat[1024 * 512];
static uint32_t hi[DW * 4 * DH * 4];
static int k_test_scale = 4;

#include "dither_scene.h"
#include "dither_ref.h"

static GpuRenderBackend dither_backend;
static void scene(int bit, int depth) {
    dither_scene(&dither_backend, bit, depth);
    gl_renderer_render_thread_frame_boundary();
}

typedef struct { uint64_t native, hires, wide; } Shot;
static Shot shot(void) {
    Shot s;
    gr_vram_transfer_out(0, 0, 1024, 512, nat);
    s.native = fnv(nat, sizeof nat, 0xcbf29ce484222325ull);
    int ow = 0, oh = 0, sc = gr_scale();
    int n = gl_renderer_read_display_hires(0, 0, DW, DH, hi, DW * sc * DH * sc, &ow, &oh);
    check(n == DW * sc * DH * sc, "hires readback");
    s.hires = fnv(hi, (size_t)n * 4, 0xcbf29ce484222325ull);
    static uint32_t wb[426 * 4 * 512 * 4];
    int gw = 0, gh = 0, got = gr_wide_dump_full(wb, 426 * sc * 512 * sc, &gw, &gh, 0);
    s.wide = got > 0 ? fnv(wb, (size_t)got * 4, 0xcbf29ce484222325ull) : 0;
    return s;
}
static int same(Shot a, Shot b) { return a.native == b.native && a.hires == b.hires && a.wide == b.wide; }
static void print_shot(const char *label, Shot s) {
    printf("shot %s n=%llu h=%llu w=%llu\n", label, (unsigned long long)s.native,
           (unsigned long long)s.hires, (unsigned long long)s.wide);
}
static int region_equal(const uint16_t *a, const uint16_t *b, int r) {
    const int x = DITHER_REG[r][0], y = DITHER_REG[r][1], w = DITHER_REG[r][2], h = DITHER_REG[r][3];
    for (int yy = y; yy < y + h; yy++)
        if (memcmp(a + yy * 1024 + x, b + yy * 1024 + x, (size_t)w * 2)) return 0;
    return 1;
}
static double region_mean(const uint16_t *v, int r) {
    long s = 0; int n = 0;
    for (int y = DITHER_REG[r][1]; y < DITHER_REG[r][1] + DITHER_REG[r][3]; y++)
        for (int x = DITHER_REG[r][0]; x < DITHER_REG[r][0] + DITHER_REG[r][2]; x++) {
            uint16_t p = v[y * 1024 + x]; s += (p & 31) + ((p >> 5) & 31) + ((p >> 10) & 31); n += 3;
        }
    return (double)s / n;
}

int main(void) {
    if (SDL_Init(SDL_INIT_VIDEO) != 0) { fprintf(stderr, "SKIP no video\n"); return 77; }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#if defined(__APPLE__)
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
#endif
    SDL_Window *win = SDL_CreateWindow("Dithering hidden test", 0, 0, 320, 240,
                                       SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    if (!win) { fprintf(stderr, "SKIP no window\n"); return 77; }
    check(gr_dithering() == 1, "facade default");
    gr_set_dithering(2);
    gr_set_backend(GR_BACKEND_OPENGL);
    check(gl_renderer_dithering() == 2, "facade applies mode on selection");
    gr_set_dithering(1);
    gr_init(vram);
    gr_set_scale(k_test_scale);
    gl_renderer_set_dynamic_resolution(1);
    gl_renderer_set_swap_interval(0);
    if (!gl_renderer_init_context(win)) { fprintf(stderr, "SKIP no GL context\n"); return 77; }
    memset(&dither_backend, 0, sizeof dither_backend);
    dither_backend.set_draw_area = gr_set_draw_area;
    dither_backend.set_draw_offset = gr_set_draw_offset;
    dither_backend.wide_set_target = gr_wide_set_target;
    dither_backend.set_mask_bits = gr_set_mask_bits;
    dither_backend.set_semi_transparency = gr_set_semi_transparency;
    dither_backend.set_dither = gr_set_dither;
    dither_backend.fill_rect = gr_fill_rect;
    dither_backend.wide_clear = gr_wide_clear;
    dither_backend.set_depth_triangle = gr_set_depth_triangle;
    dither_backend.draw_gouraud_triangle = gr_draw_gouraud_triangle;
    dither_backend.draw_shaded_line = gr_draw_shaded_line;
    dither_backend.set_color_modulation = gr_set_color_modulation;
    dither_backend.draw_shaded_textured_triangle = gr_draw_shaded_textured_triangle;
    dither_backend.draw_flat_triangle = gr_draw_flat_triangle;
    dither_backend.draw_flat_rect = gr_draw_flat_rect;
    dither_backend.draw_line = gr_draw_line;
    dither_backend.draw_textured_rect = gr_draw_textured_rect;
    dither_backend.set_polygon_rect = gr_set_polygon_rect;
    dither_backend.vram_transfer_in = gr_vram_transfer_in;
    dither_textures(&dither_backend);
    gr_wide_configure(426, 53);
    static uint16_t ref[1024 * 512], dith[1024 * 512];

    check(gl_renderer_dithering() == 1, "facade live change");
    gr_set_dithering(7);
    check(gr_dithering() == 0, "odd dithering mode becomes off");
    gr_set_dithering(1);
    /* Off: true colour whatever the bit. */
    gr_set_dithering(0);
    scene(0, 0); Shot off0 = shot(); print_shot("off bit=0", off0); memcpy(ref, nat, sizeof ref);
    scene(1, 0); Shot off1 = shot(); print_shot("off bit=1", off1);
    check(same(off0, off1), "off: dither bit changes nothing");
    for (int mode = 1; mode <= 2; mode++) {
        gr_set_dithering(mode);
        scene(0, 0); Shot clear = shot(); print_shot(mode == 1 ? "mode=1 bit=0" : "mode=2 bit=0", clear);
        check(same(off0, clear), "bit clear: nothing is dithered");
        scene(1, 0); Shot on = shot(); print_shot(mode == 1 ? "mode=1 bit=1" : "mode=2 bit=1", on);
        memcpy(dith, nat, sizeof dith);
        check(on.wide != off0.wide, "native-wide margin dithers too");
        for (int r = 0; r < R_N; r++) {
            const int eq = region_equal(ref, dith, r);
            const double m0 = region_mean(ref, r), m1 = region_mean(dith, r);
            printf("mode=%d %-32s %s mean %.2f -> %.2f\n", mode, DITHER_RNAME[r], eq ? "unchanged" : "dithered", m0, m1);
            char msg[128];
            snprintf(msg, sizeof msg, "%s: %s", DITHER_RNAME[r], DITHER_ELIGIBLE[r] ? "dithered" : "never dithered");
            /* "fine" at 4x: the native pack sees the top-left sample of each
             * 4x4 block, i.e. one pattern cell (-4), still a change. */
            check(DITHER_ELIGIBLE[r] ? !eq : eq, msg);
            /* Mean over the native pack: the default reads the whole pattern;
             * "fine" at 4x reads one pattern cell per block. */
            if (DITHER_ELIGIBLE[r] && mode == 1) check(fabs(m1 - m0) < 1.0, "dither keeps the mean brightness");
        }
        /* PGXP depth: the same scene, depth-tested. */
        gl_renderer_set_pgxp_depth(1);
        scene(1, 1); Shot dep = shot(); print_shot(mode == 1 ? "mode=1 pgxp depth" : "mode=2 pgxp depth", dep);
        check(dep.native == on.native, "PGXP depth path dithers the same");
        gl_renderer_set_pgxp_depth(0);
        /* Render thread: bit, mode and per-primitive eligibility recorded. */
        check(gl_renderer_render_thread_start(2) == 1, "render thread started");
        /* The render thread's own table must carry a live change too. */
        gr_set_dithering(0);
        check(gl_renderer_dithering() == 0, "live change with the render thread on");
        gr_set_dithering(mode);
        scene(1, 0);
        gl_renderer_render_thread_sync("dither");
        Shot rt = shot(); print_shot(mode == 1 ? "mode=1 render-thread" : "mode=2 render-thread", rt);
        gl_renderer_render_thread_stop();
        check(same(rt, on), "render thread gives the same pixels");
        /* With accurate_blending every dithered gradient channel is on the
         * k*8 grid (the surface basis). */
        const int acc0 = gl_renderer_accurate_blending();
        gl_renderer_set_accurate_blending(1);
        scene(1, 0); Shot accurate = shot(); print_shot(mode == 1 ? "mode=1 accurate" : "mode=2 accurate", accurate);
        int off_basis = 0;
        for (int y = 0; y < 40 * gr_scale(); y++)
            for (int x = 0; x < 150 * gr_scale(); x++)
                off_basis += ((hi[y * DW * gr_scale() + x] & 0xff) % 8) != 0;
        printf("mode=%d accurate: gradient channels off the k*8 grid=%d\n", mode, off_basis);
        check(off_basis == 0, "dither output follows the accurate (k*8) basis");
        gl_renderer_set_accurate_blending(acc0);
        if (mode == 1) {   /* default: guest VRAM independent of the scale */
            check(gl_renderer_step_internal_scale_now(1) == 1, "step to 1x");
            scene(1, 0); Shot one = shot(); print_shot("mode=1 1x", one);
            (void)one;
            /* Lines are drawn as one-native-pixel quads above 1x (see
             * test_gl_scale_invariance.c), so they are not compared. */
            int inv = 1;
            for (int r = 0; r < R_N; r++)
                if (r != R_SHADED_LINE && r != R_FLAT_LINE) inv &= region_equal(dith, nat, r);
            check(inv, "default dithering: native VRAM at 4x equals 1x");
            check(gl_renderer_step_internal_scale_now(k_test_scale) == 1, "back to 4x");
        }
    }
    gr_set_dithering(0);
    scene(1, 0); Shot back = shot();
    print_shot("off again bit=1", back);
    check(same(back, off0), "off again restores the exact true-colour image");
    gl_renderer_set_accurate_blending(0);
    for (int scale = 4; scale >= 1; scale /= 4) {
        if (scale == 1) check(gl_renderer_step_internal_scale_now(1) == 1, "reference scale");
        for (int mode = 1; mode <= 2; ++mode) {
            gr_set_dithering(mode);
            draw_reference(&dither_backend);
            gl_renderer_render_thread_frame_boundary();
            (void)shot();
            verify_reference((const uint8_t *)hi,DW*scale,scale,mode,8.f/255.f,255.f/128.f);
        }
    }
    check(glGetError() == GL_NO_ERROR, "GL errors");
    printf("checks=%d failures=%d\n", checks, failures);
    gl_renderer_shutdown(); SDL_DestroyWindow(win); SDL_Quit();
    return failures ? 1 : 0;
}
