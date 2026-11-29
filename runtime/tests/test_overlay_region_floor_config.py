#!/usr/bin/env python3
"""Structural guards for the [runtime] overlay_region_floor key and the bundled-toolchain gcc path.

- config_loader parses `overlay_region_floor` (hex string or integer) into the runtime config;
- main.cpp applies it before the PSX_OVERLAY_REGION_FLOOR env override, with the same kernel-window clamp;
- the bundled overlay_toolchain/ can drive gcc (not only tcc) when a gcc toolchain is on PATH;
- the override takes effect at GAME ENTRY, not at startup: before entry an LLE boot runs the BIOS shell
  from RAM 0x30000-0x5B000, and classing it as overlay code under a lowered floor sent a cold SCPH-1001
  boot to PC 0 (Syphon Filter 3, floor 0x10000). Snapshot restore and re-arming follow the phase too.
"""
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
LOADER_H = (ROOT / "recompiler/src/config_loader.h").read_text(encoding="utf-8")
LOADER_CPP = (ROOT / "recompiler/src/config_loader.cpp").read_text(encoding="utf-8")
MAIN = (ROOT / "runtime/src/main.cpp").read_text(encoding="utf-8")

assert "has_overlay_region_floor" in LOADER_H and "overlay_region_floor" in LOADER_H
assert 'runtime.contains("overlay_region_floor")' in LOADER_CPP
assert 'parse_hex(v.as_string(), "runtime.overlay_region_floor")' in LOADER_CPP, "hex string form must be accepted"
# Raw integers must be validated at parse time (review on mstan/psxrecomp#242): a
# negative or >32-bit TOML integer must not wrap into a different address, and
# the value must name main RAM above the kernel window.
assert "raw < 0 || raw > 0xFFFFFFFFll" in LOADER_CPP, "integer form must reject wrap-around values"
assert "phys < 0x00010000u || phys >= 0x00800000u" in LOADER_CPP, "floor must be validated against the main-RAM decode window"
assert LOADER_CPP.count("overlay_region_floor out of range") == 2, "both rejections must fail loud"

cfg = MAIN.index("gc.runtime.has_overlay_region_floor")
env = MAIN.index('std::getenv("PSX_OVERLAY_REGION_FLOOR")')
assert cfg < env, "config key must be applied before the env override so env still wins"
window = MAIN[cfg:cfg + 300]
assert "0x00010000u" in window, "config floor must keep the kernel-window clamp"

assert "build_toolchain_cmd(\"gcc\")" in MAIN, "bundled toolchain must be able to drive gcc"
assert "build_toolchain_cmd(\"tcc\")" in MAIN
assert "(deferred_has_overlay_ac || tk_present)" in MAIN, "gcc availability must count the bundle"

# --- Floor per game phase -------------------------------------------------
FNTRACE = (ROOT / "runtime/src/fntrace.c").read_text(encoding="utf-8")
FNTRACE_H = (ROOT / "runtime/include/fntrace.h").read_text(encoding="utf-8")
DIRTY = (ROOT / "runtime/src/dirty_ram_interp.c").read_text(encoding="utf-8")
DIRTY_H = (ROOT / "runtime/include/dirty_ram_interp.h").read_text(encoding="utf-8")

# The config/env overrides set the ENTRY floor; they never write the live floor directly.
assert "dirty_ram_set_overlay_floors(boot_floor, entry_floor" in MAIN, \
    "main.cpp must register boot and entry floors (override applies at game entry, not startup)"
override = MAIN[cfg:MAIN.index("dirty_ram_set_overlay_floors(boot_floor, entry_floor", cfg)]
assert "entry_floor = v;" in override and "g_overlay_region_floor = v" not in override, \
    "overrides must set entry_floor, not the live floor at startup"
assert "const uint32_t boot_floor = g_overlay_region_floor;" in MAIN, "boot floor must be the game text end"
assert "g_fntrace_game_phase_hook = dirty_ram_overlay_floor_on_game_phase;" in MAIN, "phase hook must be wired"

# dirty_ram_interp selects boot vs entry floor by phase.
assert "void dirty_ram_set_overlay_floors(uint32_t boot_floor, uint32_t entry_floor" in DIRTY_H
phase = DIRTY[DIRTY.index("void dirty_ram_overlay_floor_on_game_phase("):]
phase = phase[:phase.index("}") + 1]
assert re.search(r"g_overlay_region_floor\s*=\s*game_started\s*\?\s*s_overlay_floor_entry\s*:\s*s_overlay_floor_boot", phase)

# fntrace: entry applies the phase BEFORE the image baseline (which reads the floor);
# restore and re-arm notify it as well.
assert "extern void (*g_fntrace_game_phase_hook)(int game_started);" in FNTRACE_H
mark = FNTRACE[FNTRACE.index("void fntrace_mark_game_started(CPUState* cpu)"):]
mark = mark[:mark.index("\n}\n")]
assert mark.index("g_fntrace_game_phase_hook(1)") < mark.index("dirty_ram_clear_image_baseline();"), \
    "the entry floor must be in place before the baseline clear reads it"
restore = FNTRACE[FNTRACE.index("void fntrace_restore_game_started(int started)"):]
assert "g_fntrace_game_phase_hook(s_game_started)" in restore[:restore.index("\n}\n")]
rearm = FNTRACE[FNTRACE.index("void fntrace_set_game_range("):]
assert "g_fntrace_game_phase_hook(0)" in rearm[:rearm.index("\n}\n")]

print("overlay_region_floor config + bundled-gcc + game-phase floor guards: OK")
