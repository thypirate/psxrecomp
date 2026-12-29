#ifndef RUNTIME_TESTS_DITHER_SCENE_H
#define RUNTIME_TESTS_DITHER_SCENE_H

enum { R_GOURAUD, R_GOURAUD_FLATCOL, R_SHADED_LINE, R_TEX_MOD, R_TEX_NEUTRAL,
       R_FLAT_TRI, R_FLAT_RECT, R_FLAT_LINE, R_TEX_RAW, R_RECT_MOD, R_RECT_RAW,
       R_POLY_RECT, R_N };
static const int DITHER_REG[R_N][4] = {
    {0, 0, 160, 40}, /* gouraud */
    {170, 0, 60, 40}, /* gouraud equal colours */
    {240, 0, 70, 40}, /* shaded line */
    {0, 50, 70, 60}, /* modulated textured poly */
    {80, 50, 70, 60}, /* neutral-modulated textured poly */
    {160, 50, 60, 40}, /* flat triangle */
    {230, 50, 60, 40}, /* flat rect */
    {0, 120, 70, 30}, /* flat line */
    {80, 120, 70, 60}, /* raw textured poly */
    {160, 120, 64, 64}, /* modulated textured rect */
    {240, 120, 64, 64}, /* raw textured rect */
    {0, 190, 64, 40}, /* modulated quad drawn as a rect */
};
static const char *DITHER_RNAME[R_N] = {
    "gouraud", "gouraud equal colours", "shaded line",
    "modulated textured poly", "neutral-modulated textured poly",
    "flat triangle", "flat rect", "flat line", "raw textured poly",
    "modulated textured rect", "raw textured rect",
    "modulated quad drawn as a rect"
};
static const int DITHER_ELIGIBLE[R_N] = {1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 1};

static void dither_textures(const GpuRenderBackend *b) {
    static uint16_t page[64 * 64], clut[16];
    for (int i = 0; i < 64 * 64; i++)
        page[i] = (uint16_t)((i * 0x1357u) ^ (i >> 3));
    for (int i = 0; i < 16; i++)
        clut[i] = (uint16_t)(i ? (0x0421u * (uint16_t)i) | ((i & 1) << 15) : 0);
    b->vram_transfer_in(512, 0, 64, 64, page);
    b->vram_transfer_in(512, 256, 16, 1, clut);
}

static void dither_tquad(const GpuRenderBackend *b, int x, int y, int w, int h, uint32_t c, int raw) {
    b->draw_shaded_textured_triangle(x, y, 0, 0, c, x + w, y, 63, 0, c,
                                     x, y + h, 0, 63, c, 512, 256, 0x0008, raw);
    b->draw_shaded_textured_triangle(x + w, y, 63, 0, c, x + w, y + h, 63, 63, c,
                                     x, y + h, 0, 63, c, 512, 256, 0x0008, raw);
}

static void dither_scene(const GpuRenderBackend *b, int bit, int depth) {
    b->set_draw_area(0, 0, 319, 239);
    b->set_draw_offset(0, 0);
    if (b->wide_set_target) b->wide_set_target(0);
    b->set_mask_bits(0, 0);
    b->set_semi_transparency(0, 0);
    if (b->set_dither) b->set_dither(0);
    b->fill_rect(0, 0, 320, 240, 0x0000);
    if (b->wide_clear) b->wide_clear(0, 0, 240, 0x0000);
    if (b->set_dither) b->set_dither(bit);
    if (depth && b->set_depth_triangle)
        b->set_depth_triangle(1, 900.0f, 900.0f, 900.0f);
    b->draw_gouraud_triangle(-40, 0, 0x0000, 160, 0, 0x7fff, -40, 40, 0x0000);
    if (depth && b->set_depth_triangle)
        b->set_depth_triangle(1, 900.0f, 900.0f, 900.0f);
    b->draw_gouraud_triangle(160, 0, 0x7fff, 160, 40, 0x7fff, -40, 40, 0x0000);
    b->draw_gouraud_triangle(170, 0, 0x4210, 230, 0, 0x4210, 170, 40, 0x4210);
    b->draw_gouraud_triangle(230, 0, 0x4210, 230, 40, 0x4210, 170, 40, 0x4210);
    for (int i = 0; i < 40; i += 2)
        b->draw_shaded_line(240, i, 0x0421, 309, i, 0x5ef7);
    b->set_color_modulation(128, 128, 128, 0);
    dither_tquad(b, 0, 50, 70, 60, 0x6080a0, 0);
    dither_tquad(b, 80, 50, 70, 60, 0x808080, 0);
    b->draw_flat_triangle(160, 50, 220, 50, 160, 90, 0x2d6b);
    b->draw_flat_rect(230, 50, 60, 40, 0x4210);
    for (int i = 0; i < 30; i += 2)
        b->draw_line(0, 120 + i, 69, 120 + i, 0x5294);
    dither_tquad(b, 80, 120, 70, 60, 0x6080a0, 1);
    b->set_color_modulation(0x60, 0x80, 0xa0, 0);
    b->draw_textured_rect(160, 120, 64, 64, 0, 0, 512, 256, 0x0008);
    b->set_color_modulation(0x60, 0x80, 0xa0, 0);
    if (b->set_polygon_rect) b->set_polygon_rect(1);
    b->draw_textured_rect(0, 190, 64, 40, 0, 0, 512, 256, 0x0008);
    if (b->set_polygon_rect) b->set_polygon_rect(0);
    b->set_color_modulation(128, 128, 128, 1);
    b->draw_textured_rect(240, 120, 64, 64, 0, 0, 512, 256, 0x0008);
    b->set_color_modulation(128, 128, 128, 0);
    if (b->set_dither) b->set_dither(0);
}

#endif
