/* input_schedule.h — anchor-relative, guest-frame-exact pad input from a file.
 *
 * Header-only so the SAME code compiles into psx-runtime (debug_server.c) and
 * psx-beetle (beetle_debug_server.c): an input-locked differential run needs
 * identical semantics on both sides, and neither TCP press (applied when the
 * command lands, i.e. host time) nor input_route (native only, absolute frames)
 * gives that.
 *
 *   PSX_INPUT_SCHEDULE=<file>   lines "<frame> <buttons> [<hold> [<lx> <ly> <rx> <ry>]]".
 *                               frame  = guest frames after the anchor frame
 *                               buttons= active-low pad word, hex (0xBFFF = Cross)
 *                               hold   = frames to hold (default 2)
 *                               axes   = four bytes (decimal or 0x hex; 128 is center)
 *                               '#' starts a comment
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
#include <string.h>

#define INPUT_SCHEDULE_MAX 4096

typedef struct {
    uint32_t frame;
    uint32_t hold;
    uint16_t buttons;
    uint8_t axes[4];
    int has_axes;
} InputScheduleStep;

static InputScheduleStep s_isched[INPUT_SCHEDULE_MAX];
static int      s_isched_count  = -1;  /* -1 = not loaded yet, 0 = disabled */
static int      s_isched_next   = 0;   /* first step not yet finished */
static int64_t  s_isched_rel    = -1;  /* frames since anchor; -1 = before */
static uint32_t s_isched_applied = 0;  /* frames that injected input */
static uint32_t s_isched_analog_applied = 0;
static const InputScheduleStep *s_isched_active;
static char     s_isched_error[96] = "";  /* why loading stopped early; "" = no error */

static int input_schedule_parse_axes(char *p, uint8_t axes[4])
{
    p += strspn(p, " \t\r\n");
    if (*p == '#' || !*p) return 0;
    for (int i = 0; i < 4; ++i) {
        char *end;
        const int base = p[0] == '0' && (p[1] == 'x' || p[1] == 'X') ? 16 : 10;
        const unsigned long byte = strtoul(p, &end, base);
        if (end == p || byte > 255 || *p == '-') return -1;
        axes[i] = (uint8_t)byte;
        p = end + strspn(end, " \t\r\n");
        if (i < 3 && p == end) return -1;
    }
    return *p == '#' || !*p ? 1 : -1;
}

static void input_schedule_read(FILE *f)
{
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
        const int explicit_hold = e != p && hd != 0;
        if (e == p || hd == 0) hd = 2;
        if (fr < last) {
            snprintf(s_isched_error, sizeof s_isched_error,
                     "frames must be ascending (%lu after %u); stopped after %d steps",
                     fr, last, s_isched_count);
            break;
        }
        InputScheduleStep *step = &s_isched[s_isched_count];
        const int axes = input_schedule_parse_axes(e, step->axes);
        if (axes < 0 || (axes > 0 && !explicit_hold)) {
            snprintf(s_isched_error, sizeof s_isched_error,
                     "expected hold and four analog bytes at frame %lu", fr);
            break;
        }
#ifdef INPUT_SCHEDULE_DIGITAL_ONLY
        if (axes > 0) {
            snprintf(s_isched_error, sizeof s_isched_error,
                     "analog schedules unsupported by this backend (frame %lu)", fr);
            break;
        }
#endif
        last = (uint32_t)fr;
        step->frame = (uint32_t)fr;
        step->hold = (uint32_t)hd;
        step->buttons = (uint16_t)(bt & 0xFFFFu);
        step->has_axes = axes > 0;
        s_isched_count++;
    }
}

static void input_schedule_load(void)
{
    s_isched_count = 0;
    const char *path = getenv("PSX_INPUT_SCHEDULE");
    if (!path || !*path) return;
    FILE *f = fopen(path, "r");
    if (!f) { snprintf(s_isched_error, sizeof s_isched_error, "cannot open the file"); return; }
    input_schedule_read(f);
    fclose(f);
}

static int input_schedule_next(int anchor_hit)
{
    s_isched_active = NULL;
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
        s_isched_active = &s_isched[s_isched_next];
        if (s_isched_active->has_axes) s_isched_analog_applied++;
        return s_isched_active->buttons;
    }
    return -1;
}

static inline int input_schedule_axes(uint8_t axes[4])
{
    if (!s_isched_active || !s_isched_active->has_axes) return 0;
    memcpy(axes, s_isched_active->axes, 4);
    return 1;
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
