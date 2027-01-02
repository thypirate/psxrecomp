#!/usr/bin/env python3
"""The setup host beside a translation pack (host/psx_translate_pack.h), Windows only.

Builds the real host translation unit into a stand-in setup program and puts it into a stand-in pack: engine/pack.json,
translate_game.py, and a python/python.exe that is a small program playing the translator. Checked:

  first start     the wizard gets one job with Cancel, no toolchain page and no BIOS step; nothing is handed over;
  the job         its progress arrives, then the finished game is named for the relaunch, in its own folder;
  later starts    go straight to the game, with the caller's arguments and the game's folder as the current one;
  another version the finished game of an older pack is translated again;
  a failure       the translator's sentence is shown as it is;
  Cancel          ends the translator and the programs it started, at once, and the next try works;
  --prepare       the same without a window: progress lines, wrong-input and exit 3 for a wrong disc.

The host runs in the closed environment of test_codegen_host_handover_launcher.py. Without recomp-ui, a C compiler or
Windows it says SKIP and exits 77.
"""

from __future__ import annotations

from pathlib import Path
import os
import shutil
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_codegen_host_handover_launcher import (  # noqa: E402
    HOST_C, PRODUCT, ROOT, SKIPPED, find_recomp_ui, host_environment, sandbox_leftovers)

SETUP = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "psxrecomp_codegen_host.h"
static RecompLauncherCGameInfo gi;
static char exe[1100];
int recomp_launcher_relaunch_exe(char* o, size_t c) { snprintf(o, c, "%s", exe); return exe[0] != 0; }
static void progress(void* ctx, float pct, const char* text) { (void)ctx; printf("P %.2f %s\n", pct, text ? text : ""); fflush(stdout); }
static DWORD WINAPI later(LPVOID ms) { Sleep((DWORD)(size_t)ms); gi.prepare_cancel(); return 0; }
static int translate(void) {
    char out[1100] = "", err[1024] = "";
    int ok = gi.prepare_with_progress("disc.cue", out, sizeof(out), err, sizeof(err), progress, NULL);
    printf("R %d out=%s err=%s\n", ok, out, err);
    fflush(stdout);
    return ok;
}
int main(int argc, char** argv) {
    PsxrecompCodegenHostConfig cfg;
    const char* mode = getenv("TEST_MODE");
    memset(&cfg, 0, sizeof(cfg));
    cfg.cmake_target = "psx-runtime";
    cfg.exe_basename = "Probe";
    psxrecomp_codegen_host_forward_if_built(&cfg, argc, argv);
    puts("NOT FORWARDED");
    gi.has_bios = 1;
    psxrecomp_codegen_host_apply(&gi, &cfg);
    printf("A setup=%d required=%d toolchain=%d nobios=%d cancel=%d relaunch=%d\n", gi.needs_setup,
           gi.prepare_required_before_continue, gi.setup_needs_toolchain, gi.prepare_without_bios,
           gi.prepare_cancel != NULL, gi.relaunch_after_rebuild);
    fflush(stdout);
    if (!mode) return 3;
    if (!strcmp(mode, "cancel")) {
        DWORD began = GetTickCount();
        CloseHandle(CreateThread(NULL, 0, later, (LPVOID)(size_t)1500, 0, NULL));
        translate();
        printf("T %lu\n", (unsigned long)(GetTickCount() - began));
        SetEnvironmentVariableA("FAKE", "ok");
    }
    if (!translate()) return 5;
    gi.rebuild_with_progress("disc.cue", exe, sizeof(exe), NULL, 0, progress, NULL);
    psxrecomp_codegen_host_relaunch_or_exit("D:\\discs\\disc.cue");
    return 6;
}
"""

# The translator: FAKE=ok writes the game, wrong = exit 3 with a sentence, hang = starts a second program and waits.
# The second program (FAKE=child) writes its heartbeat until it is ended.
TRANSLATOR = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
int main(int argc, char** argv) {
    const char* fake = getenv("FAKE");
    if (argc == 2 && !strcmp(argv[1], "child")) {
        for (;;) { FILE* f = fopen("heartbeat.txt", "ab"); if (f) { fputc('.', f); fclose(f); } Sleep(50); }
    }
    if (argc != 5 || !strstr(argv[1], "translate_game.py") || strcmp(argv[2], "--disc") || strcmp(argv[4], "--json-progress")) return 9;
    puts("{\"event\":\"phase\",\"phase\":\"compile\",\"pct\":0.43,\"message\":\"Translating the game code: 43%.\"}");
    fflush(stdout);
    if (!strcmp(fake, "wrong")) {
        puts("{\"event\":\"error\",\"message\":\"This is not the disc that this version needs.\",\"code\":3}");
        return 3;
    }
    if (!strcmp(fake, "hang")) {
        char cmd[1200]; STARTUPINFOA si; PROCESS_INFORMATION pi;
        memset(&si, 0, sizeof(si)); si.cb = sizeof(si);
        snprintf(cmd, sizeof(cmd), "\"%s\" child", argv[0]);
        CreateProcessA(NULL, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi);
        Sleep(60000);
        return 0;
    }
    CreateDirectoryA("game", NULL);
    CopyFileA("psx_game_version.txt", "game\\psx_game_version.txt", FALSE);
    return CopyFileA("product.bin", "game\\Probe.exe", FALSE) ? 0 : 8;
}
"""


def main() -> int:
    if os.name != "nt":
        print("SKIP: translation packs exist for Windows only")
        return SKIPPED
    ui = find_recomp_ui()
    cc = os.environ.get("CC") or shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if ui is None or cc is None:
        print("SKIP: no recomp-ui (RECOMP_UI_ROOT) or no C compiler")
        return SKIPPED
    if "RECOMP_LAUNCHER_HAS_PREPARE_CANCEL" not in (ui / "src" / "recomp_launcher.h").read_text(encoding="utf-8"):
        print("SKIP: this recomp-ui has no prepare_cancel")
        return SKIPPED
    fails = []

    def check(good, what, detail=""):
        print(("ok: " if good else "FAIL: ") + what + ("" if good else f"\n{detail}"))
        if not good:
            fails.append(what)

    with tempfile.TemporaryDirectory() as tmp_name:
        tmp = Path(tmp_name)
        include = ["-I", str(ROOT / "host"), "-I", str(ROOT / "runtime" / "include"), "-I", str(ui / "src"),
                   "-I", str(ui / "src" / "common")]
        for name, text, more in (("setup", SETUP, [str(HOST_C), "-DPSX_HAS_SETUP_WIZARD=1", *include]),
                                 ("product", PRODUCT, []), ("python", TRANSLATOR, [])):
            (tmp / f"{name}.c").write_text(text, encoding="utf-8")
            build = subprocess.run([cc, "-std=gnu11", "-o", str(tmp / f"{name}.exe"), str(tmp / f"{name}.c"), *more],
                                   capture_output=True, text=True, encoding="utf-8", errors="replace")
            if build.returncode:
                print(f"FAIL: could not build {name}\n{build.stderr[-3000:]}")
                return 1
        sandbox = tmp / "sandbox"

        def pack(name):
            root = tmp / name
            for folder in ("engine", "python"):
                (root / folder).mkdir(parents=True)
            (root / "engine" / "pack.json").write_text("{}", encoding="utf-8")
            (root / "translate_game.py").write_text("", encoding="utf-8")
            (root / "psx_game_version.txt").write_text("1.0.0\n", encoding="utf-8")
            (root / "disc.cue").write_text("", encoding="utf-8")
            shutil.copy2(tmp / "python.exe", root / "python" / "python.exe")
            shutil.copy2(tmp / "product.exe", root / "product.bin")
            shutil.copy2(tmp / "setup.exe", root / "Setup.exe")
            return root

        def start(root, *args, **variables):
            out = root / "args.txt"
            out.unlink(missing_ok=True)
            env = {**host_environment(sandbox), "HANDOVER_ARGS_OUT": str(out), **variables}
            r = subprocess.run([str(root / "Setup.exe"), *args], capture_output=True, text=True, encoding="utf-8",
                               errors="replace", env=env, cwd=str(root), timeout=60)
            got = None
            until = time.time() + (10 if r.returncode == 0 and "--prepare" not in args else 0)
            while time.time() < until and not got:
                if out.is_file() and out.read_text(encoding="utf-8"):
                    time.sleep(0.1)
                    got = out.read_text(encoding="utf-8").splitlines()
                time.sleep(0.05)
            return r, got

        root = pack("a pack (1)")
        r, got = start(root)
        check(r.returncode == 3 and "A setup=1 required=1 toolchain=0 nobios=1 cancel=1 relaunch=1" in r.stdout,
              "the first start opens the setup with one job", r.stdout + r.stderr)
        r, got = start(root, TEST_MODE="run", FAKE="ok")
        check("P 0.43 Translating the game code: 43%." in r.stdout and "R 1 out=disc.cue" in r.stdout,
              "the job reports progress and succeeds", r.stdout + r.stderr)
        check(got == ["started", "--launcher"], "the finished game starts", f"{got} {r.stdout}{r.stderr}")
        disc = root / "game" / "disc.cfg"
        check(disc.is_file() and disc.read_text(encoding="utf-8").strip() == r"D:\discs\disc.cue",
              "the game knows the disc")
        r, got = start(root, "--bios", "b i o s.bin")
        check(got == ["started", "--bios", "b i o s.bin", "--launcher"], "later starts go straight to the game", str(got))
        check(not (root / "disc.cfg").exists(), "the pack's own folder gets no settings")
        (root / "psx_game_version.txt").write_text("1.0.1\n", encoding="utf-8")
        r, got = start(root)
        check(r.returncode == 3 and got is None, "a newer pack translates again", r.stdout)

        root = pack("wrong")
        r, got = start(root, TEST_MODE="run", FAKE="wrong")
        check("R 0 out= err=This is not the disc that this version needs.\n" in r.stdout and r.returncode == 5,
              "a failure shows the translator's sentence", r.stdout)
        r, got = start(root, "--prepare", "--disc=disc.cue", "--input-id=d1", FAKE="wrong")
        check(r.returncode == 3 and "wrong-input d1 This is not the disc" in r.stdout, "--prepare names a wrong disc",
              f"{r.returncode} {r.stdout}")
        r, got = start(root, "--prepare", "--disc=disc.cue", FAKE="ok")
        check(r.returncode == 0 and "progress 0.430 Translating" in r.stdout and (root / "game" / "Probe.exe").is_file()
              and (root / "game" / "disc.cfg").is_file(), "--prepare makes the game", f"{r.returncode} {r.stdout}")

        root = pack("cancel")
        r, got = start(root, TEST_MODE="cancel", FAKE="hang")
        taken = [int(line[2:]) for line in r.stdout.splitlines() if line.startswith("T ")]
        check("R 0 out= err=Stopped." in r.stdout and taken and 1400 <= taken[0] < 4000, "Cancel ends the job at once",
              f"{r.stdout}")
        beat = root / "heartbeat.txt"
        size = beat.stat().st_size if beat.is_file() else -1
        time.sleep(0.5)
        check(size > 0 and beat.stat().st_size == size, "and the programs that the translator started", f"{size}")
        check("R 1 out=disc.cue" in r.stdout and got == ["started", "--launcher"], "the next try works", f"{r.stdout}{got}")

        left = sandbox_leftovers(sandbox)
        check(not left, "the toolchain and data folders stay empty", str(left[:10]))
    if fails:
        return 1
    print("PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
