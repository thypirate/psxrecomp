"""Isolated configure check: one fresh configure gives every compile rule the ccache launcher.

runtime.cmake adds the shared cores, libchdr and libwebp as soon as it is
included. A target copies CMAKE_<LANG>_COMPILER_LAUNCHER when it is added, so a
launcher chosen after those includes reached their objects only on a second
configure, and a fresh build directory compiled them without the cache.

The test configures a bare project that includes runtime.cmake (no game C, no
BIOS, no network: the dependency archives are vendored), with a stand-in
ccache found through RETCOMM_TOOLCHAIN_DIR, once in the default mode and once
in build-kit seed mode, and reads every C/C++ compile edge of build.ninja.
Nothing is built, so the stand-in is never run.
"""
import argparse
import os
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def compile_edges(build: Path):
    """Yield (output, has_launcher) for every C/C++ compile edge of build.ninja."""
    rules, rule = {}, None
    for line in (build / "CMakeFiles/rules.ninja").read_text(encoding="utf-8", errors="replace").splitlines():
        m = re.match(r"rule (\S+)", line)
        if m:
            rule = m.group(1)
            rules[rule] = ""
        elif rule and line.strip().startswith("command = "):
            rules[rule] = line.strip()[len("command = "):]
    lines = (build / "build.ninja").read_text(encoding="utf-8", errors="replace").splitlines()
    i = 0
    while i < len(lines):
        m = re.match(r"build (.+?):\s*((?:C|CXX)_COMPILER__\S+)", lines[i])
        i += 1
        if not m:
            continue
        launcher = ""
        while i < len(lines) and lines[i].startswith("  "):
            key, _, value = lines[i].strip().partition(" = ")
            if key == "LAUNCHER":
                launcher = value
            i += 1
        text = (launcher + " " + rules.get(m.group(2), "")).lower()
        yield m.group(1), "fake-ccache" in text.replace("\\", "/")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cmake", required=True)
    ap.add_argument("--cc", required=True)
    ap.add_argument("--cxx", required=True)
    ap.add_argument("--ninja", required=True)
    args = ap.parse_args()
    with tempfile.TemporaryDirectory(prefix="psx-ccl-") as temp:
        root = Path(temp)
        fake = root / "fake-ccache" / "bin"
        fake.mkdir(parents=True)
        stub = fake / ("ccache.exe" if os.name == "nt" else "ccache")
        stub.write_text("never run: configure only\n")
        stub.chmod(0o755)
        (root / "seed").mkdir()
        src = root / "src"
        src.mkdir()
        (src / "CMakeLists.txt").write_text(
            "cmake_minimum_required(VERSION 3.20)\n"
            "project(CcacheLauncher C CXX)\n"
            'include("' + (ROOT / "runtime/runtime.cmake").as_posix() + '")\n',
            encoding="utf-8")
        env = dict(os.environ, RETCOMM_TOOLCHAIN_DIR=str(fake.parent))
        seed = f"-DPSXRECOMP_CCACHE_SEED_DIR={(root / 'seed').as_posix()}"
        for mode, extra, marker in (("default", [], "psxrecomp: ccache enabled"),
                                    ("seed", [seed], "psxrecomp: ccache seed")):
            build = root / mode
            p = subprocess.run([str(a) for a in (
                args.cmake, "-S", src, "-B", build, "-G", "Ninja",
                f"-DCMAKE_MAKE_PROGRAM={args.ninja}", f"-DCMAKE_C_COMPILER={args.cc}",
                f"-DCMAKE_CXX_COMPILER={args.cxx}", "-DCMAKE_BUILD_TYPE=Release",
                "-DBUILD_TESTING=OFF", *extra)],
                capture_output=True, text=True, encoding="utf-8", errors="replace",
                timeout=600, env=env)
            if p.returncode != 0:
                raise AssertionError(f"{mode}: configure failed ({p.returncode})\n{p.stdout}\n{p.stderr}")
            if marker not in p.stdout:
                raise AssertionError(f"{mode}: no '{marker}' line: ccache mode not entered\n{p.stdout}")
            edges = list(compile_edges(build))
            missing = [out for out, has in edges if not has]
            early = [out for out, _ in edges
                     if any(k in out.replace("\\", "/") for k in ("shared-cores/", "psx_libchdr", "psx_libwebp"))]
            assert early, f"{mode}: no shared-core/libchdr/libwebp compile edges found; the test lost its subject"
            assert not missing, (f"{mode}: {len(missing)} of {len(edges)} compile edges have no launcher "
                                 f"after one fresh configure, e.g. {missing[:3]}")
            print(f"{mode}: {len(edges)} compile edges, all with the launcher ({len(early)} from early dependencies)")
    print("PASS: one fresh configure gives every compile edge the ccache launcher (default and seed mode)")


if __name__ == "__main__":
    main()
