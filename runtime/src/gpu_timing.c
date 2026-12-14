/* gpu_timing.c - GPU draw time and command FIFO occupancy (see gpu_timing.h). */

#include "gpu_timing.h"

#include <string.h>

/* psx-spx "Timings": CPU 33.8688 MHz; GPU video clock 53.693175 MHz (NTSC)
 * or 53.203425 MHz (PAL). cpu_cycles = gpu_clocks * CPU / GPU. */
#define CPU_HZ       33868800ull
#define GPU_HZ_NTSC  53693175ull
#define GPU_HZ_PAL   53203425ull

/* Setup costs per primitive, in GPU clocks. */
#define COST_COMMAND        2u   /* any command: decode and FIFO pull */
#define COST_TRI_FIRST     82u   /* a triangle, or the first half of a quad */
#define COST_TRI_SECOND    46u   /* the second half of a quad */
#define COST_SETUP_GT     450u   /* shaded and textured interpolant setup */
#define COST_SETUP_G      288u   /* shaded */
#define COST_SETUP_T      180u   /* textured */
#define COST_RECT          16u
#define COST_LINE          16u
#define COST_FILL          46u
#define COST_FILL_LINE      9u

static uint64_t gpu_hz(const GpuTiming *t) {
    return t->pal ? GPU_HZ_PAL : GPU_HZ_NTSC;
}

static uint64_t to_cpu_cycles(GpuTiming *t, uint32_t gpu_clocks) {
    const uint64_t total = (uint64_t)gpu_clocks * CPU_HZ + t->clock_rem;
    t->clock_rem = total % gpu_hz(t);
    return total / gpu_hz(t);
}

static void prune(GpuTiming *t, uint64_t now) {
    while (t->count && t->start[t->head] <= now) {
        t->head = (t->head + 1u) % GPU_TIMING_QUEUE;
        t->count--;
    }
}

void gpu_timing_reset(GpuTiming *t, uint64_t now) {
    const uint32_t pal = t->pal;
    memset(t, 0, sizeof *t);
    t->pal = pal;
    t->busy_until = now;
}

void gpu_timing_set_pal(GpuTiming *t, int pal) {
    const uint32_t p = pal ? 1u : 0u;
    if (p != t->pal) t->clock_rem = 0;
    t->pal = p;
}

void gpu_timing_abort(GpuTiming *t, uint64_t now) {
    t->head = 0;
    t->count = 0;
    if (t->busy_until > now) t->busy_until = now;
}

void gpu_timing_command(GpuTiming *t, uint64_t now, uint32_t words,
                        uint32_t gpu_clocks) {
    prune(t, now);
    const uint64_t start = t->busy_until > now ? t->busy_until : now;
    t->busy_until = start + to_cpu_cycles(t, gpu_clocks);
    t->commands++;
    t->gpu_clocks += gpu_clocks;
    if (start <= now || words == 0) return;      /* drawn straight from the FIFO head */
    if (words > 0xFFu) words = 0xFFu;
    if (t->count == GPU_TIMING_QUEUE) {
        /* More commands than the FIFO can hold (CPU writes that ignored
         * GPUSTAT): fold into the newest entry, which starts last. */
        const uint32_t last = (t->head + t->count - 1u) % GPU_TIMING_QUEUE;
        const uint32_t sum = (uint32_t)t->words[last] + words;
        t->words[last] = (uint8_t)(sum > 0xFFu ? 0xFFu : sum);
        t->start[last] = start;
        return;
    }
    const uint32_t slot = (t->head + t->count) % GPU_TIMING_QUEUE;
    t->start[slot] = start;
    t->words[slot] = (uint8_t)words;
    t->count++;
}

uint32_t gpu_timing_fifo_words(GpuTiming *t, uint64_t now, uint32_t partial) {
    prune(t, now);
    uint32_t words = partial;
    for (uint32_t i = 0; i < t->count; ++i)
        words += t->words[(t->head + i) % GPU_TIMING_QUEUE];
    return words;
}

int gpu_timing_idle(GpuTiming *t, uint64_t now, uint32_t partial) {
    (void)partial;   /* a half-received command waits for words, not for the GPU */
    prune(t, now);
    return t->busy_until <= now && t->count == 0;
}

int gpu_timing_fifo_ready(GpuTiming *t, uint64_t now, uint32_t partial) {
    return gpu_timing_fifo_words(t, now, partial) < GPU_TIMING_FIFO_WORDS;
}

uint32_t gpu_timing_cycles_until_room(GpuTiming *t, uint64_t now, uint32_t partial) {
    const uint32_t words = gpu_timing_fifo_words(t, now, partial);
    if (words < GPU_TIMING_FIFO_WORDS) return 0;
    const uint32_t need = words - (GPU_TIMING_FIFO_WORDS - 1u);
    uint32_t freed = 0;
    for (uint32_t i = 0; i < t->count; ++i) {
        const uint32_t slot = (t->head + i) % GPU_TIMING_QUEUE;
        freed += t->words[slot];
        if (freed >= need) {
            const uint64_t d = t->start[slot] - now;   /* > 0 after prune */
            t->dma_waits++;
            t->dma_wait_cycles += d;
            return d > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)d;
        }
    }
    /* Only the half-received command fills the FIFO: it drains when the GPU
     * reaches it, after everything already accepted. */
    const uint64_t d = t->busy_until > now ? t->busy_until - now : 1u;
    return d > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)d;
}

/* ---- per-command cost ---------------------------------------------------- */

static int32_t sext11(uint32_t v) {
    return (int32_t)(v << 21) >> 21;
}

static void vertex(uint32_t word, const GpuTimingDrawState *s, double *x, double *y) {
    *x = (double)(sext11(word & 0xFFFFu) + s->offset_x);
    *y = (double)(sext11(word >> 16) + s->offset_y);
}

typedef struct { double x, y; } Pt;

/* Clip a convex polygon against one half-plane: keep points with
 * sign * (coordinate - limit) >= 0 on axis 0 (x) or 1 (y). */
static int clip_edge(const Pt *in, int n, Pt *out, int axis, double limit, double sign) {
    int m = 0;
    for (int i = 0; i < n; ++i) {
        const Pt a = in[i], b = in[(i + 1) % n];
        const double da = sign * ((axis ? a.y : a.x) - limit);
        const double db = sign * ((axis ? b.y : b.x) - limit);
        if (da >= 0) out[m++] = a;
        if ((da >= 0) != (db >= 0)) {
            const double f = da / (da - db);
            out[m].x = a.x + (b.x - a.x) * f;
            out[m].y = a.y + (b.y - a.y) * f;
            m++;
        }
    }
    return m;
}

/* Pixels a triangle covers inside the draw area (area of the clipped shape). */
static double triangle_pixels(const double *x, const double *y, const GpuTimingDrawState *s) {
    /* The GPU skips a primitive wider than 1023 or taller than 511. */
    for (int i = 0; i < 3; ++i) {
        const int j = (i + 1) % 3;
        const double dx = x[i] > x[j] ? x[i] - x[j] : x[j] - x[i];
        const double dy = y[i] > y[j] ? y[i] - y[j] : y[j] - y[i];
        if (dx >= 1024.0 || dy >= 512.0) return 0.0;
    }
    if (s->area_right < s->area_left || s->area_bottom < s->area_top) return 0.0;
    Pt a[8], b[8];
    for (int i = 0; i < 3; ++i) { a[i].x = x[i]; a[i].y = y[i]; }
    int n = 3;
    n = clip_edge(a, n, b, 0, (double)s->area_left, 1.0);
    n = clip_edge(b, n, a, 0, (double)s->area_right + 1.0, -1.0);
    n = clip_edge(a, n, b, 1, (double)s->area_top, 1.0);
    n = clip_edge(b, n, a, 1, (double)s->area_bottom + 1.0, -1.0);
    if (n < 3) return 0.0;
    double twice = 0.0;
    for (int i = 0; i < n; ++i) {
        const int j = (i + 1) % n;
        twice += a[i].x * a[j].y - a[j].x * a[i].y;
    }
    const double area = (twice < 0 ? -twice : twice) * 0.5;
    return s->skip_odd_lines ? area * 0.5 : area;
}

/* Clock cost of `pixels` pixels at `half_clocks` half-clocks each. */
static uint32_t pixel_clocks(double pixels, uint32_t half_clocks) {
    const double c = pixels * (double)half_clocks * 0.5 + 0.5;
    return c >= 4294967295.0 ? 0xFFFFFFFFu : (uint32_t)c;
}

static uint32_t polygon_cost(const uint32_t *w, uint32_t n, uint8_t op,
                             const GpuTimingDrawState *s) {
    const int quad = (op & 0x08) != 0, shaded = (op & 0x10) != 0;
    const int textured = (op & 0x04) != 0, semi = (op & 0x02) != 0;
    const int nv = quad ? 4 : 3;
    double x[4] = {0}, y[4] = {0};
    uint32_t idx = 1;
    for (int v = 0; v < nv; ++v) {
        if (v > 0 && shaded) idx++;          /* this vertex's colour */
        if (idx >= n) return COST_COMMAND;
        vertex(w[idx++], s, &x[v], &y[v]);
        if (textured) idx++;                 /* texcoord / CLUT / page */
    }
    const uint32_t setup = shaded && textured ? COST_SETUP_GT
                         : shaded ? COST_SETUP_G : textured ? COST_SETUP_T : 0u;
    const uint32_t half = (shaded || textured) ? 4u : (semi || s->check_mask) ? 3u : 2u;
    uint64_t cost = COST_TRI_FIRST + setup +
                    pixel_clocks(triangle_pixels(x, y, s), half);
    if (quad) {
        const double x2[3] = { x[1], x[2], x[3] }, y2[3] = { y[1], y[2], y[3] };
        cost += COST_TRI_SECOND + setup + pixel_clocks(triangle_pixels(x2, y2, s), half);
    }
    return cost > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)cost;
}

static int32_t clamp_span(int32_t lo, int32_t hi, int32_t a_lo, int32_t a_hi) {
    if (lo < a_lo) lo = a_lo;
    if (hi > a_hi) hi = a_hi;
    return hi >= lo ? hi - lo + 1 : 0;
}

static uint32_t rect_cost(const uint32_t *w, uint32_t n, uint8_t op,
                          const GpuTimingDrawState *s) {
    const int textured = (op & 0x04) != 0, semi = (op & 0x02) != 0;
    if (n < 2) return COST_COMMAND;
    const int32_t x = sext11(w[1] & 0xFFFFu) + s->offset_x;
    const int32_t y = sext11(w[1] >> 16) + s->offset_y;
    int32_t width, height;
    switch ((op >> 3) & 3u) {
        case 1: width = height = 1; break;
        case 2: width = height = 8; break;
        case 3: width = height = 16; break;
        default: {
            const uint32_t at = textured ? 3u : 2u;
            if (at >= n) return COST_COMMAND;
            width = (int32_t)(w[at] & 0x3FFu);
            height = (int32_t)((w[at] >> 16) & 0x1FFu);
            break;
        }
    }
    if (width == 0 || height == 0) return COST_RECT;
    const int32_t cols = clamp_span(x, x + width - 1, s->area_left, s->area_right);
    int32_t rows = clamp_span(y, y + height - 1, s->area_top, s->area_bottom);
    if (s->skip_odd_lines) rows = (rows + 1) / 2;
    const uint64_t per_line = (uint64_t)cols + ((semi || s->check_mask) ? (uint64_t)(cols + 1) / 2u : 0u);
    const uint64_t cost = COST_RECT + per_line * (uint64_t)rows;
    return cost > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)cost;
}

uint32_t gpu_timing_line_cost(int32_t x0, int32_t y0, int32_t x1, int32_t y1) {
    const int32_t dx = x1 > x0 ? x1 - x0 : x0 - x1;
    const int32_t dy = y1 > y0 ? y1 - y0 : y0 - y1;
    if (dx >= 1024 || dy >= 512) return COST_LINE;
    return COST_LINE + 2u * (uint32_t)(dx > dy ? dx : dy);
}

static uint32_t line_cost(const uint32_t *w, uint32_t n, uint8_t op,
                          const GpuTimingDrawState *s) {
    const uint32_t second = (op & 0x10) ? 3u : 2u;
    if (second >= n) return COST_COMMAND;
    const int32_t x0 = sext11(w[1] & 0xFFFFu) + s->offset_x;
    const int32_t y0 = sext11(w[1] >> 16) + s->offset_y;
    const int32_t x1 = sext11(w[second] & 0xFFFFu) + s->offset_x;
    const int32_t y1 = sext11(w[second] >> 16) + s->offset_y;
    return gpu_timing_line_cost(x0, y0, x1, y1);
}

uint32_t gpu_timing_command_cost(const uint32_t *w, uint32_t n,
                                 const GpuTimingDrawState *s) {
    if (!w || n == 0) return COST_COMMAND;
    const uint8_t op = (uint8_t)(w[0] >> 24);
    if (op == 0x02) {
        /* Rectangle fill: ignores the draw area and the interlace skip. */
        if (n < 3) return COST_COMMAND;
        const uint64_t width = ((w[2] & 0x3FFu) + 0xFu) & ~0xFu;
        const uint64_t height = (w[2] >> 16) & 0x1FFu;
        const uint64_t cost = COST_FILL + height * (width / 8u + COST_FILL_LINE);
        return cost > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)cost;
    }
    if (op >= 0x20 && op <= 0x3F) return polygon_cost(w, n, op, s);
    if (op >= 0x40 && op <= 0x5F) return line_cost(w, n, op, s);
    if (op >= 0x60 && op <= 0x7F) return rect_cost(w, n, op, s);
    if (op >= 0x80 && op <= 0x9F) {
        if (n < 4) return COST_COMMAND;
        const uint64_t width = ((w[3] - 1u) & 0x3FFu) + 1u;
        const uint64_t height = (((w[3] >> 16) - 1u) & 0x1FFu) + 1u;
        const uint64_t cost = 2u * width * height;
        return cost > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)cost;
    }
    return COST_COMMAND;
}
