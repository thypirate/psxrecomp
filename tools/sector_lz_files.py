"""Files whose payload is a decoded size followed by sector-chunked LZ streams.

Layout (integers little-endian unless stated):

* At ``header_offset`` a u32 gives the decoded size.
* The payload from ``header_offset`` on is cut into ``sector_size``-byte
  sectors. Each sector holds one independent stream, the first starting right
  after the size word. The original loader decodes each sector as it arrives,
  so a stream never continues into the next sector; the decoded outputs are
  concatenated.
* Decoding ends after the stream whose output reaches the declared size. The
  total must equal that size exactly, and the file must have no further
  sectors: every sector is used.

Stream: a flag byte whose bits are read most significant first, then one item
per bit. A 0 bit is one literal byte. A 1 bit is a big-endian 16-bit word
``w``: ``w == end_word`` ends the stream (the remaining flag bits are unused);
otherwise ``(w >> distance_bits) + min_match`` bytes are copied one at a time
from ``(w & ((1 << distance_bits) - 1)) + 1`` bytes back in the file's output
(earlier sectors included, and a copy may overlap its own output). A reference
before the first output byte fails extraction, and so does a stream that runs
past the end of its sector.

No emulated RAM, captured code or game-specific names are inputs.
"""
import struct


def require(condition, message):
    if not condition:
        raise ValueError(message)


def decode_stream(data, start, end, output, *, distance_bits, min_match, end_word):
    """Decode one stream from data[start:end] onto ``output``; return its end offset."""
    mask = (1 << distance_bits) - 1
    position = start

    def byte():
        nonlocal position
        require(position < end, 'LZ stream runs past its sector')
        value = data[position]
        position += 1
        return value

    while True:
        flags = byte()
        for bit in range(7, -1, -1):
            if not flags >> bit & 1:
                output.append(byte())
                continue
            word = byte() << 8
            word |= byte()
            if word == end_word:
                return position
            distance = (word & mask) + 1
            require(distance <= len(output), 'LZ reference before the start of the output')
            for _ in range((word >> distance_bits) + min_match):
                output.append(output[-distance])


def unpack(data, *, header_offset, sector_size, distance_bits, min_match, end_word,
           max_output=8 << 20):
    """Return the decoded image; every rule in the module docstring is checked."""
    require(sector_size >= 8 and sector_size & (sector_size - 1) == 0,
            'Sector size must be a power of two')
    require(1 <= distance_bits <= 15 and min_match >= 1 and 0 <= end_word <= 0xFFFF,
            'Unsupported LZ parameters')
    require(0 <= header_offset and header_offset + 4 <= len(data), 'Size word outside file')
    size = struct.unpack_from('<I', data, header_offset)[0]
    require(0 < size <= max_output, 'Declared size empty or over the limit')
    sectors = (len(data) - header_offset + sector_size - 1) // sector_size
    output = bytearray()
    for index in range(sectors):
        require(len(output) < size, 'File has sectors after the declared size was reached')
        sector = header_offset + index * sector_size
        decode_stream(data, sector + (4 if index == 0 else 0), min(sector + sector_size, len(data)),
                      output, distance_bits=distance_bits, min_match=min_match, end_word=end_word)
        require(len(output) <= size, 'Decoded output exceeds the declared size')
    require(len(output) == size, 'Decoded output is shorter than the declared size')
    return bytes(output)
