"""Read a name index over a data archive whose code images and two-bit MIPS
relocation streams are separate named members (`stem.bin` + `stem.rel`).

The index is a run of records, each a NUL-terminated ASCII name padded to the
declared alignment, then a little-endian u32 offset and u32 size into the data
file, and ends with one declared terminator byte. Relocation streams use the
counted-container kinds (see counted_mips_relocations.py) and end in
0xFFFFFFFF. The format has no destination addresses: callers must establish
each placement from the original loader before using AOT.
"""

from dataclasses import dataclass
import struct

from counted_mips_relocations import Member
from mips_tagged_relocations import Relocation


@dataclass(frozen=True)
class Entry:
    name: str
    offset: int
    size: int


def parse_index(index: bytes, data_size: int, *, name_alignment: int = 4,
                terminator: int = 0xFF) -> tuple[Entry, ...]:
    if name_alignment not in (1, 2, 4, 8):
        raise ValueError('Name alignment must be 1, 2, 4 or 8')
    entries, cursor = [], 0
    while cursor < len(index) and index[cursor] != terminator:
        end = index.find(b'\0', cursor)
        if end < 0:
            raise ValueError('Unterminated index name')
        raw = index[cursor:end]
        if not raw or not all(0x21 <= c < 0x7F for c in raw):
            raise ValueError(f'Invalid index name at {cursor:#x}')
        cursor = (end + 1 + name_alignment - 1) // name_alignment * name_alignment
        if cursor + 8 > len(index):
            raise ValueError('Truncated index record')
        offset, size = struct.unpack_from('<II', index, cursor)
        cursor += 8
        entries.append(Entry(raw.decode('ascii'), offset, size))
    if cursor != len(index) - 1:
        raise ValueError('Index must end with exactly one terminator byte')
    if not entries:
        raise ValueError('Empty index')
    if len({e.name.lower() for e in entries}) != len(entries):
        raise ValueError('Duplicate index name')
    spans = sorted((e.offset, e.offset + e.size, e.name) for e in entries)
    for start, end, name in spans:
        if end > data_size:
            raise ValueError(f'Index member {name} runs past the data file')
    for left, right in zip(spans, spans[1:]):
        if left[1] > right[0]:
            raise ValueError(f'Index members {left[2]} and {right[2]} overlap')
    return tuple(entries)


def parse_stream(stream: bytes, image_size: int) -> tuple[Relocation, ...]:
    if len(stream) % 4:
        raise ValueError('Relocation stream must be whole words')
    words = struct.unpack(f'<{len(stream) // 4}I', stream)
    cursor, written, relocations = 0, set(), []
    while True:
        if cursor >= len(words):
            raise ValueError('Missing relocation terminator')
        tag = words[cursor]
        cursor += 1
        if tag == 0xffffffff:
            break
        target, kind, addend = tag & ~3, tag & 3, None
        if target + 4 > image_size or target in written:
            raise ValueError('Invalid or repeated relocation target')
        written.add(target)
        if kind == 1:
            if cursor >= len(words):
                raise ValueError('Truncated HI16 addend')
            addend = words[cursor]
            cursor += 1
        relocations.append(Relocation(target, kind, addend))
    if cursor != len(words):
        raise ValueError('Bytes after the relocation terminator')
    return tuple(relocations)


def members(entries: tuple[Entry, ...], data: bytes, *, image_suffix: str,
            relocation_suffix: str) -> dict[str, Member]:
    """Pair every `stem+image_suffix` with `stem+relocation_suffix` (case-insensitive).

    Returns {stem: Member}; Member offsets are data-file offsets. An image
    without a stream or a stream without an image is an error."""
    by_name = {e.name.lower(): e for e in entries}
    isuf, rsuf = image_suffix.lower(), relocation_suffix.lower()
    stems = {n[:-len(isuf)] for n in by_name if n.endswith(isuf)}
    streams = {n[:-len(rsuf)] for n in by_name if n.endswith(rsuf)}
    if stems != streams:
        raise ValueError('Unpaired image or relocation members: ' +
                         ', '.join(sorted(stems ^ streams)))
    result = {}
    for stem in sorted(stems):
        image_entry, stream_entry = by_name[stem + isuf], by_name[stem + rsuf]
        if image_entry.size < 4 or image_entry.size % 4:
            raise ValueError(f'Invalid image size: {image_entry.name}')
        image = data[image_entry.offset:image_entry.offset + image_entry.size]
        stream = data[stream_entry.offset:stream_entry.offset + stream_entry.size]
        result[stem] = Member(image_entry.offset, image, parse_stream(stream, len(image)),
                              stream_entry.offset, stream_entry.offset + stream_entry.size)
    return result
