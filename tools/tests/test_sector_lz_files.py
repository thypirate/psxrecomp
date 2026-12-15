import hashlib
import struct
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from sector_lz_files import unpack
from aot_overlay_pipeline import generic_exclusions, positioned_sources

PARAMS = dict(sector_size=64, distance_bits=11, min_match=3, end_word=0xFFFF)


def stream(items):
    """items: bytes (literals) or (length, distance) references; ends with the end word."""
    tokens = []
    for item in items:
        if isinstance(item, tuple):
            length, distance = item
            word = (length - 3) << 11 | (distance - 1)
            tokens.append((1, word.to_bytes(2, 'big')))
        else:
            tokens.extend((0, bytes([b])) for b in item)
    tokens.append((1, b'\xff\xff'))
    out = bytearray()
    for i in range(0, len(tokens), 8):
        group = tokens[i:i + 8]
        out.append(sum(bit << (7 - k) for k, (bit, _) in enumerate(group)))
        for _, payload in group:
            out.extend(payload)
    return bytes(out)


def packed(size, *sector_streams, header=b'', sector_size=64):
    data = bytearray(header + struct.pack('<I', size))
    for index, body in enumerate(sector_streams):
        room = sector_size - (4 if index == 0 else 0)
        assert len(body) <= room
        data.extend(body + bytes(room - len(body) if index < len(sector_streams) - 1 else 0))
    return bytes(data)


class SectorLzTests(unittest.TestCase):
    def test_literals_overlapping_copy_and_cross_sector_reference(self):
        first = stream([b'AB', (6, 2)])           # ABABABAB
        second = stream([b'C', (4, 9)])           # C + ABAB (reaches back into the first sector)
        data = packed(13, first, second)
        self.assertEqual(unpack(data, header_offset=0, **PARAMS), b'ABABABAB' + b'CABAB')

    def test_header_offset_skips_a_leading_header(self):
        data = packed(3, stream([b'xyz']), header=b'H' * 64)
        self.assertEqual(unpack(data, header_offset=64, **PARAMS), b'xyz')

    def test_drift_fails_closed(self):
        good = packed(4, stream([b'code']))
        cases = {
            'short': packed(5, stream([b'code'])),
            'long': packed(3, stream([b'code'])),
            'unused sector': packed(4, stream([b'code']), stream([b'more'])),
            'reference before output': packed(4, stream([b'c', (3, 2)])),
            'no end word': good[:-2],
        }
        self.assertEqual(unpack(good, header_offset=0, **PARAMS), b'code')
        for name, data in cases.items():
            with self.subTest(name), self.assertRaises(ValueError):
                unpack(data, header_offset=0, **PARAMS)

    def test_stream_may_not_run_into_the_next_sector(self):
        body = stream([bytes(range(60))])
        data = struct.pack('<I', 60) + body
        with self.assertRaises(ValueError):
            unpack(data, header_offset=0, **PARAMS)

    def test_pipeline_pins_hash_address_and_exe_header(self):
        body = b'\x08\x00\xe0\x03\x00\x00\x00\x00'   # jr ra; nop
        header = bytearray(0x800)
        header[:8] = b'PS-X EXE'
        struct.pack_into('<II', header, 0x18, 0x80010000, len(body))
        raw = packed(len(body), stream([body]), header=bytes(header), sector_size=2048)
        class Disc:
            def read(self, name):
                return raw
        item = dict(file='SRC/GAME.EXE', header_offset='0x800', load_addr='0x80010000',
                    decoded_sha256=hashlib.sha256(body).hexdigest(), psx_exe_header=True)
        spec = dict(method='sector_lz_files', sector_size=2048, distance_bits=11, min_match=3,
                    end_word='0xFFFF', files=[item])
        sources = positioned_sources(Disc(), [spec])
        self.assertEqual([(s['name'], s['base'], s['body']) for s in sources],
                         [('SRC/GAME.EXE', 0x80010000, body)])
        for key, value in [('load_addr', '0x80020000'), ('decoded_sha256', '0' * 64)]:
            with self.subTest(key), self.assertRaises(ValueError):
                positioned_sources(Disc(), [dict(spec, files=[dict(item, **{key: value})])])
        with self.assertRaises(KeyError):
            positioned_sources(Disc(), [{k: v for k, v in spec.items() if k != 'min_match'}])

    def test_packed_files_are_kept_from_the_generic_detector(self):
        profile = dict(images=[dict(method='sector_lz_files', files=[dict(file='src/game.exe'),
                                                                     dict(file='SRC/MENU.BIN')])])
        self.assertEqual(generic_exclusions(profile), ['SRC/GAME.EXE', 'SRC/MENU.BIN'])


if __name__ == '__main__':
    unittest.main()
