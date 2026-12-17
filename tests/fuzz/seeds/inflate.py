"""The seeds of the fuzz target inflate (tests/fuzz/inflate_fuzz.cpp).

Its input: byte 0 (how output and input are split), then a stream.
"""

from __future__ import annotations

import random
import struct
import zlib

from .registry import TEXT, compressor, deflate, write


class DeflateWriter:
    """A DEFLATE stream written a field at a time, for streams that no
    compressor can be made to write."""

    def __init__(self) -> None:
        self.data = bytearray()
        self.used = 0

    def bit(self, bit: int) -> None:
        if self.used % 8 == 0:
            self.data.append(0)
        self.data[-1] |= bit << (self.used % 8)
        self.used += 1

    def bits(self, value: int, count: int) -> None:
        """Writes a field, lowest bit first, as the format packs every field
        except a prefix code's pattern."""
        for i in range(count):
            self.bit((value >> i) & 1)

    def pattern(self, pattern: int, count: int) -> None:
        """Writes a prefix code's pattern, highest bit first."""
        for i in reversed(range(count)):
            self.bit((pattern >> i) & 1)


def patterns_of(lengths: list[int]) -> list[int]:
    """The bit patterns of a prefix code, computed from the length of each
    symbol's pattern (0 for a symbol with none) by the rule of RFC 1951,
    section 3.2.2."""
    counts = [0] * 17
    for length in lengths:
        counts[length] += 1
    counts[0] = 0
    following = [0] * 17
    pattern = 0
    for bits in range(1, 16):
        pattern = (pattern + counts[bits - 1]) << 1
        following[bits] = pattern
    patterns = [0] * len(lengths)
    for symbol, length in enumerate(lengths):
        if length:
            patterns[symbol] = following[length]
            following[length] += 1
    return patterns


def make() -> None:
    text = TEXT.encode()

    def seed(name: str, output_piece: int, source_piece: int, stream: bytes) -> None:
        write("inflate", name, bytes([output_piece | (source_piece << 3)]) + stream)

    seed("stored", 6, 6, deflate(text[:120], level=0))
    seed("fixed-codes", 0, 6, deflate(text[:90], strategy=zlib.Z_FIXED))
    seed("dynamic-codes", 4, 3, deflate(text))
    seed("nothing-in-it", 1, 0, deflate(b""))
    seed("followed-by-more", 3, 5, deflate(text[:200]) + b"what comes after the stream")

    # Three blocks, and between them the empty stored block that a
    # compressor writes when a flush tells it to align its output to a byte
    # boundary.
    stream = compressor()
    blocks = stream.compress(text[:150]) + stream.flush(zlib.Z_FULL_FLUSH)
    blocks += stream.compress(text[150:300]) + stream.flush(zlib.Z_SYNC_FLUSH)
    blocks += stream.compress(text[300:]) + stream.flush()
    seed("three-blocks", 5, 4, blocks)

    # A repeat from a long distance back: some random bytes, then the first
    # of them again.
    chooser = random.Random(7)
    noise = bytes(chooser.randrange(256) for _ in range(1500))
    seed("far-back", 7, 6, deflate(noise + noise[:400]))

    # Blocks that produce nothing: the most consecutive ones that the
    # inflater allows, then one more, which the inflater rejects and zlib
    # accepts.
    empty = bytes([0x00, 0x00, 0x00, 0xFF, 0xFF])  # A stored block, not the last, of no bytes.
    last = bytes([0x01, 0x03, 0x00, 0xFC, 0xFF]) + b"end"  # The last block, stored: three bytes.
    seed("empty-blocks", 2, 6, empty * 16 + last)
    seed("too-many-empty-blocks", 6, 6, empty * 17 + last)
    # And 6 KB of them, read a byte at a time: more than a call that
    # requests one byte may consume from its source. An inflater that did
    # not reject them would have to return partway through them.
    seed("a-long-run-of-empty-blocks", 0, 6, empty * 1200 + last)

    # A stored block that lies across the end of the 32 KB window. The
    # inflater copies output into the window in runs, and a run has to stop
    # at the window's end and continue from its start. The target requests
    # 257 bytes at a time: with a size that divides the window's, such as
    # 1 KB, every run would end at the window's end anyway.
    stream = compressor()
    across = stream.compress((text * 80)[:32700]) + stream.flush(zlib.Z_FULL_FLUSH)
    kept = bytes(chooser.randrange(256) for _ in range(200))
    across += bytes([0x01]) + struct.pack("<HH", len(kept), len(kept) ^ 0xFFFF) + kept
    seed("stored-across-the-windows-end", 5, 6, across)

    # Distances written in the longest encoding the format allows: a
    # pattern of 15 bits and 13 extra bits, 28 in all. That is more than the
    # inflater holds in its bit buffer once it has read the pattern, so it
    # has to refill the buffer in the middle of a distance. No compressor
    # assigns the longest patterns to the furthest distances, so this script
    # writes the block's codes itself: two letters, the end, and repeats of
    # 3 and of 258; and distances of about 2,000 in one bit, the two
    # furthest in 15, and thirteen more that nothing uses, to fill the
    # patterns in between.
    literals = [0] * 286
    for symbol, length in ((ord("a"), 2), (ord("b"), 2), (256, 2), (257, 3), (285, 3)):
        literals[symbol] = length
    distances = [0] * 30
    distances[21] = 1
    for symbol in range(13):
        distances[symbol] = symbol + 2
    distances[28] = distances[29] = 15
    literal_patterns = patterns_of(literals)
    distance_patterns = patterns_of(distances)
    far = DeflateWriter()
    far.bits(1, 1)  # The last block,
    far.bits(2, 2)  # with its own codes:
    far.bits(len(literals) - 257, 5)
    far.bits(len(distances) - 1, 5)
    far.bits(19 - 4, 4)
    # every length written as four bits that hold the length itself. That
    # is the code-length code in which the lengths 0 to 15 have four bits
    # each, and the three repeat codes, which come first, have none.
    for i in range(19):
        far.bits(0 if i < 3 else 4, 3)
    for length in literals + distances:
        far.pattern(length, 4)
    for _ in range(2000):
        letter = ord("a") + chooser.randrange(2)
        far.pattern(literal_patterns[letter], 2)
    for _ in range(100):  # 258 from 2,000 back, until the output reaches 24,577 back.
        far.pattern(literal_patterns[285], 3)
        far.pattern(distance_patterns[21], 1)
        far.bits(2000 - 1537, 9)
    for turn in range(24):  # Each starting at a different bit of a byte.
        for _ in range(turn % 4):
            far.pattern(literal_patterns[ord("a")], 2)
        far.pattern(literal_patterns[257], 3)
        far.pattern(distance_patterns[28 + turn % 2], 15)
        far.bits(turn * 101, 13)
    far.pattern(literal_patterns[256], 2)
    # From a source that returns a byte at a time, so that the inflater's
    # buffered input runs out at every place it can, the middle of a
    # distance among them; and once more with the stream's end missing,
    # which cuts the last distance in the middle.
    seed("distances-written-the-longest-way", 7, 0, bytes(far.data))
    seed("cut-short-in-a-long-distance", 7, 6, bytes(far.data)[:-2])

    # Streams with one error each, which the inflater has to detect. A
    # stored block records its length twice, the second time with every bit
    # inverted: here the two disagree.
    seed("stored-with-lengths-that-disagree", 6, 6, bytes([0x01, 0x03, 0x00, 0xFC, 0xFE]) + b"end")
    # A repeat from before the start of the output: the first symbol in
    # the stream, with the fixed codes, is "the 3 bytes 1 back".
    seed("repeat-from-before-the-start", 6, 6, bytes([0x03, 0x02, 0x00]))
    # A sound stream with its last bytes missing.
    seed("cut-short", 6, 6, deflate(text)[:-9])
