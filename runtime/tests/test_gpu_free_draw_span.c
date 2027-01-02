#ifdef NDEBUG
#undef NDEBUG
#endif

/* gpu_timing_free_span_begin/end (gpu.c), the GPU half of
 * psx_mod_call_guest_uncharged_drawing. On the real gpu.c:
 *  - a GPU that is busy with a full FIFO reads idle inside the span, and the
 *    commands drawn there take no draw time (polyline segments included);
 *  - after the span every byte of the timeline is as it was, and so is the
 *    remainder of the draw-time scale;
 *  - control: the same commands outside a span do take draw time;
 *  - a PAL mode set inside the span stays. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/gpu.c"

#include "gpu_exec_stubs.inc"

#define READY_COMMAND (1u << 26)
#define READY_BLOCK   (1u << 28)

static void fill(void) {
    gpu_write_gp0(0x02000000u);      /* fill 320x240 at 0,0 */
    gpu_write_gp0(0u);
    gpu_write_gp0((240u << 16) | 320u);
}

static void fill_queue(void) { for (int i = 0; i < 8; ++i) fill(); }

int main(void) {
    gpu_init();
    psx_cycle_count = 5000u;
    psx_mod_set_gpu_time_scale(7u);
    fill_queue();
    assert(!(gpu_read_gpustat() & (READY_COMMAND | READY_BLOCK)));
    assert(s_gpu_time_scale_rem != 0u);

    const GpuTiming before = s_gpu_timing;
    const uint32_t rem = s_gpu_time_scale_rem;
    gpu_timing_free_span_begin();
    assert((gpu_read_gpustat() & (READY_COMMAND | READY_BLOCK)) ==
           (READY_COMMAND | READY_BLOCK));
    fill_queue();
    gpu_timing_charge_segment(0, 0, 100, 100);
    assert((gpu_read_gpustat() & (READY_COMMAND | READY_BLOCK)) ==
           (READY_COMMAND | READY_BLOCK));
    assert(gpu_dma_cycles_until_room(psx_cycle_count) == 0u);
    gpu_timing_free_span_begin();    /* a second begin must not lose the first */
    gpu_timing_free_span_end();
    assert(!memcmp(&before, &s_gpu_timing, sizeof before));
    assert(s_gpu_time_scale_rem == rem);
    assert(!(gpu_read_gpustat() & (READY_COMMAND | READY_BLOCK)));
    gpu_timing_free_span_end();      /* an end without a begin does nothing */
    assert(!memcmp(&before, &s_gpu_timing, sizeof before));

    /* Control: outside a span the same command costs time. */
    fill();
    assert(s_gpu_timing.busy_until > before.busy_until);

    gpu_timing_free_span_begin();
    gpu_write_gp1(0x08000008u);      /* display mode: PAL */
    gpu_timing_free_span_end();
    assert(s_gpu_timing.pal == 1u && s_gpu_timing.busy_until > before.busy_until);

    puts("PASS: GP0 commands in a free span take no draw time and leave the timeline");
    return 0;
}
