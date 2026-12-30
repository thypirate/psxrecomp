#!/usr/bin/env python3
"""atoi of the vendored OpenBIOS image must stop where the retail kernel stops.

Runs atoi and strtol straight from bios/openbios.bin in a small R3000
interpreter. The pinned upstream build took the letters a-t for decimal digits
(see tools/patch_openbios_strtol.py), and a game whose data file has
"12s5" then read 1285. The image and its pins are checked too: every copy of the hash
must name the image that is committed.
"""
import hashlib
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
ATOI, STRTOL = 0xBFC05C00, 0xBFC086E8
TEXT, ENDPTR, STACK, RETURN = 0x80010000, 0x80012000, 0x801FF000, 0xDEAD0000
MASK = 0xFFFFFFFF


def signed(value):
    return value - (1 << 32) if value & 0x80000000 else value


class Machine:
    """The integer subset that the two leaf functions use. Unknown opcodes raise."""

    def __init__(self, rom):
        self.rom = rom
        self.ram = bytearray(0x200000)
        # strtol stores errno through the pointer at 0x4B88.
        self.store(0x4B88, 0x4C80, 4)

    def place(self, address):
        phys = address & 0x1FFFFFFF
        if phys < 0x200000:
            return self.ram, phys
        if 0x1FC00000 <= phys < 0x1FC80000:
            return self.rom, phys - 0x1FC00000
        raise ValueError(f"address {address:#010x}")

    def load(self, address, size):
        memory, at = self.place(address)
        return int.from_bytes(memory[at:at + size], "little")

    def store(self, address, value, size):
        memory, at = self.place(address)
        memory[at:at + size] = (value & ((1 << 8 * size) - 1)).to_bytes(size, "little")

    def call(self, entry, *args):
        r = [0] * 32
        r[4:4 + len(args)] = args
        r[29], r[31] = STACK, RETURN
        lo, pc, following, pending = 0, entry, entry + 4, None
        for _ in range(100000):
            if pc == RETURN:
                if pending:
                    r[pending[0]] = pending[1]
                return signed(r[2])
            word = self.load(pc, 4)
            op, funct = word >> 26, word & 63
            rs, rt, rd = word >> 21 & 31, word >> 16 & 31, word >> 11 & 31
            shift, imm = word >> 6 & 31, word & 0xFFFF
            simm = imm - 0x10000 if imm & 0x8000 else imm
            a, b, target, result, loaded = r[rs], r[rt], following + 4, None, None
            if op == 0:
                if funct == 0:
                    result = rd, b << shift
                elif funct == 3:
                    result = rd, signed(b) >> shift
                elif funct == 8:
                    target = a
                elif funct == 18:
                    result = rd, lo
                elif funct == 24:
                    lo = signed(a) * signed(b) & MASK
                elif funct == 33:
                    result = rd, a + b
                elif funct == 35:
                    result = rd, a - b
                elif funct == 36:
                    result = rd, a & b
                elif funct == 37:
                    result = rd, a | b
                elif funct == 42:
                    result = rd, int(signed(a) < signed(b))
                elif funct == 43:
                    result = rd, int(a < b)
                else:
                    raise ValueError(f"funct {funct} at {pc:#010x}")
            elif op == 2:
                target = (following & 0xF0000000) | (word & 0x3FFFFFF) << 2
            elif op == 4:
                target = following + simm * 4 if a == b else target
            elif op == 5:
                target = following + simm * 4 if a != b else target
            elif op == 9:
                result = rt, a + simm
            elif op == 11:
                result = rt, int(a < (simm & MASK))
            elif op == 12:
                result = rt, a & imm
            elif op == 13:
                result = rt, a | imm
            elif op == 14:
                result = rt, a ^ imm
            elif op == 15:
                result = rt, imm << 16
            elif op == 32:
                value = self.load((a + simm) & MASK, 1)
                loaded = rt, (value - 256 if value & 128 else value) & MASK
            elif op == 35:
                loaded = rt, self.load((a + simm) & MASK, 4)
            elif op == 43:
                self.store((a + simm) & MASK, b, 4)
            else:
                raise ValueError(f"opcode {op} at {pc:#010x}")
            if pending and pending[0]:
                r[pending[0]] = pending[1]
            pending = loaded
            if result and result[0]:
                r[result[0]] = result[1] & MASK
            pc, following = following, target & MASK
        raise RuntimeError("no return")

    def text(self, value):
        self.ram[0x10000:0x10000 + len(value) + 1] = value + b"\0"
        return TEXT


def main():
    rom = (ROOT / "bios" / "openbios.bin").read_bytes()
    machine = Machine(rom)
    failures = []

    def expect(name, got, wanted):
        if got != wanted:
            failures.append(f"{name}: got {got}, expected {wanted}")

    # A number stops at the first character that is no decimal digit.
    for char in range(1, 256):
        if not 0x30 <= char <= 0x39:
            text = b"12" + bytes([char]) + b"3"
            expect(f"atoi({text!r})", machine.call(ATOI, machine.text(text)), 12)
    for text, wanted in ((b"0", 0), (b"895457637", 895457637), (b" -7,3", -7), (b"\t9", 9),
                         (b"-32768", -32768), (b"", 0), (b"abc", 0), (b"T5", 0),
                         (b"0x10", 0), (b"007", 7)):
        expect(f"atoi({text!r})", machine.call(ATOI, machine.text(text)), wanted)

    # Letters are digits where the base has them, in both cases.
    for text, base, wanted in ((b"ff", 16, 255), (b"FF", 16, 255), (b"1g", 16, 1), (b"a", 10, 0),
                               (b"z", 36, 35), (b"Z", 36, 35), (b"777", 8, 511), (b"8", 8, 0),
                               (b"-1A", 16, -26), (b"0x1f", 0, 31), (b"010", 0, 8), (b"12", 0, 12)):
        got = machine.call(STRTOL, machine.text(text), ENDPTR, base)
        expect(f"strtol({text!r}, {base})", got, wanted)

    # Every pin names the committed image.
    digest = hashlib.sha256(rom).hexdigest()
    pin = re.compile(r"(?:sha256\s*=\s*\"|BIOS SHA256: )([0-9a-f]{64})")
    for path in ("bios/OpenBIOS.toml", "overlay_toolchain/bios/OpenBIOS.toml",
                 "cmake/psx_openbios_read_job.cmake", "generated/OpenBIOS_full.c",
                 "generated/OpenBIOS_dispatch.c", "runtime/tests/test_openbios_read_job.py"):
        found = pin.search((ROOT / path).read_text(encoding="utf-8"))
        expect(f"pin in {path}", found and found.group(1), digest)

    for line in failures[:20]:
        print(f"FAIL: {line}", file=sys.stderr)
    if failures:
        print(f"{len(failures)} failures", file=sys.stderr)
        return 1
    print("openbios strtol: ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
