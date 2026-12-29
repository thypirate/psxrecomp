/* test_sw_wide_margins.c -- gr_wide_copy_margins in the software renderer.
 *
 * A title that copies or recolours its finished framebuffer reaches only the
 * canonical columns; this operation repeats it in both margins of the wide
 * surface. Checked at native and 3x: a copy moves the margins of the named rows
 * and nothing else, a recolour works in place, rounds down, caps at 31 and keeps
 * bit 15. */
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

static uint16_t vram[1024 * 512];
static int failures;
#define CHECK(condition, message) do { \
    if (!(condition)) { fprintf(stderr, "FAIL: %s\n", message); failures++; } \
} while (0)
enum { OFF = 40, WIDE = 512 + 2 * OFF, ROWS = 240 };

static uint16_t pattern(int x, int y) { return (uint16_t)((x * 2654435761u + y * 40503u) >> 13); }
static void fill(uint16_t *p, int s) {
    for (int y = 0; y < 512 * s; y++)
        for (int x = 0; x < WIDE * s; x++) p[(size_t)y * WIDE * s + x] = pattern(x, y);
}
static uint16_t dark_blue(uint16_t p) {
    const int sum = (p & 31) + ((p >> 5) & 31) + ((p >> 10) & 31);
    const int rg = sum * 341 >> 11, b = sum * 1365 >> 12;
    return (uint16_t)((p & 0x8000) | rg | rg << 5 | b << 10);
}

static void run(int s) {
    static const int32_t tint[9] = { 682, 682, 682, 682, 682, 682, 1365, 1365, 1365 };
    static const int32_t bright[9] = { 40960, 0, 0, 0, -4096, 0, 0, 0, 4096 };
    sw_renderer_init(vram);
    sw_renderer_set_scale(s);
    sw_wide_configure(WIDE, OFF);
    uint16_t *p = wide_surf_for(0);
    if (!p) { CHECK(0, "wide surface"); return; }
    for (int pass = 0; pass < 3; pass++) {
        const int from = pass == 2 ? 256 : 0, to = pass == 0 ? 256 : from;
        const int32_t *m = pass == 0 ? NULL : pass == 1 ? tint : bright;
        int bad_margin = 0, bad_rest = 0;
        fill(p, s);
        sw_wide_copy_margins(0, from, to, ROWS, m);
        for (int y = 0; y < 512 * s; y++)
            for (int x = 0; x < WIDE * s; x++) {
                const uint16_t got = p[(size_t)y * WIDE * s + x];
                const int hit = (x < OFF * s || x >= (WIDE - OFF) * s) &&
                                y >= to * s && y < (to + ROWS) * s;
                const uint16_t was = pattern(x, hit ? y + (from - to) * s : y);
                uint16_t want = was;
                if (hit && pass == 1) want = dark_blue(was);
                if (hit && pass == 2) {
                    const int r = (was & 31) * 10;
                    want = (uint16_t)((was & 0xFC00) | (r > 31 ? 31 : r));
                }
                if (got != want) { if (hit) bad_margin++; else bad_rest++; }
            }
        CHECK(!bad_margin, pass == 0 ? "copied margins" : pass == 1 ? "tinted margins" : "capped margins");
        CHECK(!bad_rest, "pixels outside the margins changed");
    }
    sw_wide_copy_margins(512, 0, 256, ROWS, NULL);   /* no such surface: nothing to do */
}

int main(void) {
    run(1);
    run(3);
    if (failures) return 1;
    puts("sw_wide_margins: all tests passed");
    return 0;
}
