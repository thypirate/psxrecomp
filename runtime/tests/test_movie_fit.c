/* movie_fit_calc: original leaves the rect alone, fill uses the first edge,
 * and cover touches the sides only when that costs at most 10% of the height. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "movie_fit.h"

#include <stdio.h>

static int failures;
static void check(int ok, const char* what) {
    if (!ok) { fprintf(stderr, "FAIL %s\n", what); failures++; }
}

typedef struct {
    int bx, by, bw, bh, top, bottom;
    int start[4], fill[4], cover[4];
} Case;

static const Case cases[] = {
    {0, 0, 2560, 1440, 0, 240,
     {320, 0, 1920, 1440}, {320, 0, 1920, 1440}, {320, 0, 1920, 1440}},
    {0, 0, 2560, 1440, 24, 216,
     {320, 0, 1920, 1440}, {80, -180, 2400, 1800}, {0, -240, 2560, 1920}},
    {0, 0, 2560, 1440, 40, 200,
     {320, 0, 1920, 1440}, {0, -240, 2560, 1920}, {0, -240, 2560, 1920}},
    {0, 0, 2560, 1440, 20, 212,
     {320, 0, 1920, 1440}, {80, -210, 2400, 1800}, {0, -272, 2560, 1920}},
    {0, 0, 2560, 1392, 24, 216,
     {352, 0, 1856, 1392}, {120, -174, 2320, 1740}, {0, -264, 2560, 1920}},
    {43, 0, 2475, 1392, 24, 216,
     {352, 0, 1856, 1392}, {121, -174, 2320, 1740}, {43, -232, 2475, 1856}},
    {0, 0, 3440, 1440, 24, 216,
     {760, 0, 1920, 1440}, {520, -180, 2400, 1800}, {520, -180, 2400, 1800}},
    {0, 0, 3440, 1440, 40, 200,
     {760, 0, 1920, 1440}, {280, -360, 2880, 2160}, {280, -360, 2880, 2160}},
    {0, 0, 1920, 1440, 24, 216,
     {0, 0, 1920, 1440}, {0, 0, 1920, 1440}, {0, 0, 1920, 1440}},
};

static void run_case(int index, int mode, const int expected[4]) {
    const Case *c = &cases[index];
    int x = c->start[0], y = c->start[1], w = c->start[2], h = c->start[3];
    char what[256];
    movie_fit_calc(mode, c->top, c->bottom, 240, c->bx, c->by, c->bw, c->bh,
                   &x, &y, &w, &h);
    const int ok = x == expected[0] && y == expected[1] && w == expected[2] && h == expected[3];
    if (!ok) {
        snprintf(what, sizeof what,
                 "case %d mode %d: got %d,%d,%d,%d; expected %d,%d,%d,%d",
                 index, mode, x, y, w, h,
                 expected[0], expected[1], expected[2], expected[3]);
        check(0, what);
    }
}

int main(void) {
    for (int i = 0; i < (int)(sizeof cases / sizeof cases[0]); i++) {
        run_case(i, MOVIE_FIT_ORIGINAL, cases[i].start);
        run_case(i, MOVIE_FIT_FILL, cases[i].fill);
        run_case(i, MOVIE_FIT_COVER, cases[i].cover);
    }
    if (failures) { fprintf(stderr, "%d failure(s)\n", failures); return 1; }
    puts("PASS movie fit: original, fill and cover");
    return 0;
}
