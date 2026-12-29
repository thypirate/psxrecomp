/* The XA interpolator follows the CD controller's: seven phases of a 25-tap
 * filter, the phase stepping 6 (37.8 kHz) or 3 (18.9 kHz) sevenths of an input
 * sample per 44.1 kHz output (Beetle PSX cdc.cpp, CDADPCMImpulse and
 * GetCDAudio). Its window and phase carry across sectors and save states. */
#include "../src/cdrom.c"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); exit(1); } } while (0)
uint32_t i_stat, g_debug_current_func_addr, g_debug_last_store_pc;
uint64_t s_frame_count, psx_cycle_count;
int dma_cdrom_transfer_active(void) { return 0; }
void psx_irq_raise(uint32_t bit, uint32_t detail) { (void)detail; i_stat |= bit; }
int iso_read_raw_sector(void* h, uint32_t lba, uint8_t* out, int size) {
    int m, s, f;
    (void)h;
    memset(out, 0, size);
    lba_to_msf((int)lba, 150, &m, &s, &f);
    out[12] = bin_to_bcd(m); out[13] = bin_to_bcd(s); out[14] = bin_to_bcd(f);
    out[15] = 2; out[16] = out[20] = 9; out[17] = out[21] = 7; out[18] = out[22] = 8;
    memset(out + 24, (unsigned char)lba, 2048);
    return 1;
}
int iso_read_sector(void* h, uint32_t lba, uint8_t* out, int size) {
    (void)h; memset(out, (unsigned char)lba, size); return 1;
}


static void setup(void) {
    psx_cycle_count = 1000000;
    cdrom_init("synthetic");
    xa_reset_decode();
}

static uint32_t rng = 12345u;
static int16_t noise(void) { rng = rng * 1103515245u + 12345u; return (int16_t)(rng >> 16); }

static int16_t in_a[XA_NATIVE_FRAMES * 4], in_b[XA_NATIVE_FRAMES * 2];
static int16_t out_a[XA_MAX_44100_FRAMES * 4], out_b[XA_MAX_44100_FRAMES * 4];

static int ceil_div(int a, int b) { return (a + b - 1) / b; }

/* Outputs per sector: as many as it takes to take every frame in. */
static void sector_counts(void) {
    static const struct { int rate, frames, step, max; } k[] = {
        { 37800, XA_NATIVE_FRAMES / 2, 6, 2352 },  /* stereo */
        { 37800, XA_NATIVE_FRAMES, 6, 4704 },      /* mono */
        { 18900, XA_NATIVE_FRAMES, 3, 9408 },      /* mono */
    };
    for (unsigned i = 0; i < sizeof k / sizeof k[0]; i++) {
        for (int n = 0; n < k[i].frames * 2; n++) in_a[n] = noise();
        for (int p = 0; p < 7; p++) {
            setup();
            xa_resamp_phase = p;
            const int got = xa_resample_to_44100(in_a, k[i].frames, k[i].rate, out_a, XA_MAX_44100_FRAMES);
            CHECK(got == ceil_div(7 * k[i].frames - p, k[i].step));
            CHECK(got <= k[i].max && got >= k[i].max - 6 / k[i].step);
        }
        setup();
        int total = 0;
        for (int s = 0; s < 7; s++)
            total += xa_resample_to_44100(in_a, k[i].frames, k[i].rate, out_a, XA_MAX_44100_FRAMES);
        CHECK(total == 7 * k[i].max);
        CHECK(k[i].max <= XA_MAX_44100_FRAMES);
    }
}

/* A steady level settles at the level times the phase's tap sum. */
static void steady_level(void) {
    setup();
    for (int n = 0; n < XA_NATIVE_FRAMES; n++) { in_a[n * 2] = 10000; in_a[n * 2 + 1] = -10000; }
    const int got = xa_resample_to_44100(in_a, XA_NATIVE_FRAMES / 2, 37800, out_a, XA_MAX_44100_FRAMES);
    int phase = 0;
    for (int o = 0; o < got; o++) {
        if (o >= 40) {
            int32_t sum = 0;
            for (int t = 0; t < XA_RESAMP_TAPS; t++) sum += xa_resamp_table[phase][t];
            CHECK(out_a[o * 2] == (int16_t)((10000 * sum) >> 15));
            CHECK(out_a[o * 2 + 1] == (int16_t)((-10000 * sum) >> 15));
        }
        phase = (phase + 6) % 7;
    }
    /* The first output comes from an empty window. */
    CHECK(out_a[0] == 0 && out_a[1] == 0);
}

/* Two sectors in two calls give the same samples as one long call. */
static void continuous_across_sectors(void) {
    const int frames = XA_NATIVE_FRAMES / 2;
    for (int n = 0; n < frames * 4; n++) in_a[n] = noise();
    setup();
    const int whole = xa_resample_to_44100(in_a, frames * 2, 37800, out_a, XA_MAX_44100_FRAMES * 2);
    setup();
    const int first = xa_resample_to_44100(in_a, frames, 37800, out_b, XA_MAX_44100_FRAMES);
    const int second = xa_resample_to_44100(in_a + frames * 2, frames, 37800, out_b + first * 2, XA_MAX_44100_FRAMES);
    CHECK(first + second == whole);
    CHECK(!memcmp(out_a, out_b, (size_t)whole * 4));
}

/* A stream change clears the window and the phase with the ADPCM history. */
static void reset_clears(void) {
    setup();
    for (int n = 0; n < 200; n++) in_a[n] = noise();
    (void)xa_resample_to_44100(in_a, 99, 37800, out_a, XA_MAX_44100_FRAMES);
    CHECK(xa_resamp_pos != 0 || xa_resamp_phase != 0);
    xa_reset_decode();
    CHECK(xa_resamp_pos == 0 && xa_resamp_phase == 0);
    for (int side = 0; side < 2; side++)
        for (int k = 0; k < XA_RESAMP_RING * 2; k++) CHECK(xa_resamp_ring[side][k] == 0);
}

/* A load restores the window: the next sector sounds as it did. States
 * written before CDF7 load with an empty window; a bad phase is refused. */
static void snapshot_keeps_window(void) {
    const int frames = XA_NATIVE_FRAMES / 2;
    for (int n = 0; n < frames * 2; n++) { in_a[n] = noise(); in_b[n] = noise(); }
    setup();
    (void)xa_resample_to_44100(in_a, frames - 3, 37800, out_a, XA_MAX_44100_FRAMES);
    const uint32_t size = cdrom_snapshot_bytes();
    uint8_t* wire = malloc(size);
    CHECK(wire);
    cdrom_snapshot_write(wire);
    const int n1 = xa_resample_to_44100(in_b, frames, 37800, out_a, XA_MAX_44100_FRAMES);

    setup();
    CHECK(cdrom_snapshot_read(wire, size));
    const int n2 = xa_resample_to_44100(in_b, frames, 37800, out_b, XA_MAX_44100_FRAMES);
    CHECK(n1 == n2 && !memcmp(out_a, out_b, (size_t)n1 * 4));

    /* CDF6 state: the same bytes without the CDF7 block. */
    PstW w;
    pst_w_init(&w, wire, size);
    CHECK(cdrom_snap_emit(&w, 4) && w.written == size - CDROM_SNAP_CDF8_BYTES - CDROM_SNAP_CDF7_BYTES);
    xa_resamp_phase = 3; xa_resamp_ring[0][5] = 77;
    CHECK(cdrom_snapshot_validate(wire, size - CDROM_SNAP_CDF8_BYTES - CDROM_SNAP_CDF7_BYTES));
    CHECK(cdrom_snapshot_read(wire, size - CDROM_SNAP_CDF8_BYTES - CDROM_SNAP_CDF7_BYTES));
    CHECK(xa_resamp_phase == 0 && xa_resamp_pos == 0 && xa_resamp_ring[0][5] == 0);

    /* Phase 7 does not exist. */
    cdrom_snapshot_write(wire);
    const uint32_t phase_at = size - CDROM_SNAP_CDF8_BYTES - CDROM_SNAP_CDF7_BYTES + 8u;
    wire[phase_at] = 7; wire[phase_at + 1] = wire[phase_at + 2] = wire[phase_at + 3] = 0;
    CHECK(!cdrom_snapshot_validate(wire, size));
    free(wire);
}

int main(void) {
    sector_counts();
    steady_level();
    continuous_across_sectors();
    reset_clears();
    snapshot_keeps_window();
    printf("cdrom_xa_resample_test: OK\n");
    return 0;
}

void spu_cd_audio_reset(void) {}
void spu_cd_audio_push(const int16_t* stereo, int frames) { (void)stereo; (void)frames; }
void* iso_open(const char* p) { (void)p; return (void*)1; }
void iso_close(void* h) { (void)h; }
int iso_has_subq_replacements(void* h) { (void)h; return 0; }
int iso_read_subq(void* h, uint32_t lba, uint8_t* b, int n, int* v) { (void)h; (void)lba; (void)b; (void)n; *v = 0; return 0; }
int iso_read_cdda_sector(void* h, uint32_t lba, uint8_t* b, int n) { (void)h; (void)lba; memset(b, 0, n); return 0; }
uint32_t iso_cdda_track_start_lba(void* h, int track) { (void)h; (void)track; return 0; }
uint32_t iso_cdda_track_pregap_lba(void* h, int track) { (void)h; (void)track; return 0; }
int iso_cdda_track_count(void* h) { (void)h; return 1; }
uint32_t iso_cdda_sector_count(void* h) { (void)h; return 1000; }
int iso_cdda_track_is_audio(void* h, int track) { (void)h; (void)track; return 0; }
uint32_t iso_sector_count(void* h) { (void)h; return 1000; }
int iso_track_count(void* h) { (void)h; return 1; }
int iso_track_is_audio(void* h, int track) { (void)h; (void)track; return 0; }
void event_ring_record_aux(uint16_t k, uint8_t d, uint32_t a) { (void)k; (void)d; (void)a; }
void event_ring_record(uint16_t k, uint8_t d) { (void)k; (void)d; }
void savestate_set_disc_scope(int n) { (void)n; }
int psx_netplay_cd_bisect_active(void) { return 0; }
uint32_t psx_netplay_sim_tick(void) { return 0; }
uint32_t interrupts_get_cycles_since_vblank(void) { return 0; }
int psx_netplay_is_resimulating(void) { return 0; }
void audio_trace_event(uint16_t k, uint32_t a, uint32_t b) { (void)k; (void)a; (void)b; }
