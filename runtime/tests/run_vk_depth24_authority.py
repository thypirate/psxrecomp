"""Exercise the production Vulkan RGB888 ownership path on a hidden device."""
import argparse
from concurrent.futures import ThreadPoolExecutor, as_completed
import json
import os
from pathlib import Path
import platform
import re
import subprocess
import sys
from threading import Thread
import time

FAILURE_CASES = ('wide', 'shutdown', 'restart', 'staging', 'present', 'recreate', 'extent', 'lists',
                 'readback', 'full', 'uploads', 'leaks', 'waits')
WORKERS = 3   # processes that use the graphics card at the same time
IDLE_LIMIT = 30   # seconds
HUNG = 124


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('cc', 'sdl-include', 'sdl-library', 'vulkan-include', 'glslc', 'output'):
        parser.add_argument('--' + name, required=True)
    parser.add_argument('--fixture', type=Path)
    parser.add_argument('--renderer-source', type=Path,
                        help='exercise a frozen renderer source for a before/after check')
    parser.add_argument('--parity', action='store_true')
    parser.add_argument('--dither', action='store_true')
    parser.add_argument('--failure', action='store_true')
    parser.add_argument('--failure-case', choices=FAILURE_CASES)
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[2]
    out = Path(args.output).resolve()
    out.mkdir(parents=True, exist_ok=True)
    if args.parity:
        result = subprocess.run([sys.executable,
                                 root / 'runtime/tests/run_gr_parity.py',
                                 '--write-cases', '--output', out],
                                capture_output=True, text=True,
                                encoding='utf-8', errors='replace')
        if result.returncode:
            print(result.stdout, result.stderr, file=sys.stderr, end='')
            return result.returncode
    records = []

    def saved_output(text):
        lines = []
        for line in text.splitlines():
            if 'device =' in line or re.search(r'[A-Za-z]:[\\/]', line):
                continue
            lines.append(line)
        return '\n'.join(lines)

    def run(command, env=None):
        command = [str(x) for x in command]
        result = subprocess.run(command, cwd=out, capture_output=True, text=True,
                                encoding='utf-8', errors='replace', env=env)
        if args.failure:
            records.append(dict(case='compile', exit=result.returncode,
                                stdout=saved_output(result.stdout),
                                stderr=saved_output(result.stderr)))
        else:
            records.append(dict(argv=command, exit=result.returncode,
                                stdout=result.stdout, stderr=result.stderr))
        (out / 'receipt.json').write_text(json.dumps(records, indent=2) + '\n')
        print(result.stdout, result.stderr, flush=True)
        if result.returncode:
            raise subprocess.CalledProcessError(result.returncode, command)

    def run_failure_suite(executable):
        env = os.environ.copy()
        env['VK_INSTANCE_LAYERS'] = 'VK_LAYER_KHRONOS_validation'
        env['VK_LAYER_VALIDATE_SYNC'] = '1'
        # Covers the pipeline cache calls too. The fixture reads and writes no file.
        env['PSX_VK_PIPELINE_CACHE'] = '1'
        env['PSX_VK_PIPELINE_CACHE_DIR'] = str(out)
        baseline = str(out / 'vk-failure-baseline.bin')
        pictures = {}   # kind -> the calls after which a whole picture is compared

        def run_case(label, arguments):
            """A process without new output for IDLE_LIMIT seconds hangs and is ended."""
            started = time.monotonic()
            process = subprocess.Popen([str(executable), *map(str, arguments)], cwd=out, env=env,
                                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                                       encoding='utf-8', errors='replace')
            lines, last_output = [], [started]

            def collect():
                for line in process.stdout:
                    lines.append(line)
                    last_output[0] = time.monotonic()

            reader = Thread(target=collect, daemon=True)
            reader.start()
            code = None
            while code is None:
                try:
                    code = process.wait(timeout=0.5)
                except subprocess.TimeoutExpired:
                    if time.monotonic() - last_output[0] > IDLE_LIMIT:
                        process.kill()
                        process.wait()
                        code = HUNG
            reader.join(timeout=5)
            text = ''.join(lines)
            if code == HUNG:
                text += f'\nno output for {IDLE_LIMIT} seconds, ended\n'
            seconds = time.monotonic() - started
            records.append(dict(case=label, exit=code, seconds=seconds, output=saved_output(text)))
            return code, text, seconds

        def bad_output(text):
            return 'VUID-' in text or 'SYNC-' in text

        def simple(name):
            code, text, seconds = run_case(name, (name,))
            failed = [name] if code or bad_output(text) else []
            return f'== {name} (exit {code}, {seconds:.2f}s) ==', saved_output(text), failed, code, 1

        def injections(kind, result, first, step, last):
            """One process fails every step-th call. After a crash or a hang a new one does the rest."""
            label, failed, shown, started = f'{kind} {result} from {first}', [], [], time.monotonic()
            code, processes, hangs = 0, 0, 0
            while first <= last:
                code, text, _ = run_case(label, ('range', kind, result, first, step, last, baseline,
                                                   pictures[kind]))
                processes += 1
                blocks = re.split(r'^INJECT (\d+)$', text, flags=re.MULTILINE)
                if code == 77 or len(blocks) < 3:
                    if code != 77:
                        failed.append(label)
                        shown.append(text)
                    break
                for number, block in zip(blocks[1::2], blocks[2::2]):
                    if 'INJECT_FAILED' in block or bad_output(block):
                        failed.append(f'{kind} n={number} {result}')
                        shown.append(f'-- {kind} n={number} {result}\n{block[:3000]}')
                if 'Vulkan failure case range' in text:
                    break
                number = int(blocks[-2])   # the process ended inside this injection
                failed.append(f'{kind} n={number} {result} ended the process, exit {code}')
                shown.append(f'-- {failed[-1]}')
                first = number + step
                hangs += code == HUNG
                if hangs == 2 and first <= last:   # keeps a broken renderer within the test's time limit
                    failed.append(f'{kind} {result} from n={first} not run after two hangs')
                    shown.append(f'-- {failed[-1]}')
                    break
            seconds = time.monotonic() - started
            return (f'== {label} step {step} ({processes} processes, {seconds:.2f}s) ==',
                    saved_output('\n'.join(shown)), failed, code if code == 77 else 0, processes)

        if args.failure_case:
            jobs = [(simple, args.failure_case)]
        else:
            code, text, seconds = run_case('call-count probe', ('--counts', baseline))
            print(f'== call-count probe (exit {code}, {seconds:.2f}s) ==')
            print(saved_output(text), flush=True)
            counts = re.search(r'START_CALLS=(\d+) SCENE_CALLS=(\d+)', text)
            if code or not counts:
                (out / 'receipt.json').write_text(json.dumps(records, indent=2) + '\n')
                return code or 1
            pictures.update((name.lower(), numbers) for name, numbers in
                            re.findall(r'^FIRST_(START|SCENE)=(\S+)$', text, flags=re.MULTILINE))
            # Long jobs first, so that the three workers end together.
            jobs = [(injections, kind, result, first, WORKERS, int(last))
                    for kind, last in (('scene', counts.group(2)), ('start', counts.group(1)))
                    for result in ('lost', 'oom') for first in range(1, WORKERS + 1)]
            jobs += [(simple, name) for name in FAILURE_CASES]
        suite_started, failures, codes, processes = time.monotonic(), [], [], 0
        with ThreadPoolExecutor(max_workers=WORKERS) as executor:
            for future in as_completed([executor.submit(job[0], *job[1:]) for job in jobs]):
                title, text, failed, code, count = future.result()
                print(title)
                if text:
                    print(text, flush=True)
                failures += failed
                codes.append(code)
                processes += count
        (out / 'receipt.json').write_text(json.dumps(records, indent=2) + '\n')
        print(f'failure suite processes={processes} runtime={time.monotonic() - suite_started:.2f}s')
        if codes and all(code == 77 for code in codes):
            return 77
        if failures:
            print('failure cases failed:', ', '.join(sorted(failures)), file=sys.stderr)
            return 1
        return 0

    # Use the actual movie scanout decoder as well as the actual renderer.
    source = (root / 'runtime/src/gpu.c').read_text(encoding='utf-8')
    start = source.index('void gpu_display_pixel_rgb_in(')
    end = source.index('{', start) + 1
    depth = 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    (out / 'vk_depth24_scanout.inc').write_text(source[start:end], encoding='utf-8')
    shaders = root / 'runtime/shaders'
    run([sys.executable, root / 'tools/embed_spirv.py', '--glslc', args.glslc,
         '--out', out / 'vk_shaders_spv.h',
         *sorted(p for p in shaders.iterdir() if p.suffix in ('.vert', '.frag', '.comp'))])
    flags = ['-std=gnu11', '-O1', '-DPSX_SDL3=1', '-DPSX_NO_DEBUG_TOOLS=1',
             '-ffunction-sections', '-fdata-sections', '-I', root / 'runtime/include',
             '-I', out, '-I', root / 'runtime/src', '-I', args.vulkan_include]
    if args.renderer_source:
        flags += ['-DPSX_VK_RENDERER_SOURCE="' + args.renderer_source.resolve().as_posix() + '"']
    for include in args.sdl_include.split(';'):
        if include:
            flags += ['-I', include]
    libraries = ['-lm']
    if platform.system() == 'Windows':
        flags += ['-flto', '-fwhole-program']
        libraries += ['-static', '-Wl,--gc-sections']
        from run_gl_scale_invariance import coff_lto_link_flags
        libraries += coff_lto_link_flags(args.cc)
        libraries += ['-l' + name for name in (
            'kernel32', 'user32', 'gdi32', 'winmm', 'imm32', 'ole32', 'oleaut32',
            'version', 'uuid', 'advapi32', 'setupapi', 'shell32', 'dinput8',
            'd2d1', 'dwrite', 'windowscodecs', 'iphlpapi', 'dbghelp', 'ws2_32')]
    else:
        libraries += ['-Wl,--gc-sections', '-ldl', '-lpthread']
    executable = out / ('depth24.exe' if os.name == 'nt' else 'depth24')
    default_fixture = (root / 'runtime/tests/test_vk_failure.c' if args.failure else
                       root / 'runtime/tests/test_vk_depth24_authority.c')
    run([args.cc, *flags, args.fixture or default_fixture,
         root / 'runtime/src/gpu_sw_renderer.c', args.sdl_library, '-o', executable,
         *libraries])
    if args.failure:
        return run_failure_suite(executable)
    if args.parity:
        return subprocess.call([sys.executable, Path(__file__).with_name("run_gr_parity.py"),
                                "--run-cases", "--cc", args.cc, "--renderer", executable,
                                "--renderer-name", "vk", "--output", out])
    if args.dither:
        for scale in (1, 4):
            env = os.environ.copy()
            env['DITHER_SCALE'] = str(scale)
            env['DITHER_OUT'] = str(out)
            run([executable], env)
        return 0

    run([executable])
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except subprocess.CalledProcessError as error:
        sys.exit(error.returncode)
