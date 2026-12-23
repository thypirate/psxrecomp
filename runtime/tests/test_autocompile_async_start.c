/*
 * The overlay compiler is started by the watcher thread, not by the caller of
 * autocompile_request() (the emulation thread).
 *
 * CreateProcessA and the environment/job setup around it held the emulation
 * thread for up to ~0.5 s each time new guest code asked for a compile
 * (Syphon Filter 2, 2026-12-22). request() now only queues the run. This test
 * checks the contract that has to survive the move:
 *
 *   a normal run        request() returns 1, the child starts on its own, its
 *                       output arrives, the run ends and is accounted once;
 *   a start that fails  (working directory missing, so CreateProcessA fails)
 *                       is no run: runs stays 0, each failure is counted with
 *                       its retry gate, the accepted request is kept (busy)
 *                       and started again by poll_main, and dropped after
 *                       three failed starts;
 *   a quit at once      autocompile_shutdown() right after request(), while the
 *                       watcher may still be creating the child: no child is
 *                       left running and the quit does not wait for it.
 *
 * Build/run: ctest -R autocompile_async_start_test (Windows only)
 */
#include "autocompile.h"
#include "overlay_loader.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/* autocompile.c calls into the overlay loader when a run ends or publishes a
 * unit. Nothing is published here; the symbols only have to resolve.
 * Signatures must match overlay_loader.h exactly. */
struct OverlayPreparedImage { unsigned id; };
OverlayPreparedImage *overlay_loader_prepare_published(const char *dll_path) {
    (void)dll_path; return NULL;
}
int  overlay_loader_commit_published(OverlayPreparedImage *image) { (void)image; return 0; }
void overlay_loader_discard_prepared(OverlayPreparedImage *image) { (void)image; }
static int s_rescans_seen;
void overlay_loader_rescan(void) { s_rescans_seen++; }

static int failures;
#define CHECK(cond, msg) do {                                                 \
    if (!(cond)) { fprintf(stderr, "FAIL: %s\n", (msg)); failures++; }        \
} while (0)

static char s_json[16 * 1024];
static const char *status(void) {
    if (autocompile_status_json(s_json, (int)sizeof s_json) <= 0) s_json[0] = '\0';
    return s_json;
}
static long field(const char *name) {
    char key[96];
    snprintf(key, sizeof key, "\"%s\":", name);
    const char *at = strstr(status(), key);
    return at ? strtol(at + strlen(key), NULL, 10) : -1;
}
static int status_has(const char *needle) { return strstr(status(), needle) != NULL; }

/* Poll as the emulation thread does, until the provider is idle (or time out). */
static int poll_until_idle(int max_ms) {
    for (int t = 0; t < max_ms; t += 20) {
        autocompile_poll_main();
        if (!autocompile_busy()) return 1;
        Sleep(20);
    }
    return 0;
}

int main(void) {
    char cwd[MAX_PATH], missing[MAX_PATH + 64];
    GetCurrentDirectoryA(sizeof cwd, cwd);

    /* --- a normal run ------------------------------------------------------ */
    autocompile_configure("echo async-start-marker", cwd);
    {
        LARGE_INTEGER f, a, b;
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&a);
        const int started = autocompile_request();
        QueryPerformanceCounter(&b);
        printf("normal: request() took %.3f ms\n",
               (double)(b.QuadPart - a.QuadPart) * 1000.0 / (double)f.QuadPart);
        CHECK(started == 1, "normal: request() accepts the run");
    }
    CHECK(autocompile_busy(), "normal: the provider is busy once the run is queued");
    CHECK(autocompile_request() == 0, "normal: a second request is refused while one runs");
    CHECK(poll_until_idle(30000), "normal: the run ends and is accounted");
    CHECK(status_has("async-start-marker"), "normal: the child's output arrives through the pipe");
    CHECK(field("last_exit") == 0, "normal: the child exits 0");
    CHECK(field("runs") == 1, "normal: one run");
    CHECK(field("child_live") == 0, "normal: no child is left");
    CHECK(s_rescans_seen == 1, "normal: one cache rescan at the end of the run");
    const long fails_after_normal = field("fails");   /* no result line: counted as failed */

    /* --- a start that fails ------------------------------------------------ */
    snprintf(missing, sizeof missing, "%s\\no-such-dir.%lu", cwd,
             (unsigned long)GetCurrentProcessId());
    autocompile_configure("echo never", missing);
    /* The previous run failed (no result line), so the retry gate may be shut
     * for a second: ask until it opens. */
    int started = 0;
    for (int i = 0; i < 400 && !started; i++) {
        started = autocompile_request();
        if (!started) Sleep(25);
    }
    CHECK(started == 1, "fail: request() accepts the run (the start happens later)");
    {
        /* The first failed start: accounted, kept, still busy. */
        int seen = 0;
        for (int t = 0; t < 10000 && !seen; t += 20) {
            autocompile_poll_main();
            seen = field("fails") == fails_after_normal + 1;
            if (!seen) Sleep(20);
        }
        CHECK(seen, "fail: the failed start is counted as a failure");
        CHECK(field("runs") == 1, "fail: a child that never started is no run");
        CHECK(field("consecutive_fails") >= 1, "fail: the retry gate is armed");
        CHECK(autocompile_busy(), "fail: the accepted request is kept for another start");
        CHECK(s_rescans_seen == 1, "fail: no cache rescan without a child");
    }
    /* Retries after 1 s and 2 s (doubling gate); the third failure drops it. */
    CHECK(poll_until_idle(20000), "fail: the kept request is dropped after repeated failed starts");
    CHECK(field("fails") == fails_after_normal + 3, "fail: three failed starts in all");
    CHECK(field("runs") == 1, "fail: still no extra run");
    CHECK(field("child_live") == 0, "fail: no child exists");

    /* --- a quit at once ---------------------------------------------------- */
    autocompile_configure("ping -n 30 127.0.0.1", cwd);
    started = 0;
    for (int i = 0; i < 800 && !started; i++) {
        started = autocompile_request();
        if (!started) Sleep(25);
    }
    CHECK(started == 1, "quit: the slow run is accepted");
    {
        const DWORD t0 = GetTickCount();
        autocompile_shutdown();
        const DWORD took = GetTickCount() - t0;
        printf("quit: shutdown right after request() took %lu ms\n", (unsigned long)took);
        CHECK(took < 10000, "quit: the quit kills the child instead of waiting 30 s for it");
    }
    CHECK(status_has("\"state\":\"idle\""), "quit: idle after the quit");
    CHECK(field("child_live") == 0, "quit: no child is left running");
    CHECK(!autocompile_busy(), "quit: nothing is kept after the quit");
    const long runs_after_quit = field("runs");
    printf("quit: the child %s started before the quit\n",
           runs_after_quit == 2 ? "had" : "had not");
    CHECK(runs_after_quit == 1 || runs_after_quit == 2,
          "quit: the run counts only if its child had started");

    if (failures) {
        fprintf(stderr, "FAILED (%d)\n", failures);
        return 1;
    }
    printf("test_autocompile_async_start: all checks passed\n");
    return 0;
}
