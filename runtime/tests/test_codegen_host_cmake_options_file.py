#!/usr/bin/env python3
"""The setup host passes the title's cmake options file to every rebuild.

A title can name its build flavor file in PsxrecompCodegenHostConfig
(rebuild_cmake_options_file, relative to the project root), so the wizard's
first-run rebuild reads the same file as the kit scripts instead of a list
compiled into the launcher. This builds the real host translation unit into a
probe and checks what the rebuild is asked for:

  Windows  the deferred rebuild helper (.cmd) sets OPTIONS_FILE to the file's
           absolute path and passes "--cmake-options-file=%OPTIONS_FILE%"
           before the title's --cmake-extra values, on the plain and the PGO
           rebuild. The helper is then run with a stand-in CLI that resolves
           the arguments with the real psxrecomp_cli.py parser: cmd must hand
           over the path intact (a project folder with spaces and parentheses)
           and the resolved options must be the file's Windows options
           followed by the title's --cmake-extra values.
  POSIX    the rebuild argv holds --cmake-options-file=<abs path> before the
           --cmake-extra values.
  both     a title that names no file gets exactly the arguments it got
           before (no OPTIONS_FILE, no --cmake-options-file).

Without recomp-ui or a C compiler the test cannot run: it says SKIP and exits
77 (ctest SKIP_RETURN_CODE).
"""

from __future__ import annotations

from pathlib import Path
import json
import os
import shutil
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[2]
HOST_C = ROOT / "host" / "psxrecomp_codegen_host.c"
SKIPPED = 77
OPTIONS_REL = "packaging/kit/cmake_options.txt"
OPTIONS_TEXT = (
    "# flavor\n"
    "-DPSX_EXECUTION_PROFILE=ENHANCED\n"
    "-DBUILD_TESTING=OFF\n"
    "windows: -DPSX_RUNTIME_IPO=ON\n"
    "linux: -DPSX_LINUX_ONLY=ON\n"
)

PROBE = r"""
#include "psxrecomp_codegen_host.c"
int recomp_launcher_relaunch_exe(char* o, size_t c) { (void)o; (void)c; return 0; }
static const char* const kExtra[] = { "-DTITLE_EXTRA=ON", NULL };
int main(int argc, char** argv) {
    static PsxrecompCodegenHostConfig cfg;
    if (argc != 4) return 2;
    cfg.cmake_target = "psx-runtime";
    cfg.exe_basename = "Probe";
    cfg.gen_marker_relpath = "generated/PROBE_dispatch.c";
    cfg.rebuild_cmake_extra = kExtra;
    cfg.rebuild_cmake_options_file = argv[2][0] ? argv[2] : NULL;
    g_cfg = &cfg;
    snprintf(g_project_root, sizeof(g_project_root), "%s", argv[1]);
    join_path(g_build_dir, sizeof(g_build_dir), g_project_root, "build-release");
    join_path(g_exe_path, sizeof(g_exe_path), g_build_dir, "Probe.exe");
    join_path(g_game_toml, sizeof(g_game_toml), g_project_root, "game.toml");
    snprintf(g_cli_path, sizeof(g_cli_path), "%s", argv[3]);
    snprintf(g_python, sizeof(g_python), "%s", getenv("PROBE_PYTHON"));
    snprintf(g_cmake_target, sizeof(g_cmake_target), "psx-runtime");
    snprintf(g_exe_basename, sizeof(g_exe_basename), "Probe");
    snprintf(g_display, sizeof(g_display), "Probe");
#if defined(_WIN32)
    char err[512] = "";
    if (!write_windows_deferred_rebuild_helper(0, NULL, err, sizeof(err))) {
        fprintf(stderr, "%s\n", err);
        return 1;
    }
    printf("HELPER %s\n", g_helper_path);
    return 0;
#else
    char* args[PSXRECOMP_HOST_MAX_CMAKE_EXTRA + 2];
    char storage[PSXRECOMP_HOST_MAX_CMAKE_EXTRA + 1][600];
    int n = append_cmake_extra_args(args, storage);
    for (int i = 0; i < n; ++i) printf("ARG %s\n", args[i]);
    return 0;
#endif
}
"""

# The stand-in CLI the Windows helper runs: records its arguments and, for
# rebuild, the options the real parser resolves from them.
STUB_CLI = r"""
import json, os, sys
from pathlib import Path
sys.path.insert(0, os.environ["PROBE_FRAMEWORK"])
import psxrecomp_cli as cli
record = {"argv": sys.argv[1:]}
if sys.argv[1:2] == ["rebuild"]:
    args = cli.build_parser().parse_args(sys.argv[1:])
    found, _ = cli.resolve_cmake_options_files(args, Path(args.project_root))
    record["options"] = found + list(args.cmake_extra)
with open(os.environ["PROBE_RECORD"], "a", encoding="utf-8") as f:
    f.write(json.dumps(record) + "\n")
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
        tmp = Path(tmp_name)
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
        stub = tmp / "stub_cli.py"
        stub.write_text(STUB_CLI, encoding="utf-8")

        for options_rel in (OPTIONS_REL, ""):
            label = "with an options file" if options_rel else "without an options file"
            proj = tmp / ("kit (1) " + ("opts" if options_rel else "plain"))
            (proj / "packaging" / "kit").mkdir(parents=True)
            (proj / "game.toml").write_text('[game]\nid = "TEST-00001"\n', encoding="utf-8")
            (proj / OPTIONS_REL).write_text(OPTIONS_TEXT, encoding="utf-8")
            env = dict(os.environ, PROBE_PYTHON=sys.executable, PROBE_FRAMEWORK=str(ROOT),
                       PROBE_RECORD=str(proj / "record.jsonl"))
            run = subprocess.run([str(exe), str(proj), options_rel, str(stub)], env=env,
                                 capture_output=True, text=True, encoding="utf-8", errors="replace")
            if run.returncode != 0:
                check(False, f"probe runs ({label})", run.stdout + run.stderr)
                continue
            if os.name != "nt":
                args = [l[4:] for l in run.stdout.splitlines() if l.startswith("ARG ")]
                want = ([f"--cmake-options-file={proj}/{options_rel}"] if options_rel else []) \
                    + ["--cmake-extra=-DTITLE_EXTRA=ON"]
                check(args == want, f"POSIX rebuild argv {label}", f"got {args}")
                continue
            helper = Path(run.stdout.split("HELPER ", 1)[1].strip())
            text = helper.read_text(encoding="utf-8")
            rebuilds = [l for l in text.splitlines() if '"%CLI%" rebuild' in l]
            if options_rel:
                check(f'set "OPTIONS_FILE={proj}/{options_rel}"' in text,
                      "helper sets OPTIONS_FILE to the file under the project root")
                check(len(rebuilds) == 1 and rebuilds[0].endswith(
                    ' "--cmake-options-file=%OPTIONS_FILE%" "--cmake-extra=-DTITLE_EXTRA=ON"'),
                    "helper's rebuild passes the file before the title's --cmake-extra", str(rebuilds))
            else:
                check("OPTIONS_FILE" not in text and len(rebuilds) == 1
                      and rebuilds[0].endswith(' --prune-after build-intermediates "--cmake-extra=-DTITLE_EXTRA=ON"'),
                      "no options file: the helper is unchanged", str(rebuilds))
            # Run the helper: it waits for the (exited) probe, calls the stand-in CLI for
            # ensure-toolchain and rebuild, then stops at the missing generated code.
            subprocess.run(["cmd", "/d", "/c", str(helper)], env=env, stdin=subprocess.DEVNULL,
                           capture_output=True, text=True, encoding="utf-8", errors="replace",
                           timeout=120)
            records = [json.loads(l) for l in (proj / "record.jsonl").read_text(encoding="utf-8").splitlines()]
            rebuild = [r for r in records if r["argv"][:1] == ["rebuild"]]
            want = (["-DPSX_EXECUTION_PROFILE=ENHANCED", "-DBUILD_TESTING=OFF", "-DPSX_RUNTIME_IPO=ON"]
                    if options_rel else []) + ["-DTITLE_EXTRA=ON"]
            check(len(rebuild) == 1 and rebuild[0]["options"] == want,
                  f"the helper's rebuild resolves to the file's Windows options, then the title's ({label})",
                  str(records))

    if failures:
        print(f"{failures} check(s) failed")
        return 1
    print("PASS: the setup host passes the title's cmake options file to the rebuild")
    return 0


if __name__ == "__main__":
    sys.exit(main())
