/* input_schedule.h — anchor-relative, guest-frame-exact pad input from a file.
 *
 * Header-only so the SAME code compiles into psx-runtime (debug_server.c) and
 * psx-beetle (beetle_debug_server.c): an input-locked differential run needs
 * identical semantics on both sides, and neither TCP press (applied when the
 * command lands, i.e. host time) nor input_route (native only, absolute frames)
 * gives that.
 *
 *   PSX_INPUT_SCHEDULE=<file>   lines "<frame> <buttons> [<hold>]", '#' comments.
 *                               frame  = guest frames after the anchor frame
 *                               buttons= active-low pad word, hex (0xBFFF = Cross)
 *                               hold   = frames to hold (default 2)
 *
 * The anchor is the first PSX_CYC_WATCH hit (e.g. PSX_CYC_WATCH=0x800FB368 for a
 * game's EXE entry, so both backends count from the same guest event although
 * their boots take different times). The caller passes whether the watch has
 * hit yet; the frame on which it first reports a hit is relative frame 0.
 * input_schedule_next() must be called exactly once per guest frame, from the
 * pad-override hook. It returns the pad word to inject, or -1 to fall through
 * to the normal TCP/keyboard path. A file that cannot be read, or whose frames
 * stop ascending, is reported by input_schedule_error() (the debug server's
 * input_schedule_status "error"); the steps before a bad line stay loaded. */
#ifndef PSX_INPUT_SCHEDULE_H
#define PSX_INPUT_SCHEDULE_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#define INPUT_SCHEDULE_MAX 4096

typedef struct {
    uint32_t frame;
    uint32_t hold;
    uint16_t buttons;
} InputScheduleStep;

static InputScheduleStep s_isched[INPUT_SCHEDULE_MAX];
static int      s_isched_count  = -1;  /* -1 = not loaded yet, 0 = disabled */
static int      s_isched_next   = 0;   /* first step not yet finished */
static int64_t  s_isched_rel    = -1;  /* frames since anchor; -1 = before */
static uint32_t s_isched_applied = 0;  /* frames that injected input */
static char     s_isched_error[96] = "";  /* why loading stopped early; "" = no error */

static void input_schedule_load(void)
{
    s_isched_count = 0;
    const char *path = getenv("PSX_INPUT_SCHEDULE");
    if (!path || !*path) return;
    FILE *f = fopen(path, "r");
    if (!f) { snprintf(s_isched_error, sizeof s_isched_error, "cannot open the file"); return; }
    char line[256];
    uint32_t last = 0;
    while (fgets(line, sizeof line, f) && s_isched_count < INPUT_SCHEDULE_MAX) {
        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '#' || *p == '\n' || *p == '\r' || !*p) continue;
        char *e;
        unsigned long fr = strtoul(p, &e, 0);
        if (e == p) continue;
        unsigned long bt = strtoul(e, &p, 16);
        if (p == e) continue;
        unsigned long hd = strtoul(p, &e, 0);
        if (e == p || hd == 0) hd = 2;
        if (fr < last) {
            snprintf(s_isched_error, sizeof s_isched_error,
                     "frames must be ascending (%lu after %u); stopped after %d steps",
                     fr, last, s_isched_count);
            break;
        }
        last = (uint32_t)fr;
        s_isched[s_isched_count].frame = (uint32_t)fr;
        s_isched[s_isched_count].hold = (uint32_t)hd;
        s_isched[s_isched_count].buttons = (uint16_t)(bt & 0xFFFFu);
        s_isched_count++;
    }
    fclose(f);
}

static int input_schedule_next(int anchor_hit)
{
    if (s_isched_count < 0) input_schedule_load();
    if (s_isched_count == 0) return -1;
    if (s_isched_rel < 0) {
        if (!anchor_hit) return -1;
        s_isched_rel = 0;
    } else {
        s_isched_rel++;
    }
    const uint64_t rel = (uint64_t)s_isched_rel;
    while (s_isched_next < s_isched_count &&
           rel >= (uint64_t)s_isched[s_isched_next].frame + s_isched[s_isched_next].hold)
        s_isched_next++;
    if (s_isched_next < s_isched_count && rel >= s_isched[s_isched_next].frame) {
        s_isched_applied++;
        return s_isched[s_isched_next].buttons;
    }
    return -1;
}

/* For status replies: steps loaded, anchor-relative frame (-1 before the
 * anchor), frames that injected input. */
static void input_schedule_status(int *steps, long long *rel, unsigned *applied)
{
    if (s_isched_count < 0) input_schedule_load();
    *steps = s_isched_count;
    *rel = (long long)s_isched_rel;
    *applied = s_isched_applied;
}

/* For status replies: why the schedule file was refused or cut short ("" when
 * it loaded whole or PSX_INPUT_SCHEDULE is unset). Inline so a unit that only
 * reads the other status fields does not warn. */
static inline const char *input_schedule_error(void)
{
    if (s_isched_count < 0) input_schedule_load();
    return s_isched_error;
}

#endif /* PSX_INPUT_SCHEDULE_H */
