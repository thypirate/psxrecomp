import hashlib
import struct
import sys
from pathlib import Path
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from counted_mips_relocations import relocate
from indexed_mips_relocations import members, parse_index, parse_stream
import aot_overlay_pipeline as pipeline


def record(name, offset, size, align=4):
    raw = name.encode() + b'\0'
    raw += b'\0' * (-len(raw) % align)
    return raw + struct.pack('<II', offset, size)


def archive(items, align=4, terminator=0xFF):
    """items: [(name, bytes)] -> (index, data); members sector-aligned like a WAD."""
    index, data = b'', b''
    for name, body in items:
        index += record(name, len(data), len(body), align)
        data += body + b'\0' * (-len(body) % 2048)
    return index + bytes([terminator]), data


IMAGE = struct.pack('<4I', 12, 0x3c080000, 0x25090040, 0x0ffffffe)
STREAM = struct.pack('<6I', 0, 5, 0x7000, 10, 15, 0xffffffff)


class FakeDisc:
    def __init__(self, files):
        self.files = files

    def read(self, name):
        return self.files[name.upper()]


def sha(data):
    return hashlib.sha256(data).hexdigest()


class IndexedRelocationsTest(unittest.TestCase):
    def test_pairs_relocate_like_the_counted_kinds(self):
        index, data = archive([('a.vab', b'\1' * 8), ('mod.bin', IMAGE), ('mod.rel', STREAM)])
        entries = parse_index(index, len(data))
        self.assertEqual([e.name for e in entries], ['a.vab', 'mod.bin', 'mod.rel'])
        member = members(entries, data, image_suffix='.bin', relocation_suffix='.rel')['mod']
        self.assertEqual(struct.unpack('<4I', relocate(member, 0x80101234)),
                         (0x80101240, 0x3c088011, 0x25091274, 0x0c04048b))

    def test_index_rejects_bad_layouts(self):
        index, data = archive([('mod.bin', IMAGE), ('mod.rel', STREAM)])
        for bad, error in ((index[:-1], 'terminator'), (index + b'\xff', 'terminator'),
                           (index[:10] + b'\xff', 'Truncated'),
                           (record('mod.bin', 0, 16) + record('MOD.BIN', 16, 4) + b'\xff', 'Duplicate'),
                           (record('a', 0, 16) + record('b', 8, 16) + b'\xff', 'overlap'),
                           (record('a', 0, len(data) + 1) + b'\xff', 'past the data'),
                           (b'\xff', 'Empty')):
            with self.subTest(error=error), self.assertRaisesRegex(ValueError, error):
                parse_index(bad, len(data))
        aligned1 = record('ab', 0, 4, align=1) + b'\xff'
        self.assertEqual(parse_index(aligned1, 4, name_alignment=1)[0].size, 4)

    def test_stream_rules(self):
        for bad, error in ((struct.pack('<I', 0), 'terminator'),
                           (struct.pack('<2I', 16, 0xffffffff), 'Invalid or repeated'),
                           (struct.pack('<3I', 0, 0, 0xffffffff), 'Invalid or repeated'),
                           (struct.pack('<I', 1), 'Truncated'),
                           (struct.pack('<2I', 0xffffffff, 0), 'after the relocation'),
                           (b'\xff' * 5, 'whole words')):
            with self.subTest(error=error), self.assertRaisesRegex(ValueError, error):
                parse_stream(bad, 16)

    def test_unpaired_members_fail(self):
        index, data = archive([('mod.bin', IMAGE), ('other.rel', STREAM)])
        with self.assertRaisesRegex(ValueError, 'Unpaired'):
            members(parse_index(index, len(data)), data, image_suffix='.bin', relocation_suffix='.rel')

    def test_pipeline_sources_at_several_placements(self):
        index, data = archive([('snd.vab', b'\1' * 8), ('mod.bin', IMAGE), ('mod.rel', STREAM),
                               ('skip.bin', IMAGE), ('skip.rel', STREAM)])
        disc = FakeDisc({'CD.HED': index, 'CD.WAD': data})
        spec = dict(method='indexed_relocated_members', index_file='CD.HED', data_file='CD.WAD',
                    index_sha256=sha(index), data_sha256=sha(data), index_terminator='0xFF',
                    image_suffix='.bin', relocation_suffix='.rel',
                    members=[dict(name='mod', image_size=16, relocation_count=4, entry_offsets=[0, 8],
                                  placements=[dict(load_addr='0x80101234'), dict(load_addr='0x80150000')])],
                    excluded_members=[dict(name='skip', reason='never loaded')])
        sources = pipeline.positioned_sources(disc, [spec])
        self.assertEqual([s['name'] for s in sources], ['CD.WAD:MOD@80101234', 'CD.WAD:MOD@80150000'])
        self.assertEqual(sources[0]['body'], relocate(members(parse_index(index, len(data)), data,
                         image_suffix='.bin', relocation_suffix='.rel')['mod'], 0x80101234))
        self.assertEqual([pipeline.declared_entries(s, disc) for s in sources],
                         [{0x80101234, 0x8010123C}, {0x80150000, 0x80150008}])
        def run(**change):
            return pipeline.positioned_sources(disc, [{**spec, **change}])
        member = spec['members'][0]
        for change, error in ((dict(data_sha256='0' * 64), 'archive changed'),
                              (dict(excluded_members=[]), 'missing'),
                              (dict(members=[{**member, 'relocation_count': 3}]), 'inventory changed'),
                              (dict(members=[{**member, 'placements': []}]), 'placement'),
                              (dict(members=[{**member, 'placements': member['placements'] * 2}]), 'Duplicate'),
                              (dict(excluded_members=[dict(name='skip', reason=' ')]), 'reason')):
            with self.subTest(change=change), self.assertRaisesRegex(ValueError, error):
                run(**change)
        for offset in (2, 16, -4):
            with self.subTest(offset=offset), self.assertRaisesRegex(ValueError, 'outside image'):
                pipeline.declared_entries({**sources[0], 'spec': {**sources[0]['spec'],
                                          'entry_offsets': [offset]}}, disc)


if __name__ == '__main__':
    unittest.main()
