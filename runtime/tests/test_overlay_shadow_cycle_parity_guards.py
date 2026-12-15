"""Pin the overlay differential's cycle parity (PSX_OVERLAY_DIFF).

The whole-call shadow runs a candidate twice from one entry state: an
interpreter pass (authoritative, records memory ops) and a native pass
(replays them on a private clock and a private I-cache view). Both passes
must be charged by the same cost model, and the native pass must stop where
the interpreter pass stopped; otherwise every compiled overlay function
"diverges" on its cycle count while the guest state matches.
"""
import pathlib

SRC = pathlib.Path(__file__).resolve().parents[1] / "src"
INC = pathlib.Path(__file__).resolve().parents[1] / "include"


def _body(text, start, end):
    i = text.index(start)
    return text[i:text.index(end, i + len(start))]


def test_interp_step_charges_inside_a_replay():
    # Release builds (PSX_NO_DEBUG_TOOLS) take interp_cyc_step's fast path.
    # A replay must pay the base charge there, as psx_cyc_step does, or the
    # interpreted pieces of a native replay pass run free.
    text = (SRC / "dirty_ram_interp.c").read_text(encoding="utf-8")
    body = _body(text, "static inline void interp_cyc_step(CPUState *cpu, uint32_t reg_mask) {", "\n}\n")
    assert "} else if (!g_ls_replay_active) {" not in body
    branch = body[body.index("} else if (g_ls_replay_active) {"):]
    assert branch.index("psx_cpu_charge(1u);") < branch.index("} else {")


def test_interp_fetch_leaves_the_replay_gate_to_the_miss_path():
    # psx_icache_fetch_miss already tells a lockstep replay (no cache change)
    # from the whole-call shadow (private view, pays the refill). A second,
    # unconditional gate in the interpreter's inline fetch skipped both.
    text = (INC / "psx_icache.h").read_text(encoding="utf-8")
    body = _body(text, "static inline void psx_icache_fetch_interp(", "\n}\n")
    assert "if (g_ls_replay_active) return;" not in body
    miss = (SRC / "psx_icache.c").read_text(encoding="utf-8")
    miss = _body(miss, "void psx_icache_fetch_miss(", "\n}\n")
    assert "if (g_ls_replay_active && s_icache_shadow_state != 2) return;" in miss


def test_native_pass_stops_where_the_interpreter_pass_surfaced():
    text = (SRC / "dirty_ram_interp.c").read_text(encoding="utf-8")
    body = _body(text, "static int run_compiled_game_entry(CPUState *cpu, uint32_t target) {", "\n}\n")
    entry = body.index("if (shadow_stop_at(cpu, target)) {")
    run = body.index("psx_dispatch_game_compiled(cpu, target);")
    tail = body.index("shadow_stop_at(cpu, cpu->pc)")
    assert entry < run < tail, "stop before the entry runs and on the tail target it returns"
    stop = _body(text, "static int shadow_stop_at(const CPUState *cpu, uint32_t target) {", "\n}\n")
    for term in ("g_shadow_stop_armed", "g_shadow_stop_pc", "g_shadow_stop_sp",
                 "ls_shadow_replay_idx() == g_shadow_stop_ops"):
        assert term in stop

    ol = (SRC / "overlay_loader.c").read_text(encoding="utf-8")
    diff = _body(ol, "static void run_shadow_diff(CPUState *cpu, Candidate *c, uint32_t addr) {", "\n}\n")
    arm = diff.index("g_shadow_stop_pc = cpuI.pc; g_shadow_stop_sp = cpuI.gpr[29];")
    call = diff.index("psx_dispatch_call(&cpuN, addr, stop_ra);")
    disarm = diff.index("g_shadow_stop_armed = 0;")
    assert arm < call < disarm
    assert diff.index("dirty_ram_dispatch(cpu, addr, stop_ra);") < arm, "stop comes from the interpreter pass"
    cleanup = _body(ol, "static void shadow_escape_cleanup(void) {", "\n}\n")
    assert "g_shadow_stop_armed = 0;" in cleanup


def test_candidate_runs_native_in_its_own_shadow():
    ol = (SRC / "overlay_loader.c").read_text(encoding="utf-8")
    assert ol.count("int in_own_shadow = (s_in_shadow && (const void *)c == s_shadow_cand);") == 2
    assert "if (!in_own_shadow && (!s_native_exec || overlay_native_blocked(c->addr)))" in ol


if __name__ == "__main__":
    test_interp_step_charges_inside_a_replay()
    test_interp_fetch_leaves_the_replay_gate_to_the_miss_path()
    test_native_pass_stops_where_the_interpreter_pass_surfaced()
    test_candidate_runs_native_in_its_own_shadow()
    print("PASS: overlay shadow cycle parity guards")
