#ifndef DITHER_REF_H
#define DITHER_REF_H
static const int matrix5[4][4] = {{-4, 0, -3, 1}, {2, -2, 3, -1}, {-3, 1, -4, 0}, {3, -1, 2, -2}};
static int ref5(float c, int x, int y) {
    int k = (int)((255.0f * c + (float)matrix5[y & 3][x & 3]) / 8.0f);
    if (k < 0) k = 0;
    if (k > 31) k = 31;
    return k;
}

/* Compare every channel inside the triangle, away from coverage edges. */
typedef struct {
    const char *name;
    int mode, scale, count, skipped, wrong;
} DitherCheck;

static void compare_value(DitherCheck *c, int x, int y, int actual, int expected) {
    ++c->count;
    if (actual != expected && !c->wrong++)
        fprintf(stderr, "FAIL %s mode=%d scale=%d pixel=(%d,%d) got=%d expected=%d\n", c->name, c->mode, c->scale, x, y,
                actual, expected);
}

static void finish_check(DitherCheck c) {
    printf("%s mode=%d scale=%d compared=%d skipped=%d wrong=%d\n", c.name, c.mode, c.scale, c.count, c.skipped,
           c.wrong);
    if (!c.count) fprintf(stderr, "FAIL %s mode=%d scale=%d no samples\n", c.name, c.mode, c.scale);
    if (!c.count || c.wrong) ++failures;
}

static void sample_block(DitherCheck *c, const uint8_t *rgba, int stride, int left, int top, int side, float value,
                         int grid) {
    int s = c->scale;
    for (int y = top * s; y < (top + side) * s; ++y)
        for (int x = left * s; x < (left + side) * s; ++x) {
            int u = grid == 2 ? x : x / s, v = grid == 2 ? y : y / s;
            float step = (value * 255.f + matrix5[v & 3][u & 3]) / 8.f;
            if (grid && fabsf(step - roundf(step)) < .01f) {
                c->skipped += 3;
                continue;
            }
            int expected = grid ? ref5(value, u, v) : (int)roundf(value * 255.f);
            for (int k = 0; k < 3; ++k) {
                int byte = rgba[4 * (y * stride + x) + k];
                compare_value(c, x, y, grid ? (byte * 31 + 127) / 255 : byte, expected);
            }
        }
}

static void grey_triangle(const GpuRenderBackend *b, int x, int y, int grey) {
    uint16_t col = grey * 0x421;
    b->draw_gouraud_triangle(x, y, col, x + 32, y, col, x, y + 32, col);
}

static void draw_reference(const GpuRenderBackend *b) {
    static uint16_t page[128 * 128];
    for (int i = 0; i < 128 * 128; ++i)
        page[i] = 17 * 0x421;
    b->vram_transfer_in(512, 0, 128, 128, page);
    b->set_dither(1);
    for (int i = 0; i < 32; ++i)
        grey_triangle(b, 32 * (i % 8), 32 * (i / 8), i);
    for (int i = 0; i < 2; ++i) {
        int x = 128 * i, uv = i ? 128 : 64;
        /* 117 puts the two modulation formulas on opposite sides of a step. */
        uint32_t col = 0x757575;
        b->draw_shaded_textured_triangle(x, 128, 0, 0, col, x + 128, 128, uv, 0, col, x, 256, 0, uv, col, 0, 0, 0x108,
                                         0);
    }
}

/* GL supplies grey*8/255 and modulates by 255/128. Vulkan uses grey/31 and 2. */
static void verify_reference(const uint8_t *rgba, int stride, int scale, int mode, float grey_unit, float factor) {
    DitherCheck grey = {"32 greys", mode, scale};
    for (int i = 0; i < 32; ++i)
        sample_block(&grey, rgba, stride, 32 * (i % 8) + 1, 32 * (i / 8) + 1, 14, i * grey_unit, mode);
    finish_check(grey);
    for (int i = 0; i < 2; ++i) {
        DitherCheck tex = {i ? "pixel copy" : "stretched texture", mode, scale};
        sample_block(&tex, rgba, stride, 128 * i + 1, 129, 60, 17 / 31.f * 117 / 255.f * factor, i ? 1 : mode);
        finish_check(tex);
    }
}
#endif
