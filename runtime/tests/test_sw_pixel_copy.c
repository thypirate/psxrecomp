/* test_sw_pixel_copy.c -- a screen faded by drawing it again every frame.
 *
 * A 15-bit texture page drawn one texel per pixel (psx_uv_tri_pixel_copy) must
 * show each pixel's own texel: an interpolated coordinate a rounding error below
 * its integer, or a texture filter, moves the picture a little on every pass.
 * Checked at native and at 3x internal resolution: a copy into other VRAM is
 * exact, and a screen dimmed over itself keeps every pixel in step until black.
 * The GL fixture (test_gl_blend_accuracy.c) checks the same on the shader path. */
#include <stdio.h>
#include <string.h>
#include "../src/gpu_sw_renderer.c"

int g_ws_bd_stretch_on, g_ws_bd_stretch_pct;
int psx_ws_prim_in_backdrop(void) { return 0; }
int g_psx_vram_dirty_tracking;
void gpu_vram_dirty_mark_row_impl(uint32_t y) { (void)y; }
void gpu_vram_dirty_mark_rect(int x, int y, int w, int h) {
    (void)x; (void)y; (void)w; (void)h;
}
void gpu_vram_dirty_mark_all(void) {}

static uint16_t vram[1024 * 512], before[1024 * 512];
static int failures;
#define CHECK(condition, message) do { \
    if (!(condition)) { fprintf(stderr, "FAIL: %s\n", message); failures++; } \
} while (0)

#define PAGE(y) ((uint16_t)((2u << 7) | ((y) ? 0x10u : 0u)))   /* 15-bit page at (0, y) */

static uint16_t pattern(int x, int y) {
    return (uint16_t)(0x0421 * (4 + (x * 7 + y * 13) % 27));   /* never texel 0 */
}

/* Two triangles, texel (x, y) of the page at (0, 0) onto (x, y + to). */
static void quad(int w, int h, int to, uint32_t colour) {
    sw_draw_shaded_textured_triangle(0, to, 0, 0, colour, w, to, w, 0, colour,
                                     0, to + h, 0, h, colour, 0, 0, PAGE(0), 0);
    sw_draw_shaded_textured_triangle(w, to, w, 0, colour, w, to + h, w, h, colour,
                                     0, to + h, 0, h, colour, 0, 0, PAGE(0), 0);
}

static void flat_quad(int w, int h, int to) {
    sw_draw_textured_triangle(0, to, 0, 0, w, to, w, 0, 0, to + h, 0, h, 0, 0, PAGE(0));
    sw_draw_textured_triangle(w, to, w, 0, w, to + h, w, h, 0, to + h, 0, h, 0, 0, PAGE(0));
}

int main(void) {
    static const int size[][2] = {{64, 64}, {255, 237}, {160, 120}, {251, 199}, {97, 211}, {33, 241}};
    sw_renderer_init(vram);
    for (int scale = 1; scale <= 3; scale += 2) for (int filter = 0; filter < 2; filter++) {
        sw_renderer_set_scale(scale);
        sw_set_draw_area(0, 0, 1023, 511);
        sw_set_draw_offset(0, 0);
        sw_set_texture_filter(filter);
        sw_set_color_modulation(128, 128, 128, 1);
        long wrong = 0, uneven = 0, dark = 0, left = 0;
        for (unsigned k = 0; k < sizeof size / sizeof *size; k++) for (int flat = 0; flat < 2; flat++) {
            const int w = size[k][0], h = size[k][1];
            memset(vram, 0, sizeof vram);
            for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) vram[y * 1024 + x] = pattern(x, y);
            if (flat) flat_quad(w, h, 256); else quad(w, h, 256, 0x808080);
            for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
                wrong += vram[(256 + y) * 1024 + x] != pattern(x, y);
                for (int i = 0; scale > 1 && i < scale * scale; i++)
                    wrong += g_hr[((256 + y) * scale + i / scale) * g_hr_w + x * scale + i % scale] != pattern(x, y);
            }
        }
        memset(vram, 0, sizeof vram);
        for (int y = 0; y < 237; y++) for (int x = 0; x < 255; x++)
            vram[y * 1024 + x] = (x * 5 + y * 3) % 11 ? 0x2108 : 0x7fff;
        memcpy(before, vram, sizeof vram);
        if (scale > 1) for (int i = 0; i < g_hr_w * g_hr_h; i++)
            g_hr[i] = vram[i / g_hr_w / scale * 1024 + i % g_hr_w / scale];
        for (int pass = 0; pass < 60; pass++) {
            quad(255, 237, 0, 0x707070);
            if (pass != 3 && pass != 59) continue;
            uint16_t level[2] = {0, 0}; int seen[2] = {0, 0};
            for (int y = 0; y < 237; y++) for (int x = 0; x < 255; x++) {
                const int dot = before[y * 1024 + x] == 0x7fff;
                for (int i = 0; i <= (scale > 1 ? scale * scale : 0); i++) {
                    const uint16_t c = (i ? g_hr[(y * scale + (i - 1) / scale) * g_hr_w + x * scale + (i - 1) % scale]
                                          : vram[y * 1024 + x]) & 0x7fff;
                    if (!seen[dot]) { seen[dot] = 1; level[dot] = c; }
                    uneven += c != level[dot];
                    if (pass == 3) dark += !c; else left += c != 0;
                }
            }
        }
        printf("scale=%d filter=%d wrong=%ld uneven=%ld dark=%ld left=%ld\n", scale, filter, wrong, uneven, dark, left);
        CHECK(wrong == 0, "a one-to-one copy is exact");
        CHECK(uneven == 0, "a screen drawn over itself does not smear");
        CHECK(dark == 0 && left == 0, "a screen drawn over itself fades to black, not at once");
    }
    if (failures) return 1;
    puts("sw_pixel_copy_test: all checks passed");
    return 0;
}
