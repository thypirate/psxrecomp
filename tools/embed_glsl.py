import argparse
import sys
from pathlib import Path


def escape_line(line):
    return '"' + line.rstrip("\r\n").replace("\\", "\\\\").replace('"', '\\"') + '\\n"'


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    source = root / "runtime" / "shaders" / "shared" / "psx_dither.glsl"
    header = root / "runtime" / "shaders" / "shared" / "psx_dither.h"
    lines = source.read_text(encoding="utf-8").splitlines()
    text = "#ifndef PSX_DITHER_BODY_H\n#define PSX_DITHER_BODY_H\n#define PSX_DITHER_BODY \\\n"
    text += " \\\n".join(escape_line(line) for line in lines)
    text += "\n#endif\n"
    if args.check:
        old = header.read_text(encoding="utf-8") if header.exists() else ""
        return 1 if old.replace("\r\n", "\n") != text else 0
    header.write_text(text, encoding="utf-8", newline="\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
