/* sw_set_soft_texture: filtered while it is on, the player's filter after it,
 * and never where the software renderer owns the guest-visible VRAM. */
#include <stdio.h>
#include <string.h>
#include "../src/gpu_sw_renderer.c"

int g_ws_bd_stretch_on, g_ws_bd_stretch_pct;
int psx_ws_prim_in_backdrop(void) { return 0; }
int g_psx_vram_dirty_tracking;
void gpu_vram_dirty_mark_row_impl(uint32_t y) { (void)y; }
void gpu_vram_dirty_mark_rect(int x, int y, int w, int h) { (void)x; (void)y; (void)w; (void)h; }
void gpu_vram_dirty_mark_all(void) {}

static uint16_t vram[1024 * 512];
static uint16_t nearest[64 * 64], bilinear[64 * 64], now[64 * 64];
static int failures;
#define CHECK(condition, message) do { \
    if (!(condition)) { fprintf(stderr, "FAIL: %s\n", message); failures++; } \
} while (0)

static void draw(uint16_t *out) {
    for (int y = 0; y < 64; y++) memset(vram + y * 1024, 0, 64 * 2);
    sw_draw_textured_triangle(0, 0, 0, 0, 64, 0, 8, 0, 0, 64, 0, 8, 0, 0, (uint16_t)((2u << 7) | 8u));
    for (int y = 0; y < 64; y++) memcpy(out + y * 64, vram + y * 1024, 64 * 2);
}
#define SAME(a, b) (!memcmp(a, b, sizeof a))

int main(void) {
    sw_renderer_init(vram);
    sw_set_draw_area(0, 0, 1023, 511);
    sw_set_draw_offset(0, 0);
    sw_set_color_modulation(128, 128, 128, 1);
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++) vram[y * 1024 + 512 + x] = ((x + y) & 1) ? 0x001f : 0x7c00;
    draw(nearest);
    sw_set_texture_filter(1); draw(bilinear); sw_set_texture_filter(0);
    CHECK(!SAME(nearest, bilinear), "the filter changes the picture");
    sw_set_soft_texture(1); draw(now); CHECK(SAME(now, bilinear), "soft is the bilinear picture");
    sw_set_faithful_authority(1); draw(now); CHECK(SAME(now, nearest), "guest-visible VRAM is never filtered");
    sw_set_faithful_authority(0); draw(now); CHECK(SAME(now, bilinear), "soft again after that");
    sw_set_soft_texture(0); draw(now); CHECK(SAME(now, nearest), "the player's filter afterwards");
    sw_set_texture_filter(1); sw_set_soft_texture(1); sw_set_soft_texture(0); draw(now);
    CHECK(SAME(now, bilinear), "a player's bilinear filter survives");
    if (failures) return 1;
    puts("sw_soft_texture_test: all checks passed");
    return 0;
}
