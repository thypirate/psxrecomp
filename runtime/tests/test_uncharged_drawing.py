"""psx_mod_call_guest_uncharged_drawing: the callee's DMA ends inside the call.

Links the production mod_guest_services.c, psx_cycles.c, dma.c, dma_gpu_ll.c and
gpu_timeline.c into test_uncharged_drawing.c at -O0 and -O2; every other runtime
seam is an abort() stub (fixture_link.py).
"""
import argparse
import tempfile
from pathlib import Path

from fixture_link import build_and_run

if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--cc', default='gcc')
    args = parser.parse_args()
    here = Path(__file__).resolve().parent
    with tempfile.TemporaryDirectory() as root:
        for native in ((), ('PSX_NATIVE_FRAME_SUBMISSION=1',)):
            for opt in ('-O0', '-O2'):
                build_and_run(args.cc, here, here.parent, opt, Path(root),
                              ['mod_guest_services.c', 'psx_cycles.c', 'dma.c',
                               'dma_gpu_ll.c', 'gpu_timeline.c'],
                              'test_uncharged_drawing.c', defines=native)
    print('PASS: an uncharged drawing call ends its DMA and restores guest time (O0/O2)')
