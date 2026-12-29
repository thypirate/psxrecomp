#!/usr/bin/env python3
"""Generate seeded random renderer recordings and replay them.

Each recording (gpu_render_record.h format, no closing snapshot) starts from
random VRAM and a random high-resolution mirror, then mixes every recorded
renderer call: state, all primitive types, fills, copies, transfers, reads and
display decodes. gr_replay replays each twice and must find the passes
identical on every op.
"""

import argparse
from pathlib import Path
import random
import struct
import subprocess
import sys

VRAM_W, VRAM_H = 1024, 512
OPS = {name: index for index, name in enumerate(
    "END SET_SCALE SET_TEXTURE_FILTER SET_SEMI SET_MASK SET_TEXWIN SET_COLOR_MOD "
    "SET_PRECISE SET_PERSPECTIVE FILL COPY FLAT_TRI GOURAUD_TRI TEX_TRI "
    "SHADED_TEX_TRI FLAT_RECT TEX_RECT TEX_RECT_SCALED LINE SHADED_LINE "
    "RENDER_DISPLAY RENDER_DISPLAY_HIRES VRAM_WRITE VRAM_READ TRANSFER_IN "
    "TRANSFER_OUT SET_DRAW_AREA GET_DRAW_AREA SET_DRAW_OFFSET "
    "UNSUPPORTED WIDE_CONFIGURE WIDE_SET_VIEW WIDE_SET_TARGET "
    "WIDE_DISABLE_TARGET".split())}

# SwStateHeader in gpu_sw_renderer.c.
HEADER = struct.Struct("<8s5i2i4i4B3BB4ii3i3ii3f4i4i")


def state(rng, scale):
    header = HEADER.pack(
        b"PSXSWS1\0", scale, 0, 0, VRAM_W - 1, VRAM_H - 1, 0, 0,
        0, 0, 0, 0,
        0, 0, 0, 0, 128, 128, 128, 0,
        0, 0, 0, 0,
        0, 0, 0, 0, 0, 0, 0,
        0, 1.0, 1.0, 1.0,
        0, 0, 255, 255,
        0, 0, 0, 0)
    pixels = VRAM_W * VRAM_H * (1 + (scale * scale if scale > 1 else 0))
    return header + rng.randbytes(pixels * 2)


class Recording:
    def __init__(self, rng):
        self.rng = rng
        self.data = bytearray()

    def op(self, name, *ints):
        self.data += bytes([OPS[name]]) + struct.pack(f"<{len(ints)}i", *ints)

    def coord(self):
        return self.rng.randint(-48, 420)

    def color(self):
        return self.rng.getrandbits(16)

    def texture(self):
        rng = self.rng
        texpage = rng.getrandbits(7) | (rng.randint(0, 2) << 7)
        return rng.randrange(0, VRAM_W, 16), rng.randrange(VRAM_H), texpage


def recording(seed):
    rng = random.Random(seed)
    scale = rng.choice((1, 2, 4))
    out = Recording(rng)
    out.data += b"PSXGRR1\0" + struct.pack("<I", 1)
    opening = state(rng, scale)
    out.data += struct.pack("<I", len(opening)) + opening
    for _ in range(rng.randint(150, 400)):
        kind = rng.randrange(26)
        c = out.coord
        if kind == 0:
            out.op("SET_SEMI", rng.getrandbits(1), rng.randrange(4))
        elif kind == 1:
            out.op("SET_MASK", rng.getrandbits(1), rng.getrandbits(1))
        elif kind == 2:
            out.op("SET_TEXWIN", rng.choice((0, rng.getrandbits(20))))
        elif kind == 3:
            out.op("SET_COLOR_MOD", rng.randrange(256), rng.randrange(256),
                   rng.randrange(256), rng.getrandbits(1))
        elif kind == 4:
            x1, x2 = sorted(rng.randrange(VRAM_W) for _ in range(2))
            y1, y2 = sorted(rng.randrange(VRAM_H) for _ in range(2))
            out.op("SET_DRAW_AREA", x1, y1, x2, y2)
        elif kind == 5:
            out.op("SET_DRAW_OFFSET", rng.randint(-64, 64), rng.randint(-64, 64))
        elif kind == 6:
            out.op("SET_TEXTURE_FILTER", int(rng.random() < 0.2))
        elif kind == 7:
            out.op("SET_PRECISE", rng.getrandbits(1),
                   *(rng.randint(-48 << 16, 420 << 16) for _ in range(6)))
        elif kind == 8:
            out.data += bytes([OPS["SET_PERSPECTIVE"]]) + struct.pack(
                "<i3f", rng.getrandbits(1), *(rng.uniform(0.05, 2.0) for _ in range(3)))
        elif kind == 9:
            out.op("FILL", rng.randrange(VRAM_W), rng.randrange(VRAM_H),
                   rng.randint(0, 96), rng.randint(0, 96), out.color())
        elif kind == 10:
            out.op("COPY", rng.randrange(VRAM_W), rng.randrange(VRAM_H),
                   rng.randrange(VRAM_W), rng.randrange(VRAM_H),
                   rng.randint(0, 64), rng.randint(0, 64))
        elif kind in (11, 12, 13):
            out.op("FLAT_TRI", c(), c(), c(), c(), c(), c(), out.color())
        elif kind in (14, 15):
            out.op("GOURAUD_TRI", c(), c(), out.color(), c(), c(), out.color(),
                   c(), c(), out.color())
        elif kind == 16:
            uv = [rng.randrange(256) for _ in range(6)]
            out.op("TEX_TRI", c(), c(), uv[0], uv[1], c(), c(), uv[2], uv[3],
                   c(), c(), uv[4], uv[5], *out.texture())
        elif kind == 17:
            vertices = []
            for _ in range(3):
                vertices += [c(), c(), rng.randrange(256), rng.randrange(256),
                             rng.getrandbits(24)]
            out.op("SHADED_TEX_TRI", *vertices, *out.texture(), rng.getrandbits(1))
        elif kind in (18, 19, 20):
            out.op("FLAT_RECT", c(), c(), rng.randint(0, 128), rng.randint(0, 128),
                   out.color())
        elif kind == 21:
            size = rng.choice((1, 8, 16, rng.randint(1, 64)))
            out.op("TEX_RECT", c(), c(), size, size, rng.randrange(256),
                   rng.randrange(256), *out.texture())
        elif kind == 22:
            out.op("TEX_RECT_SCALED", c(), c(), rng.randint(1, 96), rng.randint(1, 96),
                   rng.randrange(256), rng.randrange(256), rng.randrange(256),
                   rng.randrange(256), *out.texture())
        elif kind == 23:
            if rng.getrandbits(1):
                out.op("LINE", c(), c(), c(), c(), out.color())
            else:
                out.op("SHADED_LINE", c(), c(), out.color(), c(), c(), out.color())
        elif kind == 24:
            w, h = rng.randint(1, 48), rng.randint(1, 48)
            x, y = rng.randrange(VRAM_W - w), rng.randrange(VRAM_H - h)
            out.op("TRANSFER_IN", x, y, w, h)
            out.data += rng.randbytes(w * h * 2)
        elif kind == 25:
            # Reads compare the two rasterizers, so the recorded values only
            # need the right size; CPU replay reports them as differences.
            choice = rng.randrange(6)
            if choice == 0:
                width, height = rng.choice(((320, 240), (256, 240), (640, 480)))
                hires = rng.getrandbits(1)
                pitch = width * 4 * (scale if hires else 1)
                out.op("RENDER_DISPLAY_HIRES" if hires else "RENDER_DISPLAY", pitch,
                       rng.randrange(0, VRAM_W - width + 1, 8),
                       rng.randrange(0, VRAM_H - height + 1), width, height, -1)
            elif choice in (1, 2):
                out.op("VRAM_WRITE", rng.randrange(VRAM_W), rng.randrange(VRAM_H),
                       out.color())
            elif choice == 3:
                out.op("VRAM_READ", rng.randrange(VRAM_W), rng.randrange(VRAM_H), 0)
            elif choice == 4:
                w, h = rng.randint(1, 32), rng.randint(1, 32)
                out.op("TRANSFER_OUT", rng.randrange(VRAM_W - w), rng.randrange(VRAM_H - h),
                       w, h)
                out.data += bytes(w * h * 2)
            else:
                out.op("GET_DRAW_AREA", 0, 0, 0, 0)
    out.data += bytes([OPS["END"]]) + struct.pack("<I", 0)
    return bytes(out.data)


def parity_recording(seed: int) -> bytes:
    rng = random.Random(seed)
    out = Recording(rng)
    out.data += b"PSXGRR1\0" + struct.pack("<I", 1)
    opening = state(rng, 1)
    opening = opening[:HEADER.size] + bytes(VRAM_W * VRAM_H * 2)
    out.data += struct.pack("<I", len(opening)) + opening

    op = out.op

    def upload(x, y, width, words):
        op("TRANSFER_IN", x, y, width, len(words) // width)
        out.data.extend(struct.pack(f"<{len(words)}H", *words))

    # One page per depth. Repeat a 16-colour strip with transparent,
    # opaque and semi-transparent samples, shifted on successive rows.
    depth = seed - 1
    page = (depth << 7) | 12 | 16  # (768, 256)
    palette = [0] + [i * 1103 | ((i & 1) << 15) for i in range(1, 16)]
    indices = [(x + y) % 16 for y in range(32) for x in range(32)]
    if depth < 2:
        bits = 4 << depth
        pack = 16 // bits
        upload(768, 256, 32 // pack,
               [sum(indices[i + j] << (bits * j) for j in range(pack))
                for i in range(0, len(indices), pack)])
        upload(0, 480, 16, palette)
    else:
        upload(768, 256, 32, [palette[i] for i in indices])

    def sprite(x, y, tp=page):
        op("TEX_RECT", x, y, 32, 32, 0, 0, 0, 480, tp)

    op("FILL", 0, 0, 704, 160, 0x4210)
    op("SET_COLOR_MOD", 128, 128, 128, 1)
    sprite(0, 0)
    if depth < 2:
        upload(0, 480, 16, [0] + palette[:0:-1])
        sprite(40, 0)
    op("SET_TEXWIN", 1 | (1 << 10))
    sprite(80, 0)
    op("SET_TEXWIN", 0)
    op("SET_COLOR_MOD", 64, 128, 192, 0)
    sprite(120, 0)
    op("TEX_TRI", 160, 0, 0, 0, 192, 0, 31, 0, 160, 32, 0, 31, 0, 480, page)
    op("SHADED_TEX_TRI", 200, 0, 0, 0, 0x4080ff,
       232, 0, 31, 0, 0xff8040, 200, 32, 0, 31, 0x808080, 0, 480, page, 0)
    op("SET_COLOR_MOD", 128, 128, 128, 1)
    op("FLAT_TRI", 240, 0, 280, 0, 260, 32, 0x7fff)
    op("GOURAUD_TRI", 520, 0, 31, 600, 0, 992, 560, 80, 31744)
    for mode in range(4):
        x = mode * 64
        op("SET_SEMI", 1, mode)
        op("FLAT_RECT", x, 40, 32, 32, 0x3dff)
        op("GOURAUD_TRI", x, 80, 31, x + 32, 80, 992, x, 112, 31744)
        sprite(x, 120)
    op("SET_SEMI", 0, 0)
    op("SET_MASK", 1, 0)
    op("FLAT_RECT", 608, 0, 16, 32, 31)
    op("SET_MASK", 0, 1)
    op("FLAT_RECT", 608, 0, 32, 32, 992)
    op("SET_MASK", 0, 0)
    op("SET_DRAW_AREA", 660, 8, 679, 31)
    # gpu.c applies offsets before submitting coordinates to the backend.
    dx, dy = 12, 4
    op("SET_DRAW_OFFSET", dx, dy)
    op("FLAT_RECT", 640 + dx, 0 + dy, 32, 32, 31744)
    op("SET_DRAW_OFFSET", 0, 0)
    op("SET_DRAW_AREA", 0, 0, 1023, 511)

    if seed == 1:
        op("LINE", 330, 20, 400, 80, 0x03ff)
        op("SHADED_LINE", 420, 20, 31, 500, 80, 31744)
        op("LINE", 32, 200, 96, 200, 31)
        op("LINE", 96, 210, 32, 210, 992)
        op("LINE", 130, 180, 145, 260, 31744)
        op("LINE", 180, 260, 165, 180, 31)
        op("LINE", 200, 200, 200, 200, 0x7fff)
    elif seed == 2:
        op("SHADED_LINE", 320, 160, 31, 420, 220, 0x7fff)
        op("LINE", 420, 300, 520, 380, 0x03ff)
        op("SHADED_LINE", 540, 300, 31, 640, 380, 31744)
    else:
        op("LINE", 20, 180, 180, 220, 0x7fff)
        op("SHADED_LINE", 820, 220, 31, 980, 300, 0x7fff)
        op("COPY", 768, 256, 640, 256, 32, 32)
        sprite(300, 180, 0x11a)
        op("GOURAUD_TRI", 512, 256, 31, 544, 256, 992, 512, 288, 31744)
        sprite(360, 180, 0x118)

    # Textured paths the shapes above leave out: vertical window, UV origin,
    # and the mask on sprites, copies and half-transparent triangles.
    op("FILL", 0, 400, 400, 72, 0x4210)
    op("SET_TEXWIN", (1 << 5) | (1 << 15))
    sprite(0, 404)
    op("SET_TEXWIN", 0)
    op("TEX_RECT", 40, 404, 16, 16, 5, 2, 0, 480, page)
    op("SET_MASK", 1, 0)
    sprite(80, 404)
    # Transparent texels stay unmasked, so each checked draw is only partly kept.
    op("SET_MASK", 0, 1)
    op("COPY", 0, 404, 80, 404, 16, 32)
    sprite(96, 404)
    op("SET_SEMI", 1, 0)
    op("SET_MASK", 1, 1)
    op("TEX_TRI", 112, 404, 0, 0, 144, 404, 31, 0, 112, 436, 0, 31, 0, 480, page)
    op("SET_MASK", 0, 0)
    op("SET_SEMI", 0, 0)
    if depth == 1:
        # Every 8-bit index, through a full 256-colour palette.
        upload(832, 256, 8, [i | ((i + 1) << 8) for i in range(0, 256, 2)])
        upload(0, 481, 256, [i * 509 & 0xffff for i in range(256)])
        op("TEX_RECT", 240, 404, 16, 16, 0, 0, 0, 481, (1 << 7) | 13 | 16)
    out.data += bytes([OPS["END"]]) + struct.pack("<I", 0)
    return bytes(out.data)


def check_closing_snapshot(replay, directory):
    opening = state(random.Random(0), 1)
    prefix = b"PSXGRR1\0" + struct.pack("<II", 1, len(opening)) + opening
    empty = prefix + struct.pack("<BI", OPS["END"], 0)
    complete = prefix + struct.pack("<BI", OPS["END"], len(opening)) + opening
    cases = (
        ("complete", complete, [], 0),
        ("missing", empty, [], 1),
        ("synthetic", empty, ["--compare-only"], 0),
        ("trailing", complete + b"extra", [], 1),
    )
    for label, data, options, expected in cases:
        path = directory / f"closing-{label}.grr"
        path.write_bytes(data)
        result = subprocess.run([replay, *options, str(path)], capture_output=True, text=True)
        if result.returncode != expected:
            print(result.stdout + result.stderr, file=sys.stderr, end="")
            raise RuntimeError(f"{path.name}: expected exit {expected}, got {result.returncode}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--replay", required=True, help="gr_replay executable")
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--count", type=int, default=48)
    parser.add_argument("--seed", type=int, default=1)
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    check_closing_snapshot(args.replay, args.out)
    paths = []
    for index in range(args.count):
        path = args.out / f"random-{args.seed + index:04}.grr"
        path.write_bytes(recording(args.seed + index))
        paths.append(str(path))
    return subprocess.run([args.replay, "--compare-only", *paths]).returncode


if __name__ == "__main__":
    sys.exit(main())
