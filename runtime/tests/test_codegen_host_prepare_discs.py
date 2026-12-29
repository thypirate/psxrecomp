#!/usr/bin/env python3
"""--prepare checks and records a title's other discs, before generate.

A title with more discs than the one generate reads names a disc setup script
(PsxrecompCodegenHostConfig.disc_setup_script_relpath). The wizard runs it
before generate; a build without a window has to do the same, without asking
anything. This builds the real host translation unit into a probe, runs it with
--prepare in a stand-in project and checks:

  Disc 2 found       the script records both discs, then generate runs
  Disc 2 missing     nobody is asked, a warning is printed, the script records
                     Disc 1 only, then generate runs
  Disc 2 is wrong    exit 3 with "wrong-input <id> <reason>", no generate
  the script fails   exit 1, the reason is the last line, no generate
  no script named    generate runs, as before

The project's CLI is a stand-in that records its arguments and fails, so
nothing is generated or built. Without recomp-ui, a C compiler or installed
build tools (the test never downloads them) it says SKIP and exits 77 (ctest
SKIP_RETURN_CODE).
"""

from __future__ import annotations

from pathlib import Path
import os
import shutil
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[2]
SKIPPED = 77

PROBE = r"""
#include "psxrecomp_codegen_host.c"
int recomp_launcher_relaunch_exe(char* o, size_t c) { (void)o; (void)c; return 0; }
static int probe_confirm(const char* prompt, const char* title) {
    FILE* f = fopen(getenv("PROBE_RECORD"), "ab");
    (void)prompt; (void)title;
    if (f) { fputs("asked\n", f); fclose(f); }
    return 0;
}
int main(int argc, char** argv) {
    static PsxrecompCodegenHostConfig cfg;
    snprintf(g_project_root, sizeof(g_project_root), "%s", getenv("PSXRECOMP_PROJECT_ROOT"));
#if defined(_WIN32)
    activate_toolchain_path();
    if (!host_portable_cmake_ready()) return 77;
#else
    if (!host_system_toolchain_ready()) return 77;
#endif
    cfg.cmake_target = "psx-runtime";
    cfg.exe_basename = "Probe";
    cfg.gen_marker_relpath = "generated/PROBE_dispatch.c";
    cfg.build_dir_name = "build-release";
    if (getenv("PROBE_CASE")[0]) {
        cfg.disc_setup_script_relpath = "scripts/check_discs.py";
        cfg.disc_setup_error_prefix = "disc_setup: ";
        cfg.disc_setup_wrong_dump_marker = "not the expected Disc 2";
        cfg.disc_setup_wrong_dump_error = "Wrong Disc 2: %s. Details: %s";
    }
    host_confirm_disc1_only = probe_confirm;
    psxrecomp_codegen_host_forward_if_built(&cfg, argc, argv);
    return 99; /* --prepare never returns */
}
"""

STUB_CLI = r"""
import os, sys
with open(os.environ["PROBE_RECORD"], "a", encoding="utf-8") as f:
    f.write("cli " + " ".join(sys.argv[1:2]) + "\n")
sys.exit(1)
"""

DISC_SCRIPT = r"""
import os, sys
from pathlib import Path
case, args = os.environ["PROBE_CASE"], sys.argv[1:]
disc1 = Path(args[args.index("--disc1") + 1])
find = "--find-disc2" in args
with open(os.environ["PROBE_RECORD"], "a", encoding="utf-8") as f:
    f.write(("find " if find else "record ") + "|".join(a for a in args if not a.startswith("--")) + "\n")
if find:
    if case != "missing":
        print("DISC2=" + str(disc1.with_name("Game (Disc 2).cue")))
elif case == "wrong":
    sys.exit("disc_setup: Game (Disc 2).cue is not the expected Disc 2")
elif case == "fails":
    print("disc_setup: game.toml is read-only", file=sys.stderr)
    sys.exit(2)
"""


def find_recomp_ui() -> Path | None:
    env = os.environ.get("RECOMP_UI_ROOT")
    candidates = ([Path(env)] if env else []) + [ROOT.parent / "recomp-ui", ROOT / "recomp-ui"]
    for c in candidates:
        if (c / "src" / "recomp_launcher.h").is_file():
            return c
    return None


def main() -> int:
    failures = 0

    def check(ok: bool, why: str, detail: str = "") -> None:
        nonlocal failures
        print(("ok: " if ok else "FAIL: ") + why + ("" if ok or not detail else "\n  " + detail))
        failures += not ok

    ui = find_recomp_ui()
    cc = os.environ.get("CC") or shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if ui is None or cc is None:
        print("SKIP: " + ("recomp-ui not found (set RECOMP_UI_ROOT)" if ui is None else "no C compiler"))
        return SKIPPED

    with tempfile.TemporaryDirectory() as tmp_name:
        tmp = Path(tmp_name).resolve()
        (tmp / "probe.c").write_text(PROBE, encoding="utf-8")
        exe = tmp / ("probe.exe" if os.name == "nt" else "probe")
        build = subprocess.run(
            [cc, "-std=gnu11", "-o", str(exe), str(tmp / "probe.c"),
             '-DPSX_SETUP_BIOS_STEMS="SCPH1001"', '-DPSX_SETUP_FRAMEWORK_REL="psxrecomp"',
             "-I", str(ROOT / "host"), "-I", str(ROOT / "runtime" / "include"),
             "-I", str(ui / "src"), "-I", str(ui / "src" / "common")],
            capture_output=True, text=True, encoding="utf-8", errors="replace")
        if build.returncode != 0:
            print("FAIL: could not build probe\n" + build.stderr[-2000:])
            return 1

        for case, code in (("found", 1), ("missing", 1), ("wrong", 3), ("fails", 1), ("", 1)):
            label = f"Disc 2 {case}" if case in ("found", "missing", "wrong") else case or "no script"
            proj = tmp / ("kit (1) " + (case or "none"))
            (proj / "psxrecomp").mkdir(parents=True)
            (proj / "psxrecomp" / "psxrecomp_cli.py").write_text(STUB_CLI, encoding="utf-8")
            (proj / "scripts").mkdir()
            (proj / "scripts" / "check_discs.py").write_text(DISC_SCRIPT, encoding="utf-8")
            (proj / "game.toml").write_text('[game]\nid = "TEST-00001"\n', encoding="utf-8")
            disc = proj / "Game (Disc 1).cue"
            disc2 = proj / "Game (Disc 2).cue"
            disc.write_text("", encoding="utf-8")
            if case != "missing":
                disc2.write_text("", encoding="utf-8")
            record = proj / "record.txt"
            env = dict(os.environ, PROBE_CASE=case, PROBE_RECORD=str(record),
                       PSXRECOMP_PROJECT_ROOT=str(proj))
            env.pop("RETCOMM_PYTHON", None)
            # The host refuses a project below the temp folder: give the probe its own.
            (proj / "temp").mkdir()
            env.update({k: str(proj / "temp") for k in ("TEMP", "TMP", "TMPDIR")})
            run = subprocess.run([str(exe), "--prepare", f"--disc={disc.name}", "--input-id=pick"],
                                 env=env, cwd=str(proj), stdin=subprocess.DEVNULL, capture_output=True,
                                 text=True, encoding="utf-8", errors="replace", timeout=120)
            if run.returncode == SKIPPED:
                print("SKIP: no build tools installed")
                return SKIPPED
            out = run.stdout.strip().splitlines()
            rec = record.read_text(encoding="utf-8").splitlines() if record.is_file() else []
            detail = f"exit {run.returncode}\n  {out}\n  {rec}\n  {run.stderr[-800:]}"
            check(run.returncode == code, f"{label}: exit {code}", detail)
            check("asked" not in rec, f"{label}: nobody is asked", detail)
            steps = [line.split(" ", 1)[0] for line in rec]
            if not case:
                check(steps == ["cli"], f"{label}: generate runs, nothing else", detail)
                continue
            runs_generate = case in ("found", "missing")
            check(steps == ["find", "record"] + (["cli"] if runs_generate else []),
                  f"{label}: find, record" + (", then generate" if runs_generate else ", no generate"), detail)
            given = [Path(p) for p in rec[1].split(" ", 1)[1].split("|")] if len(rec) > 1 else []
            want = [disc] if case == "missing" else [disc, disc2]
            check(len(given) == len(want) and all(g.is_absolute() and os.path.samefile(g, w)
                                                  for g, w in zip(given, want)),
                  f"{label}: the script gets the absolute path of {len(want)} disc(s)", detail)
            if case == "missing":
                check(any("Disc 1 only (no Disc 2)" in line for line in out), f"{label}: the warning is printed", detail)
            elif case == "wrong":
                check(bool(out) and out[-1].startswith("wrong-input pick Wrong Disc 2: Game (Disc 2).cue. Details: "),
                      f"{label}: the reason is the last line", detail)
            elif case == "fails":
                check(bool(out) and "game.toml is read-only" in out[-1] and not out[-1].startswith("wrong-input"),
                      f"{label}: the reason is the last line", detail)

    if failures:
        print(f"{failures} check(s) failed")
        return 1
    print("PASS: --prepare checks and records the other discs before generate")
    return 0


if __name__ == "__main__":
    sys.exit(main())
