/* Every refused state load names its reason in one line (boot_state.c
 * bs_load_reject, also returned by boot_state_last_load_error): which
 * section, got vs want, or which header word differs. Runs on the handoff
 * fixture's hardware doubles, whose GPU section is 4 bytes. */
#define main boot_state_handoff_tests
#include "test_boot_state_handoff.c"
#undef main

static void expect_reason(const uint8_t *image, size_t len, const char *text, CPUState *cpu) {
    cpu->pc = 0xdeadbeef; ram[0x100] = 0x55;
    assert(!boot_state_load_buffer(image, len, 123, 0x801b0000, cpu));
    if (!strstr(boot_state_last_load_error(), text)) {
        fprintf(stderr, "reason '%s' lacks '%s'\n", boot_state_last_load_error(), text);
        assert(0);
    }
    assert(cpu->pc == 0xdeadbeef && ram[0x100] == 0x55);   /* nothing applied */
}

/* Copy of `image` with the payload of section `tag` replaced by `bytes`. */
static uint8_t *with_section(const uint8_t *image, size_t len, uint32_t tag,
                             const uint8_t *bytes, uint32_t n, size_t *out_len) {
    size_t at, framed;
    uint8_t *copy = malloc(len);
    assert(copy);
    memcpy(copy, image, len);
    assert(test_find_section(copy, len, tag, &at, &framed));
    *out_len = len - framed + 16u + n;
    uint8_t *out = malloc(*out_len);
    assert(out);
    memcpy(out, image, at);
    {
        PstW w; pst_w_init(&w, out + at, 16);
        assert(pst_w_u32(&w, tag) && pst_w_u32(&w, 0) && pst_w_u64(&w, n));
    }
    memcpy(out + at + 16, bytes, n);
    memcpy(out + at + 16 + n, image + at + framed, len - at - framed);
    free(copy);
    return out;
}

int main(void) {
    CPUState cpu = {0};
    uint8_t *saved = NULL, *bad;
    size_t len = 0, bad_len, at, framed;
    const uint8_t five[5] = {0};
    fntrace_set_game_range(0x801b0000, 0);
    cpu.pc = 0x80050044; ram[0x100] = 0xab;
    assert(boot_state_save_buffer_raw(&cpu, 123, 0x801b0000, &saved, &len));

    /* A good state loads and clears the reason. */
    assert(boot_state_load_buffer(saved, len, 123, 0x801b0000, &cpu));
    assert(boot_state_last_load_error()[0] == '\0');

    /* Section of a length no reader accepts: section, got and want. */
    bad = with_section(saved, len, BS_SEC_GPU, five, 5, &bad_len);
    expect_reason(bad, bad_len, "section GPU (0x07) length 5 (want 4)", &cpu);
    free(bad);
    bad = with_section(saved, len, BS_SEC_SPAD, five, 5, &bad_len);
    expect_reason(bad, bad_len, "section SPAD (0x03) length 5 (want 1024)", &cpu);
    free(bad);

    /* Header words: codegen hash and version. */
    u32(saved + 16, read32(saved + 16) ^ 1u);
    expect_reason(saved, len, "header codegen_hash=", &cpu);
    u32(saved + 16, read32(saved + 16) ^ 1u);
    u32(saved + 4, BOOT_STATE_VERSION_MIN_READ - 1u);
    expect_reason(saved, len, "version=", &cpu);
    u32(saved + 4, BOOT_STATE_VERSION_WITHOUT_HOST);

    /* Truncated file: the cut section and how much is left. */
    expect_reason(saved, len - 10u, "truncated: section", &cpu);

    /* A required section missing. */
    assert(test_find_section(saved, len, BS_SEC_VRAM, &at, &framed));
    bad = malloc(len - framed);
    assert(bad);
    memcpy(bad, saved, at);
    memcpy(bad + at, saved + at + framed, len - at - framed);
    u32(bad + 28, read32(saved + 28) - 1u);
    expect_reason(bad, len - framed, "missing required section VRAM (0x08)", &cpu);
    free(bad);

    /* Garbage in place of a state. */
    {
        uint8_t junk[64];
        memset(junk, 0x5A, sizeof junk);
        expect_reason(junk, sizeof junk, "header magic=", &cpu);
    }

    /* The file reader names a missing file. */
    cpu.pc = 0xdeadbeef;
    assert(!boot_state_load("no_such_state_fixture.pst", 123, 0x801b0000, &cpu));
    assert(strstr(boot_state_last_load_error(), "missing no_such_state_fixture.pst"));

    assert(boot_state_load_buffer(saved, len, 123, 0x801b0000, &cpu));
    assert(boot_state_last_load_error()[0] == '\0' && cpu.pc == 0x80050044);
    free(saved);
    puts("PASS: refused state loads name section, got/want, header word or truncation");
    return 0;
}
