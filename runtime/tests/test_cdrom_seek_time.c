/* A read or seek that moves the head pays its travel time, and a short move from a
 * paused drive the restart time too (Beetle CalcSeekTime). */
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

/* Beetle: a move below 2,250 sectors from DS_PAUSED, 1,237,952 cycles at 2x, twice that at 1x. */
static int beetle_paused_travel(int dist, uint8_t mode) {
    if (dist >= 2250) return beetle_travel(dist);
    return beetle_travel(dist) + ((mode & 0x80) ? 1237952 : 1237952 * 2);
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

static void finish_command(void) {
    psx_cycle_count = pending.due_cyc; process_pending(0); response_clear(); ack();
}

static void paused_at_100(uint8_t mode) {
    setup();
    mode_reg = mode;
    exec_command(0x09);
    response_clear(); ack();
    finish_command();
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

        /* A Setloc'd read: one start period plus the travel and restart from Pause. */
        paused_at_100(modes[m]);
        setloc_lba(targets[t]);
        exec_command(reads[r]);
        SEEK_CHECK(reading && read_delay == start + beetle_paused_travel(dist, modes[m]));
        SEEK_CHECK(msf_to_lba(read_min, read_sec, read_sect) == targets[t]);
        response_clear(); ack();

        /* SeekL/SeekP: the old completion time, or the travel time when longer. */
        for (uint8_t seek = 0x15; seek <= 0x16; ++seek) {
            paused_at_100(modes[m]);
            setloc_lba(targets[t]);
            const int old = setloc_seek_far ? CDROM_SINGLE_SPEED_SECTOR_CYCLES * 4 : 0x800;
            const int travel = beetle_paused_travel(dist, modes[m]);
            const int want = travel > old ? travel : old;
            exec_command(seek);
            SEEK_CHECK(pending.pending && pending.cmd == seek &&
                       pending.due_cyc - psx_cycle_count == (uint64_t)want);
            response_clear(); ack();
            /* The head is now at the target in standby: a read there travels the
             * minimum only and pays no restart. */
            finish_command();
            setloc_lba(targets[t]);
            exec_command(reads[r]);
            SEEK_CHECK(read_delay == start + 20000);
            response_clear(); ack();
        }
    }

    /* A read over a running read never paused: travel only. */
    setup();
    reading = 0;
    exec_command(0x06);
    response_clear(); ack();
    setloc_lba(200);
    exec_command(0x1B);
    SEEK_CHECK(read_delay == CDROM_SINGLE_SPEED_SECTOR_CYCLES + 20000);
    response_clear(); ack();

    /* Init leaves the drive paused; so does Pause after a completed seek. */
    setup();
    exec_command(0x0A);
    response_clear(); ack();
    finish_command();
    mode_reg = 0x80;
    setloc_lba(200);
    exec_command(0x1B);
    SEEK_CHECK(read_delay == CDROM_SINGLE_SPEED_SECTOR_CYCLES + 20000 + 1237952);
    response_clear(); ack();

    paused_at_100(0x80);
    setloc_lba(200);
    exec_command(0x15);
    response_clear(); ack();
    finish_command();
    SEEK_CHECK(!drive_paused);
    exec_command(0x09);
    response_clear(); ack();
    finish_command();
    setloc_lba(300);
    exec_command(0x06);
    SEEK_CHECK(read_delay == CDROM_SINGLE_SPEED_SECTOR_CYCLES + 20000 + 1237952);
    response_clear(); ack();

    /* A stopped drive is not a paused one, with or without a Pause after it. */
    paused_at_100(0x80);
    exec_command(0x08);
    response_clear(); ack();
    finish_command();
    SEEK_CHECK(!drive_paused);
    exec_command(0x09);
    SEEK_CHECK(!drive_paused);

    /* A savestate keeps the paused drive; a state from before the block takes it
     * from the idle drive, and a bad value is refused. */
    {
        const uint32_t size = cdrom_snapshot_bytes();
        uint8_t *wire = (uint8_t *)malloc(size);
        SEEK_CHECK(wire != NULL);
        if (!wire) return 1;
        for (int seeked = 0; seeked <= 1; ++seeked) {
            paused_at_100(0x80);
            if (seeked) {
                setloc_lba(200);
                exec_command(0x15);
                response_clear(); ack();
                finish_command();
            }
            cdrom_snapshot_write(wire);
            drive_paused = (uint8_t)seeked;
            SEEK_CHECK(cdrom_snapshot_read(wire, size) && drive_paused == !seeked);
        }
        for (int busy = 0; busy <= 1; ++busy) {
            if (busy) setup(); else paused_at_100(0x80);
            cdrom_snapshot_write(wire);
            drive_paused = (uint8_t)busy;
            SEEK_CHECK(cdrom_snapshot_read(wire, size - CDROM_SNAP_CDF8_BYTES) &&
                       drive_paused == !busy);
        }
        wire[size - 1] = 2;
        SEEK_CHECK(!cdrom_snapshot_validate(wire, size));
        free(wire);
    }

    /* A read without a Setloc resumes where it paused: no travel, no restart. */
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
    response_clear(); ack();
    paused_at_100(0x80);
    g_disc_speed_divisor = 4;
    setloc_lba(101);
    exec_command(0x06);
    SEEK_CHECK(read_delay == CDROM_SINGLE_SPEED_SECTOR_CYCLES / 4 + beetle_paused_travel(1, 0x80) / 4);
    g_disc_speed_divisor = 1;

    if (seek_failures) return 1;
    puts("PASS: Setloc'd reads and seeks pay the head's travel and restart time");
    return 0;
}
