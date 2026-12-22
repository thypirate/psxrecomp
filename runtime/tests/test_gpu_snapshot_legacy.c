#ifdef NDEBUG
#undef NDEBUG
#endif

/* Savestate GPU section formats (gpu.c, "Wire formats" above gpu_snap_emit_regs).
 *
 * psxrecomp c0c18ad61 appended the draw-time timeline (gpu_timing.h) to the
 * GPU section. Every state saved before it has the shorter legacy section.
 * Checks, on the real gpu.c codec:
 *  - the current section round-trips registers and a busy timeline exactly;
 *  - a legacy section (the current one without its timeline) loads: the
 *    registers come back and the timeline is idle, byte for byte the one a
 *    power-on GPU has (NTSC); on a PAL display mode it runs on the PAL clock;
 *  - any other length, and a current section whose queue is out of range, is
 *    refused with a reason naming got and want, and changes nothing;
 *  - new saves keep the current length. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/gpu.c"

#include "gpu_exec_stubs.inc"

static uint8_t snap[4096], other[4096], fresh[4096];

static void set_registers(uint32_t pal) {
    gpu_reset_state(0);
    texpage_x = 7; texpage_y = 1; semi_transparency = 2; dither_enabled = 1;
    draw_area_left = 0x10; draw_area_top = 0x20;
    draw_area_right = 0x13F; draw_area_bottom = 0xEF;
    draw_offset_x = 160; draw_offset_y = -120;
    hres1 = 1; vres = 0; video_mode = pal; display_disabled = 0;
    display_area_x = 0; display_area_y = 256;
    gpuread_latch = 0x00ABCDEFu; gpuread_data_last = 0x11223344u;
    gp0_cmd_buf[3] = 0xCAFEF00Du;
    s_d24_rows[5] = 1; s_d24_rows[300] = 1;
}

static void set_busy_timeline(uint32_t pal) {
    memset(&s_gpu_timing, 0, sizeof s_gpu_timing);
    s_gpu_timing.busy_until = 0x123456789ull;
    s_gpu_timing.head = 30;
    s_gpu_timing.count = 3;
    s_gpu_timing.start[30] = 0x123450000ull; s_gpu_timing.words[30] = 4;
    s_gpu_timing.start[31] = 0x123451000ull; s_gpu_timing.words[31] = 7;
    s_gpu_timing.start[0]  = 0x123452000ull; s_gpu_timing.words[0]  = 12;
    s_gpu_timing.clock_rem = 41;
    s_gpu_timing.pal = pal;
}

/* Scramble registers and timeline so a restore has to bring them back. */
static void scramble(void) {
    draw_area_left = 0x3FF; draw_offset_x = -1; video_mode = 0;
    gpuread_latch = 0; gpuread_data_last = 0; gp0_cmd_buf[3] = 0;
    s_d24_rows[5] = 0;
    set_busy_timeline(0);
    s_gpu_timing.busy_until = 0xFFFFFFFFFFull;
}

static void emit(uint8_t *out) {
    assert(gpu_snapshot_bytes() <= sizeof snap);
    gpu_snapshot_write(out);
}

static void check_refused(uint32_t len, const char *want_text) {
    char why[192];
    const uint32_t n = gpu_snapshot_bytes();
    emit(other);
    assert(!gpu_snapshot_validate_ex(snap, len, why, sizeof why));
    if (want_text && !strstr(why, want_text)) {
        fprintf(stderr, "length %u: reason '%s' lacks '%s'\n", (unsigned)len, why, want_text);
        assert(0);
    }
    assert(!gpu_snapshot_read(snap, len));
    emit(fresh);
    assert(!memcmp(other, fresh, n));   /* nothing changed */
}

int main(void) {
    const uint32_t n = gpu_snapshot_bytes();
    const uint32_t legacy = gpu_snapshot_legacy_bytes();
    char why[192], text[64];
    gpu_init();

    /* The lengths the savestate library pins: 772 now, 360 before c0c18ad61;
     * the timeline is 2+2+3*32+2+1 words. */
    assert(n == 772u && legacy == 360u);
    assert(n - legacy == 4u * (2u + 2u + 3u * GPU_TIMING_QUEUE + 2u + 1u));

    /* Current format: registers and a busy timeline round-trip exactly. */
    set_registers(0);
    set_busy_timeline(0);
    emit(snap);
    scramble();
    assert(gpu_snapshot_validate_ex(snap, n, why, sizeof why) && !why[0]);
    assert(gpu_snapshot_read(snap, n));
    emit(other);
    assert(!memcmp(snap, other, n));
    assert(s_gpu_timing.busy_until == 0x123456789ull && s_gpu_timing.count == 3);

    /* Legacy format: the first 360 bytes of the same state. */
    scramble();
    assert(gpu_snapshot_validate_ex(snap, legacy, why, sizeof why) && !why[0]);
    assert(gpu_snapshot_read(snap, legacy));
    emit(other);
    assert(!memcmp(snap, other, legacy));          /* registers restored */
    assert(gpu_snapshot_bytes() == n);             /* saves stay current */
    assert(s_gpu_timing.busy_until == 0 && s_gpu_timing.head == 0 &&
           s_gpu_timing.count == 0 && s_gpu_timing.clock_rem == 0 &&
           s_gpu_timing.pal == 0);
    assert(gpu_timing_idle(&s_gpu_timing, 0, 0));
    assert(gpu_timing_fifo_ready(&s_gpu_timing, 0, 0));
    assert(gpu_timing_cycles_until_room(&s_gpu_timing, 0, 0) == 0);
    /* Byte for byte the timeline of a power-on GPU (static zero state). */
    {
        static const uint8_t zero[772];
        assert(!memcmp(other + legacy, zero + legacy, n - legacy));
    }

    /* A legacy PAL state: idle, on the PAL clock its display mode selects. */
    set_registers(1);
    set_busy_timeline(1);
    emit(snap);
    scramble();
    assert(gpu_snapshot_read(snap, legacy));
    assert(video_mode == 1 && s_gpu_timing.pal == 1 && s_gpu_timing.count == 0 &&
           s_gpu_timing.busy_until == 0 && s_gpu_timing.clock_rem == 0);
    emit(other);
    assert(!memcmp(snap, other, legacy));

    /* Unknown lengths: refused with got and want, nothing changed. Includes
     * the older section sizes from the history (276/288/292/356), which a
     * state version >= BOOT_STATE_VERSION_MIN_READ never carries. */
    set_registers(0);
    set_busy_timeline(0);
    emit(snap);
    {
        const uint32_t bad[] = { 0u, 4u, 276u, 288u, 292u, 356u, legacy - 1u, legacy + 1u,
                                 legacy + 4u, n - 4u, n - 1u, n + 1u, n + 412u };
        for (size_t k = 0; k < sizeof bad / sizeof bad[0]; ++k) {
            snprintf(text, sizeof text, "length %u (want %u, or %u",
                     (unsigned)bad[k], (unsigned)n, (unsigned)legacy);
            check_refused(bad[k], text);
        }
    }

    /* A current-length section whose queue indices are out of range is
     * refused before any register is written (it used to be half applied). */
    {
        uint8_t *head = snap + legacy + 8u;
        const uint8_t saved_head[4] = { head[0], head[1], head[2], head[3] };
        head[0] = GPU_TIMING_QUEUE; head[1] = head[2] = head[3] = 0;
        check_refused(n, "draw-time queue head 32");
        memcpy(head, saved_head, 4);
        assert(gpu_snapshot_validate_ex(snap, n, why, sizeof why));
    }

    puts("PASS: GPU snapshot current 772 B round trip, legacy 360 B loads idle, "
         "other lengths refused with reason");
    return 0;
}
