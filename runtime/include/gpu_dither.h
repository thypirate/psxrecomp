#ifndef PSX_GPU_DITHER_H
#define PSX_GPU_DITHER_H

/* The mode a primitive is dithered with: 0 = not at all. */
static inline int psx_dither_mode(int mode, int bit, int textured, int shaded,
                                   int raw, int rect, int polygon_rect) {
    if (!mode || !bit) return 0;
    if (textured)
        return !raw && (!rect || polygon_rect) ? mode : 0;
    return shaded ? mode : 0;
}

#endif
