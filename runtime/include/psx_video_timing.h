#ifndef PSXRECOMP_PSX_VIDEO_TIMING_H
#define PSXRECOMP_PSX_VIDEO_TIMING_H

/* Frame timing follows the GPU's live video standard.
 *
 * On hardware the scanline count per frame (NTSC 263 / PAL 314) and so the
 * VBlank rate come from GP1(08h) bit 3, whatever the console or disc region.
 * The GPU reports every change of that bit here (GP1(08h), GP1(00h) reset,
 * power-on, snapshot restore); VBlank scheduling (interrupts.c), the Timer 1
 * HBlank clock (timers.c) and host frame pacing (main.cpp) all read it.
 *
 * The frame period is live: the frame in progress ends once its elapsed
 * cycles reach the CURRENT standard's period, the way a scanline counter
 * running against the new line total would end the field. From the next
 * frame on the period is exactly the new standard's. No extra state is
 * needed across savestates: the GPU snapshot carries the mode bit.
 *
 * The periods are the hardware's: a field is lines x GPU clocks per line
 * (NTSC 263 x 3413, PAL 314 x 3406) of the video clock (NTSC 53.693182 MHz,
 * PAL 53.203425 MHz), counted in 33.8688 MHz CPU cycles and rounded:
 * NTSC 59.817 Hz, PAL 49.747 Hz (psx-spx "GPU Video Timing"; Beetle PSX
 * gpu.cpp gives the same frame within one cycle). The round 60/50 Hz
 * periods these replace (564480/677376) put a guest timer that runs at an
 * exact multiple of 60 Hz in a fixed phase against VBlank for good: a
 * timer IRQ that landed just before VBlank on one frame did on every frame.
 * Syphon Filter's 2-per-frame Timer 2 IRQ did that with an analog pad from
 * power-on: VBlank rose while the Timer 2 exception was in libetc's
 * dispatcher, which acknowledged it before the BIOS IRQ chain ran again,
 * so the pad library's VBlank handler never saw a VBlank and the pad was
 * never read again. On hardware the two drift past each other. */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PSX_VBLANK_CYCLES_NTSC   566204u  /* 263 x 3413 GPU clocks: 59.817 Hz */
#define PSX_VBLANK_CYCLES_PAL    680823u  /* 314 x 3406 GPU clocks: 49.747 Hz */
#define PSX_CPU_CLOCK_HZ         33868800.0
#define PSX_LINES_PER_FRAME_NTSC 263u
#define PSX_LINES_PER_FRAME_PAL  314u
/* Timer 1 HBlank clock: one frame's cycles spread over its scanlines,
 * truncated (NTSC 566204 / 263 = 2152, PAL 680823 / 314 = 2168). */
#define PSX_HBLANK_CYCLES_NTSC   (PSX_VBLANK_CYCLES_NTSC / PSX_LINES_PER_FRAME_NTSC)
#define PSX_HBLANK_CYCLES_PAL    (PSX_VBLANK_CYCLES_PAL / PSX_LINES_PER_FRAME_PAL)

/* Live values for the current standard. Written only through
 * psx_video_timing_set_pal(); read on hot paths. */
extern uint32_t g_psx_vblank_cycles;
extern uint32_t g_psx_hblank_cycles;
extern uint32_t g_psx_lines_per_frame;

/* GP1(08h) display-mode word -> 1 when bit 3 selects PAL. */
static inline int psx_gp1_display_mode_is_pal(uint32_t word) {
    return (int)((word >> 3) & 1u);
}

/* Select the video standard. Returns 1 when it changed. */
int      psx_video_timing_set_pal(int pal);
int      psx_video_timing_is_pal(void);
/* Bumped on every change; host-side observers (pacing) compare it. */
uint32_t psx_video_timing_generation(void);

/* VBlank edge bookkeeping on the cycles elapsed since the last edge. */
static inline int psx_vblank_edge_due(uint32_t cycles_since_vblank) {
    return cycles_since_vblank >= g_psx_vblank_cycles;
}
static inline uint32_t psx_vblank_cycles_to_edge(uint32_t cycles_since_vblank) {
    return cycles_since_vblank >= g_psx_vblank_cycles
         ? 0u : g_psx_vblank_cycles - cycles_since_vblank;
}
/* Consume one due edge. Subtracts one period rather than resetting to 0 so
 * cycle overshoot carries into the next frame. */
static inline void psx_vblank_consume_edge(uint32_t *cycles_since_vblank) {
    *cycles_since_vblank -= g_psx_vblank_cycles;
}

#ifdef __cplusplus
}
#endif

#endif
