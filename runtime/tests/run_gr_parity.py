#!/usr/bin/env python3
"""Decode and compare the three renderer parity scenes."""

import argparse
import json
import os
from pathlib import Path
import struct
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import gen_gr_random

MAGIC = b"PSXGRR1\0"
OPS = {
    "SET_SEMI": 2, "SET_MASK": 2, "SET_TEXWIN": 1, "SET_COLOR_MOD": 4,
    "SET_DRAW_AREA": 4, "SET_DRAW_OFFSET": 2, "FILL": 5, "COPY": 6,
    "FLAT_TRI": 7, "GOURAUD_TRI": 9, "TEX_TRI": 15,
    "SHADED_TEX_TRI": 19, "FLAT_RECT": 5, "TEX_RECT": 9,
    "LINE": 5, "SHADED_LINE": 6, "TRANSFER_IN": 4,
}
OP_IDS = gen_gr_random.OPS
ALLOWED_IDS = {OP_IDS[name] for name in OPS}
END_ID = OP_IDS["END"]


def in_vram(x, y, w=1, h=1):
    return x >= 0 and y >= 0 and w > 0 and h > 0 and x + w <= 1024 and y + h <= 512


def decode(data):
    if len(data) < 20:
        raise ValueError("cut-off file")
    if data[:8] != MAGIC:
        raise ValueError("bad header")
    version, state_size = struct.unpack_from("<II", data, 8)
    if version != 1:
        raise ValueError("bad version")
    pos = 16
    if state_size > len(data) - pos:
        raise ValueError("cut-off opening state")
    opening = data[pos:pos + state_size]
    pos += state_size
    if state_size != gen_gr_random.HEADER.size + 1024 * 512 * 2:
        raise ValueError("wrong opening state size")
    header = gen_gr_random.HEADER.pack(
        b"PSXSWS1\0", 1, 0, 0, 1023, 511, 0, 0,
        0, 0, 0, 0,
        0, 0, 0, 0, 128, 128, 128, 0,
        0, 0, 0, 0,
        0, 0, 0, 0, 0, 0, 0,
        0, 1.0, 1.0, 1.0,
        0, 0, 255, 255,
        0, 0, 0, 0)
    if opening[:gen_gr_random.HEADER.size] != header:
        raise ValueError("wrong opening state")
    if any(opening[gen_gr_random.HEADER.size:]):
        raise ValueError("opening VRAM is not zero")

    out = []
    while pos < len(data):
        code = data[pos]
        pos += 1
        if code not in OP_IDS.values():
            raise ValueError("unknown operation")
        if code == END_ID:
            if pos + 4 != len(data):
                raise ValueError(f"missing END or extra bytes: pos={pos}, size={len(data)}")
            if struct.unpack_from("<I", data, pos)[0] != 0:
                raise ValueError("END length is not zero")
            return out
        name = next(name for name, op_id in OP_IDS.items() if op_id == code)
        if code not in ALLOWED_IDS:
            raise ValueError("unknown operation")
        count = OPS[name]
        if pos + count * 4 > len(data):
            raise ValueError("cut-off operation")
        args = list(struct.unpack_from("<" + "i" * count, data, pos))
        pos += count * 4
        pixels = None
        if name == "TRANSFER_IN":
            x, y, w, h = args
            if not in_vram(x, y, w, h):
                raise ValueError("transfer outside VRAM")
            bytes_needed = w * h * 2
            if pos + bytes_needed > len(data):
                raise ValueError("cut-off transfer")
            pixels = data[pos:pos + bytes_needed]
            pos += bytes_needed
        elif name in ("FILL", "FLAT_RECT", "TEX_RECT"):
            x, y, w, h = args[:4]
            if not in_vram(x, y, w, h):
                raise ValueError("rectangle outside VRAM")
        elif name == "COPY":
            sx, sy, dx, dy, w, h = args
            if not in_vram(sx, sy, w, h) or not in_vram(dx, dy, w, h):
                raise ValueError("copy outside VRAM")
        elif name in ("FLAT_TRI", "GOURAUD_TRI", "TEX_TRI", "SHADED_TEX_TRI"):
            if name == "FLAT_TRI":
                pts = [(args[i], args[i + 1]) for i in (0, 2, 4)]
            elif name == "GOURAUD_TRI":
                pts = [(args[i], args[i + 1]) for i in (0, 3, 6)]
            elif name == "SHADED_TEX_TRI":
                pts = [(args[i], args[i + 1]) for i in (0, 5, 10)]
            else:
                pts = [(args[i], args[i + 1]) for i in (0, 4, 8)]
            if any(not (0 <= x < 1024 and 0 <= y < 512) for x, y in pts):
                raise ValueError("triangle outside VRAM")
        elif name in ("LINE", "SHADED_LINE"):
            if name == "LINE":
                xs, ys, xe, ye = args[:4]
            else:
                xs, ys, xe, ye = args[0], args[1], args[3], args[4]
            if not (0 <= xs < 1024 and 0 <= ys < 512 and
                    0 <= xe < 1024 and 0 <= ye < 512):
                raise ValueError("line outside VRAM")
        elif name == "SET_DRAW_AREA":
            x1, y1, x2, y2 = args
            if not (0 <= x1 <= x2 < 1024 and 0 <= y1 <= y2 < 512):
                raise ValueError("bad draw area")
        elif name == "SET_SEMI":
            if args[0] not in (0, 1) or args[1] not in range(4):
                raise ValueError("bad semi mode")
        elif name == "SET_MASK":
            if args[0] not in (0, 1) or args[1] not in (0, 1):
                raise ValueError("bad mask mode")
        out.append((name, args, pixels))
    raise ValueError("missing END")


def write_cases(path):
    path = Path(path)
    lines = [
        "#ifndef PSX_GR_PARITY_CASES_INC",
        "#define PSX_GR_PARITY_CASES_INC",
    ]
    cases = []
    for seed in (1, 2, 3):
        data = gen_gr_random.parity_recording(seed)
        ops = decode(data)
        arrays = []
        for index, (name, args, pixels) in enumerate(ops):
            if pixels is not None:
                values = struct.unpack_from("<" + "H" * (len(pixels) // 2), pixels)
                array_name = f"gr_seed{seed}_op{index}_pixels"
                lines.append("static const uint16_t " + array_name + "[] = {" +
                             ", ".join(str(v) for v in values) + "};")
                arrays.append((name, args, array_name))
            else:
                arrays.append((name, args, None))
        lines.append(f"static const GrParityOp gr_seed{seed}_ops[] = {{")
        for index, (name, args, array_name) in enumerate(arrays):
            arg_text = ", ".join(str(v) for v in args)
            arg_text = arg_text + (", " if arg_text else "")
            if array_name:
                w = args[2]
                h = args[3]
                pixels = f"&{array_name}[0]"
            else:
                w = h = 0
                pixels = "0"
            lines.append(
                f'  {{"{name}", {{{arg_text}0}} , {len(args)}, '
                f'{pixels}, {w}, {h}}},')
        lines.append("};")
        cases.append((seed, f"gr_seed{seed}_ops", len(ops)))
    lines.append("static const GrParityCase gr_parity_cases[] = {")
    for seed, array_name, count in cases:
        lines.append(f"  {{{seed}, {array_name}, {count}}},")
    lines.append("};")
    lines.append("static const int gr_parity_case_count = 3;")
    lines.append("#endif")
    (path / "gr_parity_cases.inc").write_text("\n".join(lines) + "\n", encoding="ascii")


def self_test():
    seeds = []
    for seed in (1, 2, 3):
        data = gen_gr_random.parity_recording(seed)
        seeds.append(len(decode(data)))
    valid = gen_gr_random.parity_recording(1)
    pos = 16 + struct.unpack_from("<I", valid, 12)[0]
    unknown = bytearray(valid)
    unknown[pos] = OP_IDS["UNSUPPORTED"]
    wrong = bytearray(valid)
    wrong[16 + gen_gr_random.HEADER.size] |= 1
    bad = (
        valid[:-1],
        bytes(unknown),
        bytes(wrong),
        valid[:-5],
        valid + b"extra",
    )
    for data in bad:
        try:
            decode(data)
        except ValueError:
            continue
        raise RuntimeError("invalid recording accepted")
    print(json.dumps({"seeds": seeds}))
    return 0


def read_words(path):
    data = Path(path).read_bytes()
    if len(data) != 1024 * 512 * 2:
        raise RuntimeError(f"{path}: expected 1048576 bytes, got {len(data)}")
    return struct.unpack("<" + "H" * (1024 * 512), data)


def targets(ops):
    # Backend coordinates already include the draw offset (see gpu.c).
    area = (0, 0, 1023, 511)
    boxes = []
    for i, (name, a, _) in enumerate(ops):
        if name == "SET_DRAW_AREA":
            area = a
        if name.startswith("SET_"):
            continue
        if name.endswith("_TRI") or name.endswith("LINE"):
            stride = {"LINE": 2, "SHADED_LINE": 3, "FLAT_TRI": 2,
                      "GOURAUD_TRI": 3, "TEX_TRI": 4, "SHADED_TEX_TRI": 5}[name]
            count = 2 if name.endswith("LINE") else 3
            xs, ys = a[:stride * count:stride], a[1:stride * count:stride]
            x, y, right, bottom = min(xs), min(ys), max(xs), max(ys)
        else:
            x, y, w, h = a[2:] if name == "COPY" else a[:4]
            right, bottom = x + w - 1, y + h - 1
        if name not in ("FILL", "TRANSFER_IN", "COPY"):
            x, y = max(x, area[0]), max(y, area[1])
            right, bottom = min(right, area[2]), min(bottom, area[3])
        boxes.append((i, x, y, right, bottom))
    return boxes


def metrics(sw, other, ops):
    boxes = targets(ops)
    rows = {str(i): dict(name=ops[i][0], words=0, red=0, green=0, blue=0, bit15=0)
            for i, *_ in boxes}
    for pos, (a, b) in enumerate(zip(sw, other)):
        if a == b:
            continue
        y, x = divmod(pos, 1024)
        for i, left, top, right, bottom in reversed(boxes):
            if left <= x <= right and top <= y <= bottom:
                row = rows[str(i)]
                break
        else:
            raise RuntimeError(f"difference outside all targets at {x},{y}")
        row["words"] += 1
        row["bit15"] += (a ^ b) >> 15
        for shift, key in enumerate(("red", "green", "blue")):
            delta = abs(((a >> (shift * 5)) & 31) - ((b >> (shift * 5)) & 31))
            row[key] = max(row[key], delta)
    return rows


def build_reference(cc, out):
    tests = Path(__file__).resolve().parent
    programs = []
    for src, name in (("test_sw_parity.c", "sw-parity"), ("replay_gr_recording.c", "gr-replay")):
        exe = out / (name + (".exe" if os.name == "nt" else ""))
        subprocess.run([cc, "-std=gnu11", "-O2", "-ffp-contract=off", "-w",
                        "-I", tests.parent / "include", "-I", out, tests / src,
                        tests.parent / "src/gpu_sw_renderer.c", "-o", exe, "-lm"],
                       cwd=out, check=True)
        programs.append(exe)
    return programs


def run_process(executable, seed, stop, out):
    env = os.environ.copy()
    env["GR_PARITY_SEED"] = str(seed)
    env["GR_PARITY_STOP"] = "all" if stop == "all" else str(stop)
    env["GR_PARITY_OUT"] = str(out)
    result = subprocess.run([str(executable)], env=env, capture_output=True,
                            text=True, encoding="utf-8", errors="replace")
    if result.returncode == 77:
        sys.exit(77)
    if result.returncode:
        print(result.stdout, result.stderr, file=sys.stderr, end="")
        raise RuntimeError(f"fixture exit {result.returncode}")


def check_stops(software, seed, ops, out):
    # Every current draw must write. Only state changes leave VRAM intact.
    from tempfile import TemporaryDirectory
    with TemporaryDirectory(dir=out) as folder:
        run_process(software, seed, "all", folder)
        before = bytes(1024 * 512 * 2)
        for i, (name, args, _) in enumerate(ops):
            after = (Path(folder) / f"{seed}-{i}.bin").read_bytes()
            if len(after) != len(before) or (after == before) != name.startswith("SET_"):
                raise RuntimeError(f"unexpected software effect: seed {seed} op {i} {name} {args}")
            before = after


def run_cases(software, renderer, out, renderer_name, replay=None):
    out = Path(out).resolve()
    out.mkdir(parents=True, exist_ok=True)
    write_cases(out)
    replay_paths = []
    for seed in (1, 2, 3):
        replay_path = out / f"parity-{seed}.grr"
        replay_path.write_bytes(gen_gr_random.parity_recording(seed))
        replay_paths.append(str(replay_path))
    if replay:
        result = subprocess.run([str(replay), "--compare-only", *replay_paths],
                                capture_output=True, text=True,
                                encoding="utf-8", errors="replace")
        print(result.stdout, result.stderr, end="")
        if result.returncode:
            raise RuntimeError(f"parity replay exit {result.returncode}")
    software = Path(software).resolve()
    renderer = Path(renderer).resolve()
    limits_path = Path(__file__).resolve().parent / "gr_parity_limits.json"
    limits = {}
    if limits_path.exists():
        limits = json.loads(limits_path.read_text(encoding="utf-8"))
    report = os.environ.get("GR_PARITY_REPORT") == "1"
    results = {}
    failed = False
    for seed in (1, 2, 3):
        ops = decode(gen_gr_random.parity_recording(seed))
        check_stops(software, seed, ops, out)
        sw_path = out / f"software-{seed}.bin"
        rt_path = out / f"{renderer_name}-{seed}.bin"
        run_process(software, seed, -1, sw_path)
        run_process(renderer, seed, -1, rt_path)
        rows = metrics(read_words(sw_path), read_words(rt_path), ops)
        results[str(seed)] = rows
        if report:
            continue
        expected = limits.get(renderer_name, {}).get(str(seed), {})
        if rows.keys() != expected.keys():
            print(f"{renderer_name} seed {seed}: operation indices changed", file=sys.stderr)
            failed = True
        for index, row in rows.items():
            limit = expected.get(index, {})
            if row["name"] != limit.get("name") or any(
                    value > limit.get(key, -1) for key, value in row.items() if key != "name"):
                print(f"{renderer_name} seed {seed} op {index} {row} limit {limit}", file=sys.stderr)
                failed = True
    print(json.dumps({renderer_name: results}, separators=(",", ":")))
    return int(failed)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--self-test", action="store_true")
    parser.add_argument("--write-cases", action="store_true")
    parser.add_argument("--run-cases", action="store_true")
    parser.add_argument("--cc")
    parser.add_argument("--software")
    parser.add_argument("--renderer")
    parser.add_argument("--renderer-name", choices=("sw", "gl", "vk"))
    parser.add_argument("--output")
    parser.add_argument("--replay")
    args = parser.parse_args()
    if args.self_test:
        return self_test()
    if args.write_cases:
        write_cases(Path(args.output))
        return 0
    if args.run_cases:
        if args.cc:
            args.software, args.replay = build_reference(args.cc, Path(args.output).resolve())
        return run_cases(args.software, args.renderer, args.output,
                         args.renderer_name, args.replay)
    parser.print_help()
    return 2


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (RuntimeError, ValueError, json.JSONDecodeError) as error:
        print(str(error), file=sys.stderr)
        sys.exit(1)
