#include "present_sync.h"
#include <stdio.h>

static int failures;
static void check(int requested, int blocked, double guest, double host,
                  int expected) {
    const int actual = psx_present_sync_interval(requested, blocked, guest, host);
    if (actual != expected) {
        fprintf(stderr, "sync(%d,%d,%.3f,%.3f): got %d expected %d\n",
                requested, blocked, guest, host, actual, expected);
        ++failures;
    }
}

static void check_async(int interval, double guest, double host, int expected) {
    const int actual = psx_present_async_for_sync(interval, guest, host);
    if (actual != expected) {
        fprintf(stderr, "async(%d,%.3f,%.3f): got %d expected %d\n",
                interval, guest, host, actual, expected);
        ++failures;
    }
}

static void check_workers(int active, int configured, int configured_tried, int sync,
                          int sync_tried, int expected) {
    const int actual = psx_render_workers_should_start(active, configured, configured_tried,
                                                       sync, sync_tried);
    if (actual != expected) {
        fprintf(stderr, "workers(%d,%d,%d,%d,%d): got %d expected %d\n", active, configured,
                configured_tried, sync, sync_tried, actual, expected);
        ++failures;
    }
}

int main(void) {
    const double panels[] = {60, 75, 120, 144, 165, 240};
    for (unsigned i = 0; i < sizeof panels / sizeof panels[0]; ++i) {
        check(1, 0, 59.94, panels[i], 1);
        check(1, 0, 50, panels[i], 1); /* PAL on a faster panel */
        check(-1, 0, 59.94, panels[i], -1); /* explicit adaptive */
        check(0, 0, 59.94, panels[i], 0); /* explicit VSync off */
        check(2, 0, 59.94, panels[i], 0); /* VRR frame generation */
        check(1, 1, 59.94, panels[i], 0); /* scheduler/netplay/recovery */
    }
    check(1, 0, 50, 50, 1);
    check(1, 0, 60, 59, 1);
    check(1, 0, 59.94, 50, 0); /* do not slow the guest to the panel */
    check(1, 0, 120, 60, 0);
    check(1, 0, 59.94, 0, 0); /* unknown display */
    check(1, 0, 0, 144, 0); /* uncapped guest */
    check_async(1, 59.94, 165, 1);
    check_async(-1, 59.94, 165, 1);
    check_async(0, 59.94, 165, 0);
    check_async(1, 59.94, 60, 1); /* matched panel: the swap wait leaves the guest thread */
    check_async(1, 59.94, 59, 1); /* within the 2% cadence tolerance */
    check_async(1, 50, 50, 1);    /* PAL on a 50 Hz panel */
    check_async(1, 59.94, 58, 0); /* slower panel: swaps are not synchronized */
    check_async(1, 59.94, 50, 0);
    check_async(1, 0, 165, 0);
    check_async(1, 59.94, 0, 0);
    check_workers(0, 0, 0, 0, 0, 0); /* nothing asks for workers */
    check_workers(0, 1, 0, 0, 0, 1); /* configured: first vblank starts them */
    check_workers(0, 1, 1, 0, 0, 0); /* configured start already tried */
    check_workers(0, 0, 1, 1, 0, 1); /* synchronized swaps seen after the first vblank */
    check_workers(0, 0, 1, 1, 1, 0); /* synchronized-swap start already tried */
    check_workers(1, 0, 1, 1, 0, 0); /* already running */
    check_workers(1, 1, 0, 1, 0, 0);
    check_workers(0, 1, 1, 1, 0, 1); /* configured start failed, synchronized swaps retry once */
    puts(failures ? "present sync FAILED" : "present sync and worker pacing passed (60 cases)");
    return failures ? 1 : 0;
}
