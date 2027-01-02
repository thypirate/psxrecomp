/* psx_mod_call_guest_uncharged_drawing (mod_plugins.h): a game's own drawing
 * function in zero guest time.
 *
 * The "guest function" here does what a drawing library does: it clears an
 * ordering table, sends a linked list, sends a block and waits for each on the
 * channel's busy bit. Checks:
 *   - all three end inside the call, in order, and no guest time passes;
 *   - the GPU's free span (gpu.c) covers exactly the callee;
 *   - control: the same function through psx_mod_call_guest_uncharged waits
 *     until its budget is gone and is charged, as its contract says;
 *   - the callee of an over-budget drawing call still completes, is charged,
 *     and its DMA is back on the live clock;
 *   - nothing runs while a GPU transfer is under way, while time is frozen or
 *     in a host-output scope.
 *
 * Production modules: see test_uncharged_drawing.py. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "cpu_state.h"
#include "dma.h"
#include "gpu.h"
#include "mod_plugins.h"
#include "psx_cycle_freeze.h"
#include "psx_cycles.h"

/* ---- clock neighbours (psx_cycles.c is real) ------------------------------ */
int g_ls_replay_active, g_ls_mode, g_precise_mode, g_psx_call_bail;
int g_boot_state_cpu_timing_restored;
uint32_t i_mask, i_stat;
uint64_t g_guest_store_count, g_mmio_access_count;
void sio_advance(uint32_t c) { (void)c; }
void cdrom_advance(uint32_t c) { (void)c; }
void timers_advance(uint32_t c) { (void)c; }
void interrupts_advance_cycles(uint32_t c) { (void)c; }
void interrupts_service_scheduled_events(void) {}
uint32_t interrupts_cycles_to_vblank(void) { return 500000u; }
uint32_t timers_cycles_to_irq(uint32_t m) { (void)m; return UINT32_MAX; }
uint32_t cdrom_cycles_to_irq(uint32_t m) { (void)m; return UINT32_MAX; }
uint32_t sio_cycles_to_irq(uint32_t m) { (void)m; return UINT32_MAX; }
uint32_t psx_spu_sample_event_cycles_to_next(void) { return UINT32_MAX; }
void psx_spu_sample_event_service(void) {}
int psx_get_in_exception(void) { return 0; }
void starvation_watchdog_check(void) {}
void starvation_ring_pc_sample(void) {}
int psx_netplay_active(void) { return 0; }
int psx_selfcheck_enabled(void) { return 0; }
void dirty_ram_ld_delay_discard(void) {}
void dirty_ram_irq_ambient_resync_after_restore(void) {}

/* ---- memory --------------------------------------------------------------- */
uint32_t g_psx_ram_size = 0x00200000u, g_psx_ram_mask = 0x001FFFFFu;
static uint8_t ram[0x00200000u];
uint8_t *memory_get_ram_ptr(void) { return ram; }
uint32_t psx_read_word(uint32_t a) {
    uint32_t v; memcpy(&v, ram + (a & 0x1FFFFCu), 4); return v;
}
void psx_write_word(uint32_t a, uint32_t v) { memcpy(ram + (a & 0x1FFFFCu), &v, 4); }
uint32_t psx_mod_gpu_dma_resolve_address(uint32_t a) { return a; }
int psx_mod_gpu_dma_memory_contains(uint32_t a, uint32_t n) { (void)a; (void)n; return 0; }
const uint8_t *psx_mod_gpu_dma_read_view(uint32_t a, uint32_t n) { (void)a; (void)n; return NULL; }

/* ---- GPU ------------------------------------------------------------------ */
static uint32_t s_gp0[16];
static unsigned s_gp0_n;
static int s_free, s_begins, s_ends;
void gpu_write_gp0(uint32_t v) { if (s_gp0_n < 16u) s_gp0[s_gp0_n] = v; ++s_gp0_n; }
void gpu_submit_gp0_node(uint32_t address, uint32_t n, const uint32_t *words) {
    (void)address;
    for (uint32_t i = 0; i < n; ++i) gpu_write_gp0(words[i]);
}
void gpu_timing_free_span_begin(void) { s_free = 1; ++s_begins; }
void gpu_timing_free_span_end(void) { s_free = 0; ++s_ends; }
void gpu_set_gp0_source(uint32_t a) { (void)a; }
void gpu_set_gp0_linked_list_node(uint32_t a, uint32_t n) { (void)a; (void)n; }
void gpu_set_gp0_word_cycle(uint64_t c) { (void)c; }
void gpu_clear_gp0_word_cycle(void) {}
uint32_t gpu_dma_cycles_until_room(uint64_t now) { (void)now; return 0u; }
void gpu_ws_begin_linked_list(void) {}
void gpu_ws_end_linked_list(void) {}
void gpu_ws_prepass_linked_list(uint32_t a) { (void)a; }
void gpu_ws_validate_linked_list_header(uint32_t a, uint32_t h) { (void)a; (void)h; }
void gpu_ws_validate_linked_list_node(uint32_t a, uint32_t n) { (void)a; (void)n; }
void gpu_ws_native_list_begin(void) {}
void gpu_ws_native_list_node(uint32_t a, uint32_t h, const uint32_t *w) { (void)a; (void)h; (void)w; }
void gpu_ws_native_list_end(void) {}

/* ---- observers ------------------------------------------------------------ */
uint32_t g_debug_current_func_addr, g_debug_last_store_pc;
uint64_t s_frame_count, g_io_openbus_reads, g_io_openbus_writes;
int g_ram_read_watch_active;
volatile int g_ds_recording;
void event_ring_record_aux(uint16_t k, uint8_t d, uint32_t a) { (void)k; (void)d; (void)a; }
void psx_irq_raise(uint32_t bit, uint32_t d) { (void)d; i_stat |= 1u << (bit & 31u); }
void psx_snapshot_host_call_begin(void) {}
void psx_snapshot_host_call_end(void) {}
static int s_host_output;
int psx_mod_host_output_scope(void) { return s_host_output; }

/* ---- the guest's drawing function ----------------------------------------- */
#define MADR(ch) (0x1F801080u + 0x10u * (ch))
#define BCR(ch)  (MADR(ch) + 4u)
#define CHCR(ch) (MADR(ch) + 8u)
#define NODE_A 0x00001000u
#define NODE_B 0x00002000u
#define BLOCK  0x00003000u
#define OT_TOP 0x00004010u
#define DRAW   0x80010000u

static int s_runs, s_was_free, s_waits;

static void wait_done(uint32_t ch) {
    while (dma_read(CHCR(ch)) & (1u << 24)) {
        ++s_waits;
        psx_advance_cycles(10u);
        psx_devices_mmio_sync();
    }
}

void psx_dispatch_call(CPUState *cpu, uint32_t target, uint32_t ra) {
    (void)target;
    ++s_runs;
    s_was_free = s_free;
    psx_advance_cycles(100u);
    psx_devices_mmio_sync();          /* as a device access does: the budget is checked here */
    dma_write(MADR(6u), OT_TOP); dma_write(BCR(6u), 5u); dma_write(CHCR(6u), 0x11000002u);
    wait_done(6u);
    dma_write(MADR(2u), NODE_A); dma_write(BCR(2u), 0u); dma_write(CHCR(2u), 0x01000401u);
    wait_done(2u);
    dma_write(MADR(2u), BLOCK); dma_write(BCR(2u), (1u << 16) | 4u);
    dma_write(CHCR(2u), 0x01000201u);
    wait_done(2u);
    cpu->gpr[2] = 0x1234u;
    cpu->pc = ra;
}

static int failures;
#define CHECK(c, ...) do { if (!(c)) { fprintf(stderr, "FAIL line %d: ", __LINE__); \
    fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); ++failures; } } while (0)

static void setup(void) {
    dma_init();
    memset(ram, 0, sizeof ram);
    s_gp0_n = 0; s_runs = s_waits = s_was_free = s_begins = s_ends = 0; i_stat = 0;
    psx_write_word(NODE_A, (2u << 24) | NODE_B);
    psx_write_word(NODE_A + 4u, 0xE1000001u);
    psx_write_word(NODE_A + 8u, 0xE2000002u);
    psx_write_word(NODE_B, (1u << 24) | 0x00FFFFFFu);
    psx_write_word(NODE_B + 4u, 0xE3000003u);
    for (uint32_t i = 0; i < 4u; ++i) psx_write_word(BLOCK + 4u * i, 0xE6000000u + i);
    dma_write(0x1F8010F0u, 0x08000800u);
}

static void check_drawn(const char *what) {
    static const uint32_t want[7] = {0xE1000001u, 0xE2000002u, 0xE3000003u,
        0xE6000000u, 0xE6000001u, 0xE6000002u, 0xE6000003u};
    CHECK(s_gp0_n == 7u && !memcmp(s_gp0, want, sizeof want), "%s: %u GP0 words", what, s_gp0_n);
    CHECK(psx_read_word(OT_TOP) == OT_TOP - 4u && psx_read_word(OT_TOP - 16u) == 0x00FFFFFFu,
          "%s: ordering table not cleared", what);
    CHECK(!dma_gpu_transfer_pending(), "%s: a transfer is left", what);
}

int main(void) {
    CPUState cpu;
    memset(&cpu, 0, sizeof cpu);
    cpu.gpr[31] = 0x80020000u;
    uint64_t counted = 0;

    setup();
    psx_advance_cycles(1000u);
    uint64_t t = psx_get_cycle_count();
    int r = psx_mod_call_guest_uncharged_drawing(&cpu, DRAW, 0x80020000u, 0, 0, 0, 0,
                                                 100000u, &counted);
    CHECK(r == PSX_MOD_DRAWING_DONE, "result %d", r);
    CHECK(s_waits == 0, "the callee waited %d times", s_waits);
    CHECK(s_was_free && !s_free && s_begins == 1 && s_ends == 1, "GPU span does not match the call");
    CHECK(psx_get_cycle_count() == t, "guest time moved by %llu",
          (unsigned long long)(psx_get_cycle_count() - t));
    CHECK(counted >= 100u && counted < 100000u, "counted %llu", (unsigned long long)counted);
    check_drawn("drawing call");

    /* Control: the ordinary uncharged call keeps its contract. */
    setup();
    int charged = 0;
    t = psx_get_cycle_count();
    (void)psx_mod_call_guest_uncharged(&cpu, DRAW, 0x80020000u, 0, 0, 0, 0, 5000u, &charged);
    CHECK(charged && s_waits > 0 && psx_get_cycle_count() - t > 5000u,
          "the ordinary call did not wait (charged %d, waits %d)", charged, s_waits);
    CHECK(s_begins == 0, "the ordinary call opened a GPU span");
    check_drawn("ordinary call");

    /* Over budget: completes, charged, DMA takes guest time again. */
    setup();
    t = psx_get_cycle_count();
    r = psx_mod_call_guest_uncharged_drawing(&cpu, DRAW, 0x80020000u, 0, 0, 0, 0, 50u, &counted);
    CHECK(r == PSX_MOD_DRAWING_CHARGED && psx_get_cycle_count() > t && s_waits > 0,
          "over budget: result %d, waits %d", r, s_waits);
    CHECK(!s_free && s_ends == 1, "over budget: GPU span left open");
    check_drawn("over budget");

    /* A transfer under way: nothing runs until it has ended. */
    setup();
    dma_write(MADR(2u), BLOCK); dma_write(BCR(2u), (1u << 16) | 4u);
    dma_write(CHCR(2u), 0x01000201u);
    CHECK(dma_gpu_transfer_pending(), "the block should take guest time");
    r = psx_mod_call_guest_uncharged_drawing(&cpu, DRAW, 0x80020000u, 0, 0, 0, 0, 100000u, NULL);
    CHECK(r == PSX_MOD_DRAWING_REFUSED && !s_runs && !s_begins, "ran during a transfer");
    wait_done(2u);
    s_gp0_n = 0;
    r = psx_mod_call_guest_uncharged_drawing(&cpu, DRAW, 0x80020000u, 0, 0, 0, 0, 100000u, NULL);
    CHECK(r == PSX_MOD_DRAWING_DONE && s_runs == 1, "did not run after the transfer");
    check_drawn("after the transfer");

    /* Frozen time and host-output scopes. */
    setup();
    PsxCycleFreeze outer;
    CHECK(psx_cycle_uncharged_begin(&outer, 0u), "outer span");
    r = psx_mod_call_guest_uncharged_drawing(&cpu, DRAW, 0x80020000u, 0, 0, 0, 0, 100000u, NULL);
    CHECK(r == PSX_MOD_DRAWING_REFUSED && !s_runs, "ran in frozen time");
    psx_cycle_uncharged_end(&outer);
    s_host_output = 1;
    r = psx_mod_call_guest_uncharged_drawing(&cpu, DRAW, 0x80020000u, 0, 0, 0, 0, 100000u, NULL);
    CHECK(r == PSX_MOD_DRAWING_REFUSED && !s_runs, "ran in a host-output scope");

    if (failures) { fprintf(stderr, "%d check(s) failed\n", failures); return 1; }
    puts("PASS: uncharged drawing call");
    return 0;
}
