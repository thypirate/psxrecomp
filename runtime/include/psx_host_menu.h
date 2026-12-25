#ifndef PSX_HOST_MENU_H
#define PSX_HOST_MENU_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
int psx_host_menu_overlay_image(const uint32_t **pixels, int *w, int *h);

/* Where a w x h picture goes in a ww x wh window. The 4:3 panels fill the
 * window, as before. A title's 16:9 picture keeps its shape (returns 1: fill
 * the rest black), at whole pixels when that loses little of the window. */
static inline int psx_host_menu_fit(int w, int h, int ww, int wh, int *x, int *y, int *dw, int *dh) {
    *x = *y = 0; *dw = ww; *dh = wh;
    if (w <= 0 || h <= 0 || ww <= 0 || wh <= 0 || w * 9 != h * 16) return 0;
    if ((int64_t)ww * h > (int64_t)wh * w) *dw = (int)((int64_t)wh * w / h);
    else *dh = (int)((int64_t)ww * h / w);
    if (*dw / w >= 1 && (*dw / w) * w * 10 >= *dw * 9) {
        const int whole = *dw / w;
        *dw = whole * w; *dh = whole * h;
    }
    *x = (ww - *dw) / 2; *y = (wh - *dh) / 2;
    return 1;
}
#ifdef __cplusplus
}
#endif
#endif
