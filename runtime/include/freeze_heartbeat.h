/* freeze_heartbeat.h — observability infrastructure.
 *
 * Starts a background thread that snapshots runtime state to
 * `psx_freeze_heartbeat.json` every ~100 ms. Survives main-thread
 * freezes (Windows / SDL "Not Responding") because the writer thread
 * is independent of the main loop and the debug-server TCP path.
 *
 * Reader: any external process that reads the file. The file is
 * overwritten in place — no log growth, no CLAUDE.md §3 violation.
 *
 * Not a fix for anything. Pure observability so we can see what state
 * the runtime was in just before it stalled.
 */

#ifndef PSXRECOMP_FREEZE_HEARTBEAT_H
#define PSXRECOMP_FREEZE_HEARTBEAT_H

#ifdef __cplusplus
extern "C" {
#endif

/* Spawn the heartbeat thread. Idempotent — second call is a no-op.
 * `backend_label` is written into the heartbeat JSON as "backend"
 * (e.g. "psx-runtime" or "psx-beetle") so a reader can tell which
 * binary produced the file.
 * Reads PSX_DUMP_AT_FRAME=<n> here: one full dump at the first sample whose
 * frame count is n or more, outside the automatic dump budget.
 * Automatic wedge dumps wait for the first healthy detector window, or 30 s
 * of unpaused samples, so one-time host work in the first vblanks (a stall,
 * not a wedge) writes no dump; see BOOT_GRACE_TICKS in freeze_heartbeat.c. */
void freeze_heartbeat_start(const char *backend_label);

/* Suppress automatic wedge classification while the host intentionally parks
 * guest execution, such as save-state/rewind overlays or netplay admit waits.
 * Heartbeat JSON still updates; the detector window is reset while paused so
 * the first post-resume window is built only from live guest samples. */
void freeze_heartbeat_set_paused(int paused);

/* A savestate (or rewind) load has completed. Call on the main thread, once
 * per load. A load is one-time host work, like the boot: it disarms automatic
 * wedge dumps until the first healthy detector window built after it, or 30 s
 * of unpaused samples; see LOAD_GRACE_TICKS in freeze_heartbeat.c. */
void freeze_heartbeat_note_savestate_loaded(void);

/* A quit is starting (shutdown_runtime). Call on the main thread, once per
 * quit. Shutdown can wait for background work with no frames for more than the
 * 2 s wedge window: it disarms automatic wedge dumps until the first healthy
 * detector window built after it, or 30 s of unpaused samples; see
 * QUIT_GRACE_TICKS in freeze_heartbeat.c. */
void freeze_heartbeat_note_shutdown(void);

/* A second or later game session is starting in the same process. Call on the
 * main thread. It raises the session counter and ends any lobby pause; at the
 * next sample the watchdog starts a fresh boot grace and this session can have
 * its own quit grace. */
void freeze_heartbeat_note_session_start(void);

#ifdef __cplusplus
}
#endif

#endif /* PSXRECOMP_FREEZE_HEARTBEAT_H */
