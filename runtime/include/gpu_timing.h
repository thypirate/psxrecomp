#ifndef PSXRECOMP_GPU_TIMING_H
#define PSXRECOMP_GPU_TIMING_H

/* GPU draw time and command FIFO occupancy on the guest clock.
 *
 * The renderers draw every GP0 command as soon as its last word arrives. Real
 * hardware takes time to draw it, and while it draws, later words wait in a
 * 16-word command FIFO. That time is guest-visible: GPUSTAT bit 26 (ready for
 * a command word) and bit 28 (ready for a DMA block) read 0 while the GPU is
 * busy or its FIFO is full, and a linked-list DMA on channel 2 only moves a
 * word into the FIFO when it has room. While the DMA waits, the CPU runs.
 *
 * This module keeps that timeline. It never draws and never changes VRAM: the
 * caller still renders at once and reports each command here with its cost.
 * A command starts when its last word is in and the GPU has finished the ones
 * before it; its words leave the FIFO when it starts. All times are absolute
 * guest CPU cycles (psx_cycle_count). Costs are in GPU clocks and convert with
 * the video clock of the live standard (psx-spx "Timings": CPU 33.8688 MHz,
 * GPU 53.693175 MHz NTSC, 53.203425 MHz PAL).
 *
 * The per-command costs (gpu_timing_command_cost) model the GPU's documented
 * fill rates: flat pixels at one per GPU clock, shaded or textured pixels at
 * one per two clocks, semi-transparent or mask-tested flat pixels at two per
 * three clocks, rectangle fills at eight pixels per clock plus a per-line
 * overhead, VRAM copies at two clocks per pixel, and a setup cost per
 * primitive. Texture-cache misses and CLUT reloads are not modelled.
 */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GPU_TIMING_FIFO_WORDS 16u
#define GPU_TIMING_QUEUE      32u

typedef struct {
    uint64_t busy_until;                  /* guest cycle the GPU finishes all accepted commands */
    uint64_t start[GPU_TIMING_QUEUE];     /* queued commands, FIFO order: start cycle */
    uint8_t  words[GPU_TIMING_QUEUE];     /* ...and the FIFO words each holds until it starts */
    uint32_t head;
    uint32_t count;
    uint64_t clock_rem;                   /* GPU-clock conversion remainder (numerator units) */
    uint32_t pal;                         /* 1 = PAL video clock */
    uint64_t commands;                    /* diagnostics */
    uint64_t gpu_clocks;
    uint64_t dma_waits;
    uint64_t dma_wait_cycles;
} GpuTiming;

/* What a cost needs beyond the command words. */
typedef struct {
    int32_t  area_left, area_top, area_right, area_bottom;   /* GP0(E3/E4), inclusive */
    int32_t  offset_x, offset_y;                             /* GP0(E5) */
    uint32_t check_mask;                                     /* GP0(E6) bit 1 */
    uint32_t skip_odd_lines;  /* 480-line interlace with drawing to the display area off */
} GpuTimingDrawState;

void     gpu_timing_reset(GpuTiming *t, uint64_t now);
void     gpu_timing_set_pal(GpuTiming *t, int pal);

/* GP1(00h)/GP1(01h): the GPU drops its FIFO and the command it is drawing. */
void     gpu_timing_abort(GpuTiming *t, uint64_t now);

/* A complete command of `words` FIFO words, its last word received at `now`. */
void     gpu_timing_command(GpuTiming *t, uint64_t now, uint32_t words,
                            uint32_t gpu_clocks);

/* Words in the FIFO at `now`: queued commands not yet started plus `partial`,
 * the words of a command still being received. */
uint32_t gpu_timing_fifo_words(GpuTiming *t, uint64_t now, uint32_t partial);

/* GPUSTAT bit 26: no command drawing or waiting, nothing half received. */
int      gpu_timing_idle(GpuTiming *t, uint64_t now, uint32_t partial);

/* GPUSTAT bit 28 (and bit 25 in DMA direction 2): the FIFO has room. */
int      gpu_timing_fifo_ready(GpuTiming *t, uint64_t now, uint32_t partial);

/* Cycles from `now` until the FIFO has room for one more word; 0 = now. */
uint32_t gpu_timing_cycles_until_room(GpuTiming *t, uint64_t now, uint32_t partial);

/* Cost in GPU clocks of one complete GP0 command (`n` words). Polyline
 * vertices after the first segment are charged by gpu_timing_line_cost. */
uint32_t gpu_timing_command_cost(const uint32_t *words, uint32_t n,
                                 const GpuTimingDrawState *s);
uint32_t gpu_timing_line_cost(int32_t x0, int32_t y0, int32_t x1, int32_t y1);

#ifdef __cplusplus
}
#endif

#endif
