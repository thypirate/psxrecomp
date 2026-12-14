/* GPU draw-time / FIFO timeline (gpu_timing.c) and the linked-list walker's
 * FIFO wait (dma_gpu_ll.c room_wait). */
#include "dma_gpu_ll.h"
#include "gpu_timing.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { \
    if (!(expr)) { \
        fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #expr); \
        return 1; \
    } \
} while (0)

static GpuTimingDrawState full_area(void) {
    GpuTimingDrawState s;
    memset(&s, 0, sizeof s);
    s.area_right = 1023;
    s.area_bottom = 511;
    return s;
}

static uint32_t xy(int32_t x, int32_t y) {
    return ((uint32_t)(y & 0x7FF) << 16) | (uint32_t)(x & 0x7FF);
}

/* ---- walker fixture ---- */
static uint32_t ram[64];
static uint32_t emitted[16];
static uint32_t emitted_count;
static uint32_t completed;
static uint32_t waits_left;      /* room_wait answers `wait_cycles` this many times */
static uint32_t wait_cycles;
static uint32_t room_calls;

static uint32_t resolve(void *o, uint32_t a) { (void)o; return a & 0xFCu; }
static uint32_t read_word(void *o, uint32_t a) { (void)o; return ram[(a & 0xFCu) >> 2]; }
static int begin_node(void *o, uint32_t a, uint32_t n) { (void)o; (void)a; (void)n; return 1; }
static void emit_word(void *o, uint32_t a, uint32_t w) { (void)o; (void)a; emitted[emitted_count++] = w; }
static void complete(void *o, int l) { (void)o; (void)l; completed++; }
static uint32_t room_wait(void *o, uint32_t elapsed) {
    (void)o; (void)elapsed;
    room_calls++;
    if (emitted_count == 1 && waits_left) { waits_left--; return wait_cycles; }
    return 0;
}
static const DMAGPULinkedListOps ops = {
    resolve, read_word, NULL, begin_node, emit_word, complete, room_wait
};

int main(void) {
    GpuTiming t;
    memset(&t, 0, sizeof t);
    gpu_timing_reset(&t, 1000);

    /* Rectangle fill: 46 + rows * (width/8 + 9) GPU clocks. */
    {
        const GpuTimingDrawState s = full_area();
        const uint32_t fill[3] = { 0x02000000u, 0, (240u << 16) | 384u };
        CHECK(gpu_timing_command_cost(fill, 3, &s) == 13726u);
        const uint32_t odd[3] = { 0x02000000u, 0, (1u << 16) | 1u };   /* width rounds up to 16 */
        CHECK(gpu_timing_command_cost(odd, 3, &s) == 46u + 1u * (16u / 8u + 9u));
    }

    /* Flat triangle: 82 setup + one clock per pixel (area 5000). */
    {
        const GpuTimingDrawState s = full_area();
        const uint32_t tri[4] = { 0x20000000u, xy(0, 0), xy(100, 0), xy(0, 100) };
        CHECK(gpu_timing_command_cost(tri, 4, &s) == 5082u);
        /* The same triangle half outside the draw area costs half the pixels. */
        GpuTimingDrawState c = s;
        c.area_right = 49;
        const uint32_t clipped = gpu_timing_command_cost(tri, 4, &c);
        CHECK(clipped > 82u + 3600u && clipped < 82u + 3800u);   /* 3750 px */
        /* Wider than 1023: the GPU skips it, only the setup is paid. */
        const uint32_t huge[4] = { 0x20000000u, xy(-600, 0), xy(600, 0), xy(0, 10) };
        CHECK(gpu_timing_command_cost(huge, 4, &s) == 82u);
    }

    /* Shaded textured quad 64x64: two triangles, two clocks per pixel. */
    {
        const GpuTimingDrawState s = full_area();
        uint32_t q[12];
        memset(q, 0, sizeof q);
        q[0] = 0x3C000000u;
        q[1] = xy(0, 0);  q[4] = xy(64, 0);  q[7] = xy(0, 64);  q[10] = xy(64, 64);
        CHECK(gpu_timing_command_cost(q, 12, &s) == 9220u);
    }

    /* Clock conversion: 13726 GPU clocks are 8658 CPU cycles (NTSC). */
    gpu_timing_command(&t, 1000, 3, 13726u);
    CHECK(t.busy_until == 1000u + 8658u);
    /* Drawn straight away (GPU was idle): no FIFO words held. */
    CHECK(gpu_timing_fifo_words(&t, 1000, 0) == 0u);
    CHECK(!gpu_timing_idle(&t, 1000, 0));
    CHECK(gpu_timing_idle(&t, 1000u + 8658u, 0));

    /* Commands that arrive while it draws wait in the FIFO. */
    gpu_timing_command(&t, 1010, 3, 13726u);           /* starts at 9658 */
    gpu_timing_command(&t, 1020, 3, 13726u);           /* starts after it */
    gpu_timing_command(&t, 1030, 3, 13726u);
    gpu_timing_command(&t, 1040, 3, 13726u);
    gpu_timing_command(&t, 1050, 3, 13726u);           /* 5 queued x 3 = 15 words */
    CHECK(gpu_timing_fifo_words(&t, 1050, 0) == 15u);
    CHECK(gpu_timing_fifo_ready(&t, 1050, 0));
    CHECK(gpu_timing_cycles_until_room(&t, 1050, 0) == 0u);
    /* One more word (a half-received command) fills it: wait for the first
     * queued command to start at 9658. */
    CHECK(!gpu_timing_fifo_ready(&t, 1060, 1));
    CHECK(gpu_timing_cycles_until_room(&t, 1060, 1) == 9658u - 1060u);
    CHECK(gpu_timing_fifo_words(&t, 9658, 1) == 13u);

    /* GP1(01h) drops the FIFO and the drawing command. */
    gpu_timing_abort(&t, 2000);
    CHECK(gpu_timing_idle(&t, 2000, 0));
    CHECK(gpu_timing_fifo_words(&t, 2000, 0) == 0u);

    /* PAL video clock is slower: more CPU cycles per GPU clock. */
    gpu_timing_reset(&t, 0);
    gpu_timing_set_pal(&t, 1);
    gpu_timing_command(&t, 0, 3, 13726u);
    CHECK(t.busy_until == 8737u);

    /* Walker: a payload word waits for FIFO room, and the wait is an event. */
    {
        DMAGPULinkedList w;
        memset(ram, 0, sizeof ram);
        ram[0x40 / 4] = 0x03FFFFFFu;     /* 3 payload words, end of list */
        ram[0x44 / 4] = 0x11u;
        ram[0x48 / 4] = 0x22u;
        ram[0x4C / 4] = 0x33u;
        emitted_count = completed = room_calls = 0;
        waits_left = 1;
        wait_cycles = 100;
        dma_gpu_ll_start(&w, 0x40, 16);
        dma_gpu_ll_advance(&w, 2, &ops, NULL);          /* header, then word 0 */
        CHECK(emitted_count == 1u);
        dma_gpu_ll_advance(&w, 1, &ops, NULL);          /* word 1: FIFO full */
        CHECK(emitted_count == 1u);
        CHECK(w.waiting_gpu == 1u);
        CHECK(dma_gpu_ll_cycles_to_event(&w) == 100u);
        dma_gpu_ll_advance(&w, 99, &ops, NULL);
        CHECK(emitted_count == 1u);
        dma_gpu_ll_advance(&w, 1, &ops, NULL);          /* room again */
        CHECK(emitted_count == 2u);
        CHECK(w.waiting_gpu == 0u);
        dma_gpu_ll_advance(&w, 1, &ops, NULL);
        CHECK(emitted_count == 3u);
        CHECK(completed == 1u);
        CHECK(emitted[0] == 0x11u && emitted[1] == 0x22u && emitted[2] == 0x33u);
    }

    printf("gpu_timing_test: OK\n");
    return 0;
}
