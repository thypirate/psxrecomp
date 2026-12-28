#ifndef PSX_PRESENT_SYNC_H
#define PSX_PRESENT_SYNC_H

/* Swap synchronization prevents tearing; the wall-clock pacer limits guest
 * speed. They need not have the same rate. A faster panel can synchronize
 * stock frames without becoming the guest's clock. A slower/unknown panel
 * cannot block every guest frame without slowing emulation.
 *
 * blocked covers interpolation's own scheduler, netplay, driver recovery,
 * and hosts whose swap blocking is unreliable. Mode 2 is the existing VRR
 * frame-generation mode, which uses immediate swaps. */
static inline int psx_present_sync_interval(int requested, int blocked,
                                           double guest_hz, double host_hz) {
    if (blocked || (requested != 1 && requested != -1))
        return 0;
    if (!(guest_hz > 0.0) || !(host_hz > 0.0))
        return 0;
    /* Same 2% tolerance as the frontend's host/guest cadence match. */
    return host_hz >= guest_hz * 0.98 ? requested : 0;
}

/* A synchronized swap blocks until the panel's next refresh. On the guest
 * thread that wait adds to the guest's own work, so a frame that needs most of
 * the refresh period misses the refresh and waits for the next one, even on a
 * panel that matches the guest's cadence. Keep synchronized swaps on the
 * present worker whenever the panel can show every guest frame (the same 2%
 * tolerance as psx_present_sync_interval); the wall-clock pacer keeps the
 * guest's clock. */
static inline int psx_present_async_for_sync(int interval, double guest_hz,
                                            double host_hz) {
    return interval != 0 && guest_hz > 0.0 && host_hz >= guest_hz * 0.98;
}

/* Whether to try starting the render and present workers on this vblank.
 * The configured pipeline gets one attempt, on the first vblank. The
 * synchronized-swap policy above depends on the panel refresh and the swap
 * interval, which can change after that vblank (a refresh reading corrected,
 * the window moved to another display, VSync switched on in the overlay), so
 * it gets its own single attempt on the first vblank where it applies. */
static inline int psx_render_workers_should_start(int active, int configured,
                                                  int configured_tried, int sync,
                                                  int sync_tried) {
    if (active)
        return 0;
    if (configured && !configured_tried)
        return 1;
    return sync && !sync_tried;
}

/* Guest time against wall time, one tick per presented guest vblank. The
 * guest advances one vblank per present, so when presenting is slower than
 * the guest's period (a GPU that cannot draw every frame in time), the game
 * and its sound run slower than real time and the audio output runs dry.
 * The clock reports how many whole periods the guest is behind, so the
 * presentation can drop optional work until it catches up.
 *
 * No credit is banked: a guest paced slightly faster than its period (a 60 Hz
 * panel and a 59.94 Hz guest) never builds up a lead that would hide a later
 * slowdown. Debt beyond max_periods (a pause, a menu, a fast-forward that
 * skipped the ticks) is forgiven and the clock starts over. */
typedef struct PsxLateClock {
    unsigned long long next; /* when the next vblank is due; 0 = not started */
} PsxLateClock;

static inline unsigned psx_late_clock_tick(PsxLateClock *c, unsigned long long now,
                                           unsigned long long period,
                                           unsigned max_periods) {
    if (!period)
        return 0;
    if (c->next == 0 || now >= c->next + period * max_periods) {
        c->next = now + period;
        return 0;
    }
    const unsigned long long due = c->next;
    c->next = due + period;
    if (c->next > now + period)
        c->next = now + period;
    return now > due ? (unsigned)((now - due) / period) : 0u;
}

/* Before a tick, when a wall-clock pacer times the guest: due is the pacer's
 * deadline for this vblank. The pacer can forgive debt on its own (a bounded
 * fast load divides its period, and so its 12-period limit). It then waits for
 * its new deadlines, so debt left only in the late clock is never repaid and
 * every later vblank would count as late. The clock is therefore never further
 * behind than the pacer; a clock that is ahead stays as it is. */
static inline void psx_late_clock_follow_pacer(PsxLateClock *c, unsigned long long due) {
    if (c->next != 0 && c->next < due)
        c->next = due;
}

#endif
