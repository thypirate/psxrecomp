#ifndef PSXRECOMP_MOVIE_FIT_H
#define PSXRECOMP_MOVIE_FIT_H

#include <math.h>

enum { MOVIE_FIT_ORIGINAL = 0, MOVIE_FIT_FILL = 1, MOVIE_FIT_COVER = 2 };
/* The share of the picture's height COVER must keep: it may lose up to 10%. If
 * touching the sides would keep less, it falls back to FILL. */
#define MOVIE_FIT_COVER_MIN_KEEP 0.9

/* Enlarge the 4:3 rect of a letterboxed movie (window coordinates, y up) about
 * its picture, up to the display-aspect box bx,by,bw,bh. FILL touches the first
 * edge it can. COVER also touches the sides when that costs at most 10% of the
 * picture's height; a movie that would lose more keeps FILL's bars. */
static inline void movie_fit_calc(int mode, int top, int bottom, int canvas_h,
                                  int bx, int by, int bw, int bh,
                                  int *x, int *y, int *w, int *h) {
    const int rows = bottom - top, canvas = canvas_h;
    if ((mode != MOVIE_FIT_FILL && mode != MOVIE_FIT_COVER) ||
        *w <= 0 || *h <= 0 || rows <= 0 || top < 0 || rows > canvas)
        return;
    /* Clearly wider than 4:3 only: 1.5:1 or more. */
    const double aspect = (4.0 * canvas) / (3.0 * rows);
    if (aspect < 1.5) return;
    double scale = (double)bw / *w;
    const double fit_h = (double)bh * canvas / ((double)*h * rows);
    if (mode == MOVIE_FIT_COVER) {
        if (fit_h < MOVIE_FIT_COVER_MIN_KEEP * scale) scale = fit_h;
    } else if (fit_h < scale) {
        scale = fit_h;
    }
    if (scale <= 1.0) return;
    const double nw = *w * scale, nh = *h * scale;
    const double centre = 1.0 - (double)(top + bottom) / (2.0 * canvas);
    *x = (int)floor(bx + (bw - nw) / 2.0 + 0.5);
    *y = (int)floor(by + bh / 2.0 - nh * centre + 0.5);
    *w = (int)(nw + 0.5);
    *h = (int)(nh + 0.5);
}

#endif /* PSXRECOMP_MOVIE_FIT_H */
