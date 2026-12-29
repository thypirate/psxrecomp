#!/usr/bin/env python3
"""Scripted multi-disc setup uses the shared host without changing Generate.

A small C probe includes the real host translation unit. Stand-in Python
scripts record the validation/discovery calls and the later Generate call;
no game data, generated sources, compiler rebuild or network access is used.
The cases live below a folder with spaces and brackets so every path must stay
intact. Without recomp-ui or a C compiler, print SKIP and exit 77.
"""

from __future__ import annotations

import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[2]
SKIPPED = 77

PROBE = r"""
#include "psxrecomp_codegen_host.c"
int recomp_launcher_relaunch_exe(char* o, size_t c) { (void)o; (void)c; return 0; }

static const RecompLauncherCDisc kRows[2] = {
    {1, NULL, "Example (Disc 1).cue (with its .bin)"},
    {2, NULL, "Example (Disc 2).cue (with its .bin)"},
};
static int g_asked;
static int g_answer;
static int probe_confirm(const char* prompt, const char* title) {
    ++g_asked;
    printf("PROMPT_TITLE=%s\nPROMPT=%s\n", title, prompt);
    return g_answer;
}
static void probe_progress(void* ctx, float pct, const char* message) {
    (void)ctx; (void)pct;
    printf("PROGRESS=%s\n", message);
}
int main(int argc, char** argv) {
    static PsxrecompCodegenHostConfig cfg;
    RecompLauncherCGameInfo gi;
    char bios[1200], out[1200] = "", err[2048] = "";
    const char* discs[2];
    int scripted = strcmp(argv[2], "plain") != 0;
    if (argc != 7) return 2;
    memset(&gi, 0, sizeof(gi));
    cfg.display_name = "Probe";
    cfg.project_root_env = "PROBE_PROJECT_ROOT";
    cfg.psxrecomp_cli_relpath = "psxrecomp/psxrecomp_cli.py";
    cfg.seed_cfg_relpath = "game.toml";
    cfg.game_toml_relpath = "game.toml";
    cfg.gen_marker_relpath = "generated/PROBE_dispatch.c";
    cfg.build_dir_name = "build-release";
    cfg.cmake_target = "psx-runtime";
    cfg.exe_basename = "Probe";
    if (scripted) {
        cfg.disc_setup_roster = kRows;
        cfg.disc_setup_roster_count = 2;
        cfg.disc_setup_script_relpath = "scripts/check_discs.py";
        cfg.disc_setup_log_name = "setup_discs.log";
        cfg.disc_setup_error_prefix = "disc_setup: ";
        cfg.disc_setup_missing_prompt = "Missing Disc 2. Continue with Disc 1?";
        cfg.disc_setup_missing_title = "Probe setup";
        cfg.disc_setup_missing_error = "Pick Disc 2, then Generate again.";
        cfg.disc_setup_wrong_dump_marker = "not the expected Disc 2";
        cfg.disc_setup_wrong_dump_error =
            "Wrong Disc 2: %s. Nothing was changed. Details: %s";
        if (strcmp(argv[2], "long") == 0) {
            static char long_path[1300];
            memset(long_path, 'x', sizeof(long_path) - 1);
            cfg.disc_setup_script_relpath = long_path;
        }
    }
    psxrecomp_codegen_host_apply(&gi, &cfg);
    printf("DISCS=%d\nPERSIST_SET=%d\n", gi.num_discs,
           gi.persist_setup_discs != NULL);
    for (int i = 0; i < gi.num_discs; ++i)
        printf("ROW=%d|%s|%s\n", gi.discs[i].number,
               gi.discs[i].label ? gi.discs[i].label : "", gi.discs[i].path);
    if (strcmp(argv[3], "apply") == 0) return 0;
    if (!gi.prepare_with_progress) {
        printf("PREPARE=0\nERR=no prepare callback\n");
        return 0;
    }
    snprintf(bios, sizeof(bios), "%s/bios.bin", argv[1]);
    discs[0] = strcmp(argv[4], "-") == 0 ? "" : argv[4];
    discs[1] = strcmp(argv[5], "-") == 0 ? "" : argv[5];
    if (gi.persist_setup_discs && gi.num_discs > 1)
        gi.persist_setup_discs(NULL, discs, 2, bios);
    else if (gi.persist_setup)
        gi.persist_setup(NULL, discs[0], bios);
    if (strcmp(argv[3], "reapply") == 0)
        psxrecomp_codegen_host_apply(&gi, &cfg);
    g_answer = strcmp(argv[6], "yes") == 0;
#if defined(_WIN32)
    host_confirm_disc1_only = probe_confirm;
#else
    (void)probe_confirm;
#endif
    {
        int ok;
        if (strcmp(argv[2], "badpython") == 0) {
            /* Toolchain activation deliberately replaces a bad Python env
             * pick. Inject immediately before the real scripted step to test
             * its CreateProcess failure, not that activation policy. */
            snprintf(g_python, sizeof(g_python), "%s/bad-python", argv[1]);
            ok = host_prepare_disc_setup(g_wizard_discs[0], err, sizeof(err),
                                         probe_progress, NULL);
        } else {
            ok = gi.prepare_with_progress(discs[0], out, sizeof(out), err,
                                          sizeof(err), probe_progress, NULL);
        }
        printf("ASKED=%d\nPREPARE=%d\nOUT=%s\nERR=%s\n", g_asked, ok, out, err);
    }
    return 0;
}
"""

DISC_SCRIPT = r"""
import json
from pathlib import Path
import sys

root = Path.cwd()
control = json.loads((root / "control.json").read_text(encoding="utf-8"))
def record(event):
    with (root / "record.jsonl").open("a", encoding="utf-8") as f:
        f.write(json.dumps({"event": event, "argv": sys.argv[1:]}) + "\n")

find = "--find-disc2" in sys.argv
record("find" if find else "script")
if find:
    found = control.get("find_disc2")
    if found:
        print("DISC2=" + found)
    raise SystemExit(0)
if control.get("mode") == "wrong":
    print("disc_setup: bad.cue is not the expected Disc 2", file=sys.stderr)
    raise SystemExit(1)
def arg(name):
    return sys.argv[sys.argv.index(name) + 1]
discs = [arg("--disc1")]
if "--disc2" in sys.argv:
    discs.append(arg("--disc2"))
text = '[game]\nid = "TEST-00001"\ndiscs = [' + ", ".join(json.dumps(Path(d).as_posix()) for d in discs) + ']\n'
(root / "game.toml").write_text(text, encoding="utf-8")
record("write")
"""

CLI_SCRIPT = r"""
import json
from pathlib import Path
import sys
with (Path.cwd() / "record.jsonl").open("a", encoding="utf-8") as f:
    f.write(json.dumps({"event": "generate", "argv": sys.argv[1:]}) + "\n")
"""

GENERIC_UPDATE_SCRIPT = r"""
import json
from pathlib import Path
import sys
with (Path.cwd() / "record.jsonl").open("a", encoding="utf-8") as f:
    f.write(json.dumps({"event": "generic_update", "argv": sys.argv[1:]}) + "\n")
"""


def find_recomp_ui() -> Path | None:
    env = os.environ.get("RECOMP_UI_ROOT")
    candidates = ([Path(env)] if env else []) + [ROOT.parent / "recomp-ui", ROOT / "recomp-ui"]
    for candidate in candidates:
        if (candidate / "src" / "recomp_launcher.h").is_file():
            return candidate
    return None


def main() -> int:
    failures = 0

    def check(ok: bool, why: str, detail: object = "") -> None:
        nonlocal failures
        print(("ok: " if ok else "FAIL: ") + why)
        if not ok and detail:
            print("  " + str(detail))
        failures += not ok

    ui = find_recomp_ui()
    cc = os.environ.get("CC") or shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if ui is None or cc is None:
        print("SKIP: " + ("recomp-ui not found" if ui is None else "no C compiler"))
        return SKIPPED

    with tempfile.TemporaryDirectory() as tmp_name:
        tmp = Path(tmp_name)
        probe_c = tmp / "probe.c"
        probe_c.write_text(PROBE, encoding="utf-8")
        exe = tmp / ("probe.exe" if os.name == "nt" else "probe")
        build = subprocess.run(
            [cc, "-std=gnu11", "-o", str(exe), str(probe_c),
             "-DPSX_HAS_SETUP_WIZARD=1", '-DPSX_SETUP_BIOS_STEMS="SCPH1001"',
             '-DPSX_SETUP_FRAMEWORK_REL="psxrecomp"',
             "-I", str(ROOT / "host"), "-I", str(ROOT / "runtime" / "include"),
             "-I", str(ui / "src"), "-I", str(ui / "src" / "common")],
            capture_output=True, text=True, encoding="utf-8", errors="replace")
        if build.returncode != 0:
            print("FAIL: could not build probe\n" + build.stderr[-4000:])
            return 1

        def project(case: str, mode: str = "good", script: bool = True,
                    existing: bool = False) -> tuple[Path, Path, Path, Path]:
            proj = tmp / f"{case} [spaces] with brackets"
            (proj / "psxrecomp" / "tools" / "new_project_layout").mkdir(parents=True)
            (proj / "scripts").mkdir()
            (proj / "psxrecomp" / "psxrecomp_cli.py").write_text(CLI_SCRIPT, encoding="utf-8")
            (proj / "psxrecomp" / "tools" / "new_project_layout" / "update_disc_set.py").write_text(
                GENERIC_UPDATE_SCRIPT, encoding="utf-8")
            if script:
                (proj / "scripts" / "check_discs.py").write_text(DISC_SCRIPT, encoding="utf-8")
            disc1 = proj / "Example (Disc 1).cue"
            disc2 = proj / "Example (Disc 2).cue"
            bios = proj / "bios.bin"
            disc1.write_bytes(b"disc one")
            disc2.write_bytes(b"disc two")
            bios.write_bytes(b"bios")
            toml = '[game]\nid = "TEST-00001"\n'
            if existing:
                toml += 'discs = ["placeholder"]\n'
            (proj / "game.toml").write_text(toml, encoding="utf-8")
            (proj / "control.json").write_text(json.dumps({"mode": mode}), encoding="utf-8")
            return proj, disc1, disc2, bios

        def run(proj: Path, mode: str = "scripted", action: str = "prepare",
                disc1: Path | str = "-", disc2: Path | str = "-",
                answer: str = "yes", bad_python: bool = False) -> subprocess.CompletedProcess:
            python = sys.executable
            if bad_python:
                python = str(proj / "bad-python")
                Path(python).write_bytes(b"not an executable")
            # Keep the real Windows unextracted-ZIP preflight active, but do
            # not make this fixture look like a game launched from that ZIP.
            tool_tmp = tmp / "separate tool temp"
            tool_tmp.mkdir(exist_ok=True)
            env = dict(os.environ, PROBE_PROJECT_ROOT=str(proj), RETCOMM_PYTHON=python,
                       PYTHON=python, TMP=str(tool_tmp), TEMP=str(tool_tmp))
            return subprocess.run(
                [str(exe), str(proj), mode, action, str(disc1), str(disc2), answer],
                cwd=proj, env=env, capture_output=True, text=True,
                encoding="utf-8", errors="replace", timeout=30)

        def records(proj: Path) -> list[dict]:
            path = proj / "record.jsonl"
            return [json.loads(line) for line in path.read_text(encoding="utf-8").splitlines()] if path.is_file() else []

        def cfg_lines(proj: Path) -> tuple[str, str]:
            def read(name: str) -> str:
                path = proj / name
                return path.read_text(encoding="utf-8").replace("\r\n", "\n") if path.is_file() else "<missing>"
            return read("disc.cfg"), read("bios.cfg")

        # 1: a new kit receives the configured rows and their exact hints.
        proj, d1, d2, _ = project("case 01")
        got = run(proj, action="apply")
        check("DISCS=2" in got.stdout
              and "ROW=1||Example (Disc 1).cue (with its .bin)" in got.stdout
              and "ROW=2||Example (Disc 2).cue (with its .bin)" in got.stdout,
              "1: a fresh kit gets two rows with the load-bearing hints", got.stdout + got.stderr)
        check(not records(proj), "1: showing the roster runs no script")

        # 2: an existing game.toml roster wins over the fallback rows.
        proj, d1, d2, _ = project("case 02", existing=True)
        # Write real paths after the fixture exists, with no TOML backslash
        # escapes for the host's deliberately minimal single-key parser.
        (proj / "game.toml").write_text(
            '[game]\nid = "TEST-00001"\ndiscs = ['
            + ", ".join(json.dumps(p.resolve().as_posix()) for p in (d1, d2)) + "]\n", encoding="utf-8")
        got = run(proj, action="apply")
        check("DISCS=2" in got.stdout and d1.resolve().as_posix() in got.stdout
              and d2.resolve().as_posix() in got.stdout and "(with its .bin)" not in got.stdout,
              "2: game.toml supplies the rows when it already lists two discs", got.stdout)

        # 3 + 11: explicit discs are checked and recorded once, then Generate
        # gets Disc 1. The sidecars keep the traditional one-line Disc 1 cache.
        proj, d1, d2, bios = project("case 03 and 11")
        original = (proj / "game.toml").read_bytes()
        got = run(proj, disc1=d1, disc2=d2)
        events = records(proj)
        disc_cfg, bios_cfg = cfg_lines(proj)
        check("PREPARE=1" in got.stdout and [e["event"] for e in events] == ["script", "write", "generate"],
              "11: the script records the set once before Generate", (got.stdout, events))
        generate = next((e for e in events if e["event"] == "generate"), {"argv": []})
        check("--disc" in generate["argv"]
              and generate["argv"][generate["argv"].index("--disc") + 1] == str(d1.resolve()),
              "11: Generate receives Disc 1 only", events)
        check(disc_cfg == str(d1.resolve()) + "\n" and bios_cfg == str(bios.resolve()) + "\n",
              "3: disc.cfg has only Disc 1 and bios.cfg is unchanged in form", (disc_cfg, bios_cfg))
        check(original != (proj / "game.toml").read_bytes()
              and [e["event"] for e in events].count("write") == 1
              and not any(e["event"] == "generic_update" for e in events),
              "11: only the title script writes game.toml", events)

        # 4: an empty Disc 1 row stops before either script or Generate.
        proj, d1, d2, _ = project("case 04")
        original = (proj / "game.toml").read_bytes()
        got = run(proj, disc2=d2)
        check("PREPARE=0" in got.stdout
              and "ERR=Pick your Disc 1 image (.cue) in the Disc 1 row first." in got.stdout
              and not records(proj) and (proj / "game.toml").read_bytes() == original,
              "4: no Disc 1 stops with the existing message", got.stdout)

        # 5: an empty Disc 2 row first discovers a neighboring image.
        proj, d1, d2, _ = project("case 05")
        control = json.loads((proj / "control.json").read_text(encoding="utf-8"))
        control["find_disc2"] = str(d2.resolve())
        (proj / "control.json").write_text(json.dumps(control), encoding="utf-8")
        got = run(proj, disc1=d1)
        events = records(proj)
        script = next((e for e in events if e["event"] == "script"), {"argv": []})
        check([e["event"] for e in events] == ["find", "script", "write", "generate"]
              and "--find-disc2" in events[0]["argv"] and "--disc2" in script["argv"]
              and script["argv"][script["argv"].index("--disc2") + 1] == str(d2.resolve()),
              "5: discovery feeds the found Disc 2 to the checked recording call", (got.stdout, events))

        if os.name == "nt":
            # 6, No: the replaceable prompt stops before recording/Generate.
            proj, d1, d2, _ = project("case 06 no")
            original = (proj / "game.toml").read_bytes()
            got = run(proj, disc1=d1, answer="no")
            check("ASKED=1" in got.stdout and "PROMPT_TITLE=Probe setup" in got.stdout
                  and "PROMPT=Missing Disc 2. Continue with Disc 1?" in got.stdout
                  and "ERR=Pick Disc 2, then Generate again." in got.stdout
                  and [e["event"] for e in records(proj)] == ["find"]
                  and (proj / "game.toml").read_bytes() == original,
                  "6: answering No keeps the existing stop behavior", got.stdout)

        # 6 Yes on Windows; 7 automatic continuation on other systems.
        proj, d1, d2, _ = project("case 06 yes and 07")
        got = run(proj, disc1=d1, answer="yes")
        events = records(proj)
        asked = "ASKED=1" if os.name == "nt" else "ASKED=0"
        check(asked in got.stdout and "PREPARE=1" in got.stdout
              and "PROGRESS=WARNING: building with Disc 1 only (no Disc 2)." in got.stdout
              and [e["event"] for e in events] == ["find", "script", "write", "generate"]
              and "--disc2" not in events[1]["argv"],
              "6/7: missing Disc 2 builds Disc 1 only with the warning", (got.stdout, events))

        # 8: a wrong dump stops before Generate and cannot touch game.toml.
        proj, d1, d2, _ = project("case 08", mode="wrong")
        original = (proj / "game.toml").read_bytes()
        got = run(proj, disc1=d1, disc2=d2)
        check("PREPARE=0" in got.stdout and f"Wrong Disc 2: {d2.name}" in got.stdout
              and "Nothing was changed. Details: " in got.stdout
              and "setup_discs.log" in got.stdout and not any(e["event"] == "generate" for e in records(proj))
              and (proj / "game.toml").read_bytes() == original,
              "8: a wrong Disc 2 names the file and log and stops before Generate", got.stdout)

        if os.name == "nt":
            # 9: an existing but non-executable Python makes CreateProcess fail.
            proj, d1, d2, _ = project("case 09")
            got = run(proj, mode="badpython", disc1=d1, bad_python=True)
            check("PREPARE=0" in got.stdout
                  and "ERR=Python could not be started to check the discs. Install the build tools (page 1 of this setup) and try again." in got.stdout
                  and not records(proj),
                  "9: Python failing to start keeps the existing message", got.stdout + got.stderr)

        # 10: no script means ordinary one-disc Generate, not generic set update.
        proj, d1, d2, _ = project("case 10", script=False)
        original = (proj / "game.toml").read_bytes()
        got = run(proj, disc1=d1, disc2=d2)
        events = records(proj)
        check("PREPARE=1" in got.stdout and [e["event"] for e in events] == ["generate"]
              and (proj / "game.toml").read_bytes() == original,
              "10: a missing script falls back to normal one-disc Generate", (got.stdout, events))

        # No optional fields: the old one-disc surface and Generate path remain.
        proj, d1, d2, _ = project("plain game")
        got = run(proj, mode="plain", disc1=d1)
        check("DISCS=0\nPERSIST_SET=0" in got.stdout and "PREPARE=1" in got.stdout
              and [e["event"] for e in records(proj)] == ["generate"],
              "a game with no new fields sees the old one-disc behavior", got.stdout)

        # A second apply in the same process keeps the located discs: a title
        # without a script still gets its set recorded before Generate.
        for mode, want in (("plain", ["generic_update", "generate"]),
                           ("scripted", ["script", "write", "generate"])):
            proj, d1, d2, _ = project("applied twice " + mode, existing=True)
            (proj / "game.toml").write_text(
                '[game]\nid = "TEST-00001"\ndiscs = ["Example (Disc 1).cue", "Example (Disc 2).cue"]\n',
                encoding="utf-8")
            got = run(proj, mode=mode, action="reapply", disc1=d1, disc2=d2)
            events = records(proj)
            check("PREPARE=1" in got.stdout and [e["event"] for e in events] == want
                  and any(str(d2.resolve()) in e["argv"] for e in events),
                  f"a second apply keeps the located discs ({mode})", (got.stdout, events))

        # Overlong configured paths are rejected before any truncated command.
        proj, d1, d2, _ = project("long path")
        got = run(proj, mode="long", disc1=d1, disc2=d2)
        check("PREPARE=0" in got.stdout and "ERR=The disc setup script path is too long." in got.stdout
              and not records(proj),
              "an overlong script path is refused rather than cut", got.stdout)

    if failures:
        print(f"{failures} check(s) failed")
        return 1
    print("PASS: scripted disc setup preserves the setup contract and plain titles")
    return 0


if __name__ == "__main__":
    sys.exit(main())
