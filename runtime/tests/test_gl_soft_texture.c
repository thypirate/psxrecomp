/* gr_set_soft_texture on a real, hidden OpenGL context, through the facade as
 * gpu.c uses it: the polygons drawn while it is on look exactly as with the
 * bilinear filter, the ones before and after exactly as without it, also at
 * one texel per native pixel, and the render thread gives the same pixels.
 * Original source-owned scene; no retail payload. */
#define main rt_fixture_main
#include "test_gl_render_thread.c"
#undef main

#define DW 320
#define DH 240
#define SCALE 4
typedef uint32_t Shot[DW * SCALE * DH * SCALE];
static Shot nearest, bilinear, soft, threaded;

static void quad(int x, int y, int size, int texels) {
    gr_draw_textured_triangle(x, y, 0, 0, x + size, y, texels, 0, x, y + size, 0, texels, 512, 256, 8);
    gr_draw_textured_triangle(x + size, y, texels, 0, x + size, y + size, texels, texels, x, y + size, 0, texels,
                              512, 256, 8);
}
/* Left: before the hint. Middle: an enlarged and a 1:1 picture with it. Right: after it. */
static void scene(int filter, int use_soft, uint32_t *out) {
    gr_set_texture_filter(filter);
    gr_set_draw_area(0, 0, DW - 1, DH - 1);
    gr_set_draw_offset(0, 0);
    gr_set_mask_bits(0, 0);
    gr_set_semi_transparency(0, 0);
    gr_fill_rect(0, 0, DW, DH, 0);
    gr_set_color_modulation(128, 128, 128, 1);
    quad(8, 8, 64, 8);
    if (use_soft) gr_set_soft_texture(1);
    quad(108, 8, 64, 8);
    quad(108, 108, 16, 16);
    if (use_soft) gr_set_soft_texture(0);
    quad(208, 8, 64, 8);
    gl_renderer_render_thread_frame_boundary();
    static uint16_t native[1024 * 512];
    gr_vram_transfer_out(0, 0, 1024, 512, native);
    int w = 0, h = 0;
    const int n = gl_renderer_read_display_hires(0, 0, DW, DH, out, DW * SCALE * DH * SCALE, &w, &h);
    check(n == DW * SCALE * DH * SCALE, "hires readback");
}
/* pixels that differ between two pictures in native columns x0 to x1 and rows y0 to y1 */
static int differ(const uint32_t *a, const uint32_t *b, int x0, int x1, int y0, int y1) {
    int n = 0;
    for (int y = y0 * SCALE; y < y1 * SCALE; y++)
        for (int x = x0 * SCALE; x < x1 * SCALE; x++) n += a[y * DW * SCALE + x] != b[y * DW * SCALE + x];
    return n;
}

int main(void) {
    if (SDL_Init(SDL_INIT_VIDEO) != 0) { fprintf(stderr, "SKIP no video\n"); return 77; }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#if defined(__APPLE__)
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
#endif
    SDL_Window *win = SDL_CreateWindow("Soft texture hidden test", 0, 0, 320, 240,
                                       SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    if (!win) { fprintf(stderr, "SKIP no window\n"); return 77; }
    gr_set_backend(GR_BACKEND_OPENGL);
    gr_init(vram);
    gr_set_scale(SCALE);
    gl_renderer_set_swap_interval(0);
    if (!gl_renderer_init_context(win)) { fprintf(stderr, "SKIP no GL context\n"); return 77; }
    /* 4-bit page at 512,0 with a checker of two colours; palette at 512,256 */
    static uint16_t page[64 * 64], palette[16] = {0x001f, 0x7c00};
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++) page[y * 64 + x] = (y & 1) ? 0x0101 : 0x1010;
    gr_vram_transfer_in(512, 0, 64, 64, page);
    gr_vram_transfer_in(512, 256, 16, 1, palette);

    scene(0, 0, nearest);
    scene(1, 0, bilinear);
    scene(0, 1, soft);
    check(differ(nearest, bilinear, 100, 200, 0, 100) > 1000, "the filter changes an enlarged picture");
    check(!differ(soft, bilinear, 100, 200, 0, 100), "soft: the enlarged picture is the bilinear one");
    check(differ(soft, nearest, 100, 200, 100, DH) > 100, "soft: one texel per pixel is filtered too");
    check(!differ(soft, nearest, 0, 100, 0, DH), "the polygons before it keep the player's filter");
    check(!differ(soft, nearest, 200, DW, 0, DH), "the polygons after it keep the player's filter");
    check(gr_texture_filter() == 0, "the player's setting is unchanged");
    check(gl_renderer_render_thread_start(2) == 1, "render thread started");
    scene(0, 1, threaded);
    gl_renderer_render_thread_sync("soft");
    gl_renderer_render_thread_stop();
    check(!differ(soft, threaded, 0, DW, 0, DH), "the render thread gives the same pixels");
    check(glGetError() == GL_NO_ERROR, "GL errors");
    printf("checks=%d failures=%d\n", checks, failures);
    gl_renderer_shutdown(); SDL_DestroyWindow(win); SDL_Quit();
    return failures ? 1 : 0;
}
