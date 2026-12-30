#!/usr/bin/env python3
"""Correct the letter digits of strtol in the vendored bios/openbios.bin.

The image links strtol from uC-sdk (libc/src/strto.c), which computes a letter
digit as `c -= 'a' + 10` where `c -= 'a' - 10` is meant. 'a' becomes -10, so
every letter up to 't' is below base 10 and counts as a digit. atoi("12s5") is
then 1285 and not 12, and atoi/atol/strtol differ from the retail kernel for
any number that is directly followed by a letter. Base 16 is wrong as well.

The fix changes two immediates and nothing else, so no address, symbol, seed or
copy window moves. Drop this script when the image is rebuilt from a uC-sdk
that has the fix, and update the pins.

    tools/patch_openbios_strtol.py [--check] [bios/openbios.bin]

Exit 0: the image is corrected. 1: --check found the unpatched image.
2: any other image (nothing is written).
"""
import argparse
import hashlib
import sys
from pathlib import Path

ORIGINAL_SHA256 = "fabe498fbf224e4721f12f31b6f5fe0659205e341dc4e5c5f91b9bd1a1011c57"
# ROM address, word of the pinned build, corrected word.
WORDS = (
    (0xBFC0886C, 0x2463FF95, 0x2463FFA9),  # addiu v1,v1,-107 -> -87  'a' - 10
    (0xBFC088D0, 0x2463FFB5, 0x2463FFC9),  # addiu v1,v1,-75  -> -55  'A' - 10
)
ROM_BASE = 0xBFC00000


def swap(image, old, new):
    """Return image with every word changed from column old to column new, or None."""
    out = bytearray(image)
    for row in WORDS:
        at = row[0] - ROM_BASE
        if out[at:at + 4] != row[old].to_bytes(4, "little"):
            return None
        out[at:at + 4] = row[new].to_bytes(4, "little")
    return bytes(out)


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("image", nargs="?", type=Path,
                        default=Path(__file__).resolve().parents[1] / "bios" / "openbios.bin")
    parser.add_argument("--check", action="store_true", help="report only, write nothing")
    args = parser.parse_args()
    image = args.image.read_bytes()
    if sha256(image) == ORIGINAL_SHA256:
        if args.check:
            print(f"unpatched: {args.image}")
            return 1
        image = swap(image, 1, 2)
        args.image.write_bytes(image)
        print(f"patched {args.image}: sha256 {sha256(image)}")
        return 0
    original = swap(image, 2, 1)
    if original is not None and sha256(original) == ORIGINAL_SHA256:
        print(f"already corrected: {args.image}: sha256 {sha256(image)}")
        return 0
    print(f"unknown image, not changed: {args.image}", file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main())
