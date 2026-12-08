/* gl_renderer_set_fmv_upload_filter (15-bit movie uploads) on a real, hidden
 * OpenGL context at 4x.
 *
 * A synthetic 64x32 picture (a hard diagonal edge between two colours over a
 * gradient) is uploaded at (0,0) as four 16x32 strips marked as MDEC output
 * (gr_vram_upload_source), the way SF3's title sends its background:
 *  - filter off: the hr surface is the nearest blit (every 4x4 block one
 *    colour), and a marked upload equals an unmarked one byte for byte;
 *  - bicubic: the guest VRAM read back after a pack of the whole picture is
 *    the uploaded data exactly, every block's top-left hr sample is the
 *    nearest blit's, and the edge is reconstructed (blocks along it are no
 *    longer one colour, its hardest hr step shrinks);
 *  - the picture sent over two flushes (strips 0-2, then 3) ends identical to
 *    one flush: the seam at the earlier flush's edge is redrawn;
 *  - a rect drawn over the filtered picture afterwards stays one flat colour
 *    (sharp), and its pixels read back exactly;
 *  - an unmarked upload over part of the filtered picture lands as the
 *    nearest blit, and a later marked strip does not redraw into it.
 * Original source-owned scene; no retail payload. */
#define main scale_fixture_main
#include "test_gl_scale_invariance.c"
#undef main

#define PW 64
#define PH 32
#define TS 4
static uint16_t pic[PW * PH];
static uint16_t c15(int r, int g, int b) { return (uint16_t)((r & 31) | (g & 31) << 5 | (b & 31) << 10); }
static void make_pic(void) {
    for (int y = 0; y < PH; y++)
        for (int x = 0; x < PW; x++) {
            int g = (x * 31) / (PW - 1);
            pic[y * PW + x] = (x > 2 * y + 6) ? c15(30, g, 4) : c15(3, 8, 28 - g / 2);
        }
}
static void upload_strip(int sx, int marked) {
    uint16_t strip[16 * PH];
    for (int y = 0; y < PH; y++)
        for (int x = 0; x < 16; x++) strip[y * 16 + x] = pic[y * PW + sx + x];
    if (marked) glb_vram_upload_source(GR_UPLOAD_SRC_MDEC15);
    glb_vram_transfer_in(sx, 0, 16, PH, strip);
}
static void upload_pic(int split) {
    for (int s = 0; s < 4; s++) {
        if (split && s == 3) flush_cpu_upload();
        upload_strip(s * 16, 1);
    }
    flush_cpu_upload();
}
/* The hr pixels of native rect (x, y, w, h), RGBA rows bottom-up (GL order). */
static uint8_t *read_hr(int x, int y, int w, int h) {
    const int S = s_hr_scale;
    uint8_t *p = (uint8_t *)malloc((size_t)w * S * h * S * 4);
    p_glBindFramebuffer(PSXGL_READ_FRAMEBUFFER, s_hr_fbo);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(x * S, y * S, w * S, h * S, GL_RGBA, GL_UNSIGNED_BYTE, p);
    p_glBindFramebuffer(PSXGL_READ_FRAMEBUFFER, 0);
    return p;
}
static const uint8_t *hr_px(const uint8_t *p, int w, int X, int Y) {
    return p + ((size_t)Y * w * s_hr_scale + X) * 4;
}
/* Blocks (native texels) whose TSxTS hr pixels are not all one colour. */
static int mixed_blocks(const uint8_t *p, int w, int h) {
    int n = 0;
    for (int by = 0; by < h; by++)
        for (int bx = 0; bx < w; bx++) {
            const uint8_t *a = hr_px(p, w, bx * TS, by * TS);
            int mixed = 0;
            for (int j = 0; j < TS && !mixed; j++)
                for (int i = 0; i < TS; i++)
                    if (memcmp(a, hr_px(p, w, bx * TS + i, by * TS + j), 3)) { mixed = 1; break; }
            n += mixed;
        }
    return n;
}
/* The edge's hardest step: per hr row, the largest luma difference between
 * horizontal neighbours, averaged over the rows. Nearest jumps the whole
 * contrast in one pixel; a reconstruction spreads it. */
static double edge_step(const uint8_t *p, int w, int h) {
    double sum = 0;
    const int W = w * TS, H = h * TS;
    for (int Y = 0; Y < H; Y++) {
        double mx = 0;
        for (int X = 0; X + 1 < W; X++) {
            const uint8_t *a = hr_px(p, w, X, Y), *b = hr_px(p, w, X + 1, Y);
            double d = fabs(0.299 * (b[0] - a[0]) + 0.587 * (b[1] - a[1]) + 0.114 * (b[2] - a[2]));
            if (d > mx) mx = d;
        }
        sum += mx;
    }
    return sum / H;
}
static int topleft_equal(const uint8_t *a, const uint8_t *b, int w, int h) {
    for (int by = 0; by < h; by++)
        for (int bx = 0; bx < w; bx++)
            if (memcmp(hr_px(a, w, bx * TS, by * TS), hr_px(b, w, bx * TS, by * TS), 4)) return 0;
    return 1;
}
static void clear_area(void) {
    glb_fill_rect(0, 0, 128, 64, 0);
    flush_cpu_upload();
}

int main(void) {
    if (SDL_Init(SDL_INIT_VIDEO) != 0) { fprintf(stderr, "SKIP no video\n"); return 77; }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#if defined(__APPLE__)
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
#endif
    SDL_Window *win = SDL_CreateWindow("FMV upload filter hidden test", 0, 0, 640, 480,
                                       SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    if (!win) { fprintf(stderr, "SKIP no window\n"); return 77; }
    glb_init(vram); glb_set_scale(TS); gl_renderer_set_swap_interval(0);
    if (!gl_renderer_init_context(win)) { fprintf(stderr, "SKIP no GL context\n"); return 77; }
    check(s_hr_scale == TS, "hr surface at 4x");
    make_pic();
    const size_t hb = (size_t)PW * TS * PH * TS * 4;
    uint64_t st[3]; int scale = 0;

    /* Off (the default): nearest, and the mark changes nothing. */
    check(gl_renderer_fmv_upload_filter_stats(st, &scale) == 0, "off by default");
    clear_area();
    for (int s = 0; s < 4; s++) upload_strip(s * 16, 0);
    flush_cpu_upload();
    uint8_t *plain = read_hr(0, 0, PW, PH);
    clear_area();
    upload_pic(0);
    uint8_t *off = read_hr(0, 0, PW, PH);
    check(memcmp(plain, off, hb) == 0, "off: a marked upload is the plain blit");
    check(mixed_blocks(off, PW, PH) == 0, "off: every block one colour");
    gl_renderer_fmv_upload_filter_stats(st, &scale);
    check(st[0] == 0 && st[1] == 0, "off: nothing counted");

    /* Bicubic, one flush. */
    gl_renderer_set_fmv_upload_filter(3);
    check(gl_renderer_fmv_upload_filter_stats(st, &scale) == 3 && scale == TS, "bicubic active");
    clear_area();
    upload_pic(0);
    uint8_t *one = read_hr(0, 0, PW, PH);
    gl_renderer_fmv_upload_filter_stats(st, &scale);
    check(st[0] == 4 && st[1] == 1 && st[2] == (uint64_t)PW * PH, "4 uploads, 1 merged rect filtered");
    const int mixed = mixed_blocks(one, PW, PH);
    const double sc_off = edge_step(off, PW, PH), sc_on = edge_step(one, PW, PH);
    printf("bicubic: mixed blocks %d of %d, edge step off=%.1f on=%.1f\n", mixed, PW * PH, sc_off, sc_on);
    check(mixed > PW * PH / 4, "bicubic: blocks reconstructed");
    check(sc_on < sc_off * 0.6, "bicubic: the edge is spread over several hr pixels");
    check(topleft_equal(one, off, PW, PH), "bicubic: every block's top-left sample is the texel");
    /* Pack the whole picture (a draw marks it dirty), then read guest VRAM. */
    /* Mark the whole picture as GPU-written (as a draw over it would), wipe
     * the CPU array there, then read it back: pack hr -> raw -> CPU. */
    check(!cpu_vram_authoritative(), "the hr surface is authoritative");
    rect_add(&s_pack_dirty, 0, 0, PW - 1, PH - 1);
    rect_add(&s_cpu_dirty, 0, 0, PW - 1, PH - 1);
    s_gpu_dirty = 1;
    for (int y = 0; y < PH; y++) memset(vram + (size_t)y * 1024, 0x5a, PW * 2);
    uint16_t back[PW * PH];
    glb_vram_transfer_out(0, 0, PW, PH, back);
    check(!s_pack_dirty.set, "the picture was packed");
    check(memcmp(back, pic, sizeof pic) == 0, "bicubic: guest VRAM after a pack is the uploaded data");

    /* Two flushes end identical to one. */
    clear_area();
    upload_pic(1);
    uint8_t *two = read_hr(0, 0, PW, PH);
    check(memcmp(one, two, hb) == 0, "split over two flushes == one flush");

    /* A flat rect drawn over the picture stays sharp and reads back exactly. */
    glb_fill_rect(20, 10, 12, 6, 0x7fff);
    flush_cpu_upload();
    uint8_t *drawn = read_hr(0, 0, PW, PH);
    int flat = 1;
    for (int Y = 10 * TS; Y < 16 * TS; Y++)
        for (int X = 20 * TS; X < 32 * TS; X++)
            if (memcmp(hr_px(drawn, PW, X, Y), hr_px(drawn, PW, 20 * TS, 10 * TS), 3)) flat = 0;
    check(flat, "a rect drawn on top stays one colour");
    /* A marked strip re-sent next to it: the redraw must not cover the rect
     * (the draw ended the filtered region). */
    upload_strip(32, 1);
    flush_cpu_upload();
    uint8_t *after = read_hr(0, 0, PW, PH);
    int kept = 1;
    for (int Y = 10 * TS; Y < 16 * TS; Y++)
        for (int X = 20 * TS; X < 32 * TS; X++)
            if (memcmp(hr_px(after, PW, X, Y), hr_px(drawn, PW, X, Y), 3)) kept = 0;
    check(kept, "a later marked strip does not redraw over the drawn rect");

    /* An unmarked upload over the filtered picture lands as the nearest blit. */
    clear_area();
    upload_pic(0);
    uint16_t patch[8 * 8];
    for (int i = 0; i < 64; i++) patch[i] = pic[(i / 8 + 4) * PW + (i % 8) + 24];
    glb_vram_transfer_in(24, 4, 8, 8, patch);
    flush_cpu_upload();
    uint8_t *pl = read_hr(24, 4, 8, 8);
    check(mixed_blocks(pl, 8, 8) == 0, "an unmarked upload over it is nearest");

    gl_renderer_set_fmv_upload_filter(FMV_FILTER_ENHANCED);
    clear_area();
    upload_pic(0);
    uint8_t *enhanced = read_hr(0, 0, PW, PH);
    check(s_fmv_upload.scaled && s_fmv_compose.id, "enhanced upload shaders compiled and ran");
    check(memcmp(one, enhanced, hb) != 0, "enhanced differs from bicubic");
    check(topleft_equal(enhanced, off, PW, PH), "enhanced preserves every pack sample");
    rect_add(&s_pack_dirty, 0, 0, PW - 1, PH - 1);
    rect_add(&s_cpu_dirty, 0, 0, PW - 1, PH - 1);
    s_gpu_dirty = 1;
    for (int y = 0; y < PH; y++) memset(vram + (size_t)y * 1024, 0x5a, PW * 2);
    glb_vram_transfer_out(0, 0, PW, PH, back);
    check(memcmp(back, pic, sizeof pic) == 0, "enhanced guest VRAM survives a pack");
    clear_area();
    upload_pic(1);
    uint8_t *split = read_hr(0, 0, PW, PH);
    check(memcmp(enhanced, split, hb) == 0, "enhanced split upload has no seam");
    glb_fill_rect(20, 10, 12, 6, 0x7fff);
    flush_cpu_upload();
    upload_strip(32, 1);
    flush_cpu_upload();
    uint8_t *overlay = read_hr(20, 10, 12, 6);
    int same = 1;
    for (int y = 0; y < 6 * TS; ++y)
        if (memcmp(hr_px(overlay, 12, 0, y), hr_px(drawn, PW, 20 * TS, 10 * TS + y),
                   12 * TS * 4)) same = 0;
    check(same, "enhanced upload leaves overlay identical to bicubic");

    free(enhanced); free(split); free(overlay);
    free(plain); free(off); free(one); free(two); free(drawn); free(after); free(pl);
    check(glGetError() == GL_NO_ERROR, "GL errors");
    printf("checks=%d failures=%d\n", checks, failures);
    gl_renderer_shutdown(); SDL_DestroyWindow(win); SDL_Quit();
    return failures ? 1 : 0;
}
