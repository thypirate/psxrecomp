/* A read or seek that moves the head pays its travel time (Beetle CalcSeekTime distance terms). */
#define main fifo_baseline_main
#include "test_cdrom_sector_fifo.c"
#undef main

static int seek_failures;
#define SEEK_CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); ++seek_failures; \
} } while (0)

/* Beetle: |distance| * 33868800 / (72 * 60 * 75), at least 20,000, plus 300 ms from 2,250 sectors. */
static int beetle_travel(int dist) {
    int64_t t = (int64_t)dist * 33868800 / 324000;
    if (t < 20000) t = 20000;
    if (dist >= 2250) t += 10160640;
    return (int)t;
}

static void setloc_lba(int lba) {
    int m, s, f;
    lba_to_msf(lba, 150, &m, &s, &f);
    param_fifo[0] = bin_to_bcd(m); param_fifo[1] = bin_to_bcd(s); param_fifo[2] = bin_to_bcd(f);
    param_count = 3;
    exec_command(0x02);
    SEEK_CHECK(irq_flag == CDIRQ_ACK && setloc_pending && s_setloc_lba == lba);
    param_count = 0;
    response_clear(); ack();
}

static void paused_at_100(uint8_t mode) {
    setup();
    stop_read_stream();
    mode_reg = mode;
    SEEK_CHECK(msf_to_lba(read_min, read_sec, read_sect) == 100);
}

int main(void) {
    const uint8_t reads[] = {0x06, 0x1B};
    const uint8_t modes[] = {0x80, 0x00, 0xC8};
    const int targets[] = {100, 101, 2349, 2350, 61841, 15};
    for (unsigned r = 0; r < sizeof reads; ++r)
    for (unsigned m = 0; m < sizeof modes; ++m)
    for (unsigned t = 0; t < sizeof targets / sizeof targets[0]; ++t) {
        const int start = (modes[m] & 0x80) ? CDROM_SINGLE_SPEED_SECTOR_CYCLES
                                             : CDROM_SINGLE_SPEED_SECTOR_CYCLES * 2;
        int dist = targets[t] - 100;
        if (dist < 0) dist = -dist;

        /* A Setloc'd read: one start period plus the travel from the paused cursor. */
        paused_at_100(modes[m]);
        setloc_lba(targets[t]);
        exec_command(reads[r]);
        SEEK_CHECK(reading && read_delay == start + beetle_travel(dist));
        SEEK_CHECK(msf_to_lba(read_min, read_sec, read_sect) == targets[t]);
        response_clear(); ack();

        /* SeekL/SeekP: the old completion time, or the travel time when longer. */
        for (uint8_t seek = 0x15; seek <= 0x16; ++seek) {
            paused_at_100(modes[m]);
            setloc_lba(targets[t]);
            const int old = setloc_seek_far ? CDROM_SINGLE_SPEED_SECTOR_CYCLES * 4 : 0x800;
            const int want = beetle_travel(dist) > old ? beetle_travel(dist) : old;
            exec_command(seek);
            SEEK_CHECK(pending.pending && pending.cmd == seek &&
                       pending.due_cyc - psx_cycle_count == (uint64_t)want);
            response_clear(); ack();
            /* The head is now at the target: a read there travels the minimum only. */
            psx_cycle_count = pending.due_cyc; process_pending(0); response_clear(); ack();
            setloc_lba(targets[t]);
            exec_command(reads[r]);
            SEEK_CHECK(read_delay == start + 20000);
            response_clear(); ack();
        }
    }

    /* A read without a Setloc resumes where it paused: no travel. */
    paused_at_100(0x80);
    exec_command(0x06);
    SEEK_CHECK(read_delay == CDROM_SINGLE_SPEED_SECTOR_CYCLES);
    response_clear(); ack();

    /* A faster emulated drive scales the travel of a data read like its sectors. */
    paused_at_100(0x80);
    g_disc_speed_divisor = 4;
    setloc_lba(61841);
    exec_command(0x06);
    SEEK_CHECK(read_delay == CDROM_SINGLE_SPEED_SECTOR_CYCLES / 4 + beetle_travel(61741) / 4);
    g_disc_speed_divisor = 1;

    if (seek_failures) return 1;
    puts("PASS: Setloc'd reads and seeks pay the head's travel time");
    return 0;
}
