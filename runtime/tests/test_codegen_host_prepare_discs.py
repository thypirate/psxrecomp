#!/usr/bin/env python3
"""--prepare runs the title's prepare_discs hook, before generate.

A title with more discs than the one generate reads checks and records the
others in PsxrecompCodegenHostConfig.prepare_discs. The wizard has its own way
(prepare_with_progress), so without the hook a build without a window silently
knew the first disc only. This builds the real host translation unit into a
probe, runs it with --prepare in a stand-in project and checks:

  hook returns 1    it got the absolute --disc path and generate runs after it
  hook returns 0    exit 1, the reason is the last line, generate does not run
  hook returns -1   exit 3 with "wrong-input <id> <reason>", no generate
  no hook           generate runs, as before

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
static int g_result;
static int hook(const char* disc, char* err, size_t cap,
                RecompLauncherCPrepareProgressFn on_progress, void* ctx) {
    FILE* f = fopen(getenv("PROBE_RECORD"), "ab");
    if (f) {
        const char* py = getenv("RETCOMM_PYTHON");
        fprintf(f, "hook %s\n", disc);
        fprintf(f, "python %d\n", py && path_is_file(py));
        fclose(f);
    }
    on_progress(ctx, 0.5f, "hook progress");
    snprintf(err, cap, "the second disc is wrong");
    return g_result;
}
int main(int argc, char** argv) {
    static PsxrecompCodegenHostConfig cfg;
    const char* want = getenv("PROBE_HOOK");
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
    if (want[0]) {
        g_result = atoi(want);
        cfg.prepare_discs = hook;
    }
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

        for hook, code in (("1", 1), ("0", 1), ("-1", 3), ("", 1)):
            label = f"hook returns {hook}" if hook else "no hook"
            proj = tmp / ("kit (1) " + (hook or "none"))
            (proj / "psxrecomp").mkdir(parents=True)
            (proj / "psxrecomp" / "psxrecomp_cli.py").write_text(STUB_CLI, encoding="utf-8")
            (proj / "game.toml").write_text('[game]\nid = "TEST-00001"\n', encoding="utf-8")
            disc = proj / "Game (Disc 1).cue"
            disc.write_text("", encoding="utf-8")
            record = proj / "record.txt"
            env = dict(os.environ, PROBE_HOOK=hook, PROBE_RECORD=str(record),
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
            generated = [i for i, l in enumerate(rec) if l == "cli generate"]
            if hook:
                hooked = [l[5:] for l in rec if l.startswith("hook ")]
                check(len(hooked) == 1 and os.path.isabs(hooked[0]) and os.path.samefile(hooked[0], disc),
                      f"{label}: called once with the absolute disc path", detail)
                check(any("hook progress" in l for l in out if l.startswith("progress ")),
                      f"{label}: its progress is printed", detail)
                if os.name == "nt":
                    check("python 1" in rec, f"{label}: RETCOMM_PYTHON names the Python", detail)
            if hook in ("1", ""):
                check(bool(generated) and (not hook or rec[0].startswith("hook ")),
                      f"{label}: generate runs" + (", after the hook" if hook else ""), detail)
            else:
                want = "the second disc is wrong"
                if hook == "-1":
                    want = "wrong-input pick " + want
                check(bool(out) and out[-1] == want, f"{label}: the reason is the last line", detail)
                check(not generated, f"{label}: generate does not run", detail)

    if failures:
        print(f"{failures} check(s) failed")
        return 1
    print("PASS: --prepare runs the title's prepare_discs hook before generate")
    return 0


if __name__ == "__main__":
    sys.exit(main())
