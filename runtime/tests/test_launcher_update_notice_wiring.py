#!/usr/bin/env python3
"""Guard that the setup program does not ask GitHub for a newer release.

A kit or a translation package starts with the setup program, and that program
hands over to the finished game. Both read the same `[launcher] update_repo`,
and each keeps its own launcher-update.ini. So the first day had two questions
instead of one, and the setup dialog covered the line with the answer.

Three marks look right and are not. PSX_HAS_SETUP_WIZARD and
PSX_HAS_CODEGEN_SETUP_HOST may also be set for a finished game, and a setup
program may link OpenBIOS, so "no BIOS linked" misses it. What it never has is
game code, and runtime.cmake knows that. The value needs the launcher's
window, so it is checked in the source.
"""

from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[2]
MAIN = (ROOT / "runtime" / "src" / "main.cpp").read_text(encoding="utf-8")
CMAKE = (ROOT / "runtime" / "runtime.cmake").read_text(encoding="utf-8")

assert re.search(
    r"#if defined\(PSX_SETUP_PROGRAM\)\n(?:\s*/\*.*?\*/\n)?\s*gi->update_repo = nullptr;\n"
    r"#else\n\s*gi->update_repo = g_launcher_update_repo\.empty\(\) \? nullptr "
    r": g_launcher_update_repo\.c_str\(\);\n#endif",
    MAIN,
    re.S,
), "the setup program must get no repository, the finished game must get its own"
assert len(re.findall(r"update_repo\s*=[^=]", MAIN.replace("g_launcher_update_repo", ""))) == 2, (
    "nothing else may give the launcher a repository"
)

# The define belongs to the branch without game code, and to no other.
assert CMAKE.count("PSX_SETUP_PROGRAM=1") == 1, "one place marks the setup program"
branch = CMAKE.index("psxrecomp: setup host (no game C")
assert branch < CMAKE.index("PSX_SETUP_PROGRAM=1") < CMAKE.index("\n    endif()", branch), (
    "only a build without game code is a setup program"
)

print("launcher update notice wiring: PASS")
