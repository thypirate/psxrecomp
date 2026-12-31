/* The SIO transfer hook: guest code that waits for a pad with a loop of counted
 * rounds must get its answer while [timing] guest_cycle_scale is on.
 * Synthetic bus traffic over the real sio.c; no BIOS or disc data. */
#include "sio.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uint32_t sio_snapshot_bytes(void);
void sio_snapshot_write(uint8_t *p);
int sio_snapshot_read(const uint8_t *p, uint32_t len);

uint32_t i_stat = 0;
uint32_t i_mask = 0;
uint32_t g_debug_current_func_addr = 0;
uint32_t g_debug_last_store_pc = 0;
int psx_get_in_exception(void) { return 0; }
uint8_t psx_read_byte(uint32_t addr) { (void)addr; return 0; }
uint32_t psx_read_word(uint32_t addr) { (void)addr; return 0; }

/* sio.c gates card-transfer deferral on `psx_get_cycle_count() < deadline`, so
 * a constant clock would defer forever. Advance monotonically. */
uint64_t psx_get_cycle_count(void) {
    static uint64_t t;
    return t += 64;
}
uint32_t memory_get_sr(void) { return 0; }
void debug_server_poll(void) {}
void debug_server_log_sio_write(uint32_t a, uint32_t v, uint8_t w) {
    (void)a; (void)v; (void)w;
}
void starvation_ring_record(uint8_t k, uint8_t tx, uint8_t rx, uint16_t c,
                            uint16_t st, uint8_t d, uint8_t ss, uint16_t ms,
                            uint8_t mc, uint16_t sec, uint8_t di, uint32_t f) {
    (void)k; (void)tx; (void)rx; (void)c; (void)st; (void)d; (void)ss;
    (void)ms; (void)mc; (void)sec; (void)di; (void)f;
}
void card_read_summary_record(uint8_t s, uint8_t c, uint16_t sec, uint8_t e,
                              uint8_t chk, uint8_t d0, uint8_t d1, uint32_t f) {
    (void)s; (void)c; (void)sec; (void)e; (void)chk; (void)d0; (void)d1; (void)f;
}
void card_data_writes_arm(uint8_t v, uint16_t s, uint8_t i, uint8_t sl) {
    (void)v; (void)s; (void)i; (void)sl;
}
void event_ring_record_aux(uint16_t k, uint8_t d, uint32_t a) {
    (void)k; (void)d; (void)a;
}
void psx_irq_raise(uint32_t bit, uint32_t detail) {
    (void)detail; i_stat |= 1u << bit;
}
int memcard_is_present(int card) { (void)card; return 0; }
int memcard_read_sector(int card, int sector, uint8_t *buf) {
    (void)card; (void)sector; memset(buf, 0, 128); return -1;
}
int memcard_write_sector(int card, int sector, const uint8_t *buf) {
    (void)card; (void)sector; (void)buf; return -1;
}
void memcard_flush(int card) { (void)card; }
int memcard_last_flush_result(int card) { (void)card; return 1; }
int g_psx_render_pass_active = 0;

#define DATA 0x1F801040u
#define STAT 0x1F801044u
#define CTRL 0x1F80104Au
#define SELECT_PAD 0x1003u   /* TX on, select, answer IRQ on */
#define ACK 0x10u
#define ROUNDS 82            /* what OpenBIOS counts */
#define ROUND_COST 8u        /* guest cycles of one round at real speed */
static unsigned failures, checks;
static void expect(const char *what, int expected, int got) {
    ++checks;
    if (expected != got) {
        fprintf(stderr, "%s: expected %d, got %d\n", what, expected, got);
        ++failures;
    }
}

static int under_way = -1, calls;
static void hook(int on) { under_way = on; ++calls; }

/* CPU time at 1/8 cost, unless a transfer is under way (what main.cpp installs). */
static unsigned scale = 8, carried;
static void cpu(unsigned cycles) {
    const unsigned n = under_way == 1 ? 1u : scale;
    carried += cycles;
    sio_advance(carried / n);
    carried %= n;
}
static int answered(void) {
    i_stat = 0;
    sio_write(DATA, 0x01);
    int guard = 100000;
    while (!(sio_read(STAT) & 2u) && --guard) cpu(ROUND_COST);
    (void)sio_read(DATA);
    for (int i = 0; i < ROUNDS; i++) {
        if (i_stat & (1u << 7)) return 1;
        cpu(ROUND_COST);
    }
    return 0;
}
static void start(void) {
    sio_set_multitap(0);
    sio_init();
    sio_connect_pad(0);
    sio_set_pad_analog(0, SIO_PAD_DIGITAL, 0x80, 0x80, 0x80, 0x80);
    sio_write(CTRL, SELECT_PAD);
    under_way = -1;
    carried = 0;
}

int main(void) {
    sio_set_transfer_hook(NULL);
    scale = 1; start(); expect("real speed, no hook", 1, answered());
    scale = 8; start(); expect("8 times, no hook: too early", 0, answered());

    sio_init();
    calls = 0;
    sio_set_transfer_hook(hook);
    expect("told once at registration", 1, calls);
    expect("idle", 0, under_way);
    start(); expect("8 times, with the hook", 1, answered());
    expect("over after the answer", 0, under_way);

    start(); sio_write(DATA, 0x01);
    expect("under way after a byte", 1, under_way);
    uint32_t size = sio_snapshot_bytes();
    uint8_t *state = malloc(size);
    if (!state) return 1;
    sio_snapshot_write(state);
    sio_write(CTRL, 0);
    expect("over after deselect", 0, under_way);
    expect("snapshot loads", 1, sio_snapshot_read(state, size));
    expect("under way again after a load", 1, under_way);
    free(state);
    sio_init();
    expect("over after a reset", 0, under_way);

    start(); sio_write(CTRL, 0x0003u); sio_write(DATA, 0x01);
    expect("under way without the answer IRQ", 1, under_way);
    sio_advance(5000);
    expect("over without the answer IRQ", 0, under_way);

    start(); sio_set_pad_connected(0, 0); sio_write(DATA, 0x01); sio_advance(5000);
    expect("over without a pad", 0, under_way);

    printf("sio_transfer_hook_test: %u checks, %u failures\n", checks, failures);
    return failures != 0;
}
