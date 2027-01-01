"""The seeds of the fuzz target png (tests/fuzz/png_fuzz.cpp).

Its input: bytes 0 and 1 (how the source returns the file, and how the target
splits its data), then a PNG file.
"""

from __future__ import annotations

import random
import struct
import zlib

from .registry import deflate, write


PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"


def png_chunk(name: bytes, body: bytes) -> bytes:
    return struct.pack(">I", len(body)) + name + body + struct.pack(">I", zlib.crc32(name + body))


def png_rows(width: int, height: int, colour: int, depth: int, filters: list[int], seed: int) -> bytes:
    """Returns rows of random samples, each after a filter byte. The samples are
    not filtered, which makes no difference to the PNG reader's work."""
    rng = random.Random(seed)
    samples = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[colour]
    stride = (width * samples * depth + 7) // 8
    return b"".join(bytes([filters[y % len(filters)]]) + rng.randbytes(stride) for y in range(height))


def make() -> None:

    def seed(name: str, file: bytes, *, piece: int = 6, room: int = 0, as_is: bool = False, plain: bool = True,
             data_piece: int = 7, empty: int = 0, level: int = 3) -> None:
        first = piece | (room << 3) | (int(as_is) << 5) | (int(plain) << 6)
        second = data_piece | (empty << 3) | (level << 5)
        write("png", name, bytes([first, second]) + file)

    def header(width: int, height: int, depth: int, colour: int, interlace: int = 0) -> bytes:
        return png_chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, depth, colour, 0, 0, interlace))

    end = png_chunk(b"IEND", b"")
    every_filter = [0, 1, 2, 3, 4]
    kinds = [(0, 1), (0, 2), (0, 4), (0, 8), (0, 16), (2, 8), (2, 16), (3, 1), (3, 2), (3, 4), (3, 8), (4, 8), (4, 16),
             (6, 8), (6, 16)]
    for number, (colour, depth) in enumerate(kinds):
        extra = b""
        if colour == 3:
            entries = 1 << depth
            extra = png_chunk(b"PLTE", bytes((i * 37) & 255 for i in range(3 * entries)))
            # Alphas for the first half of the entries, from transparent to half
            # opaque.
            extra += png_chunk(b"tRNS", bytes(i * 255 // entries for i in range(max(1, entries // 2))))
        elif colour == 0:
            extra = png_chunk(b"tRNS", struct.pack(">H", 1))
        elif colour == 2:
            extra = png_chunk(b"tRNS", struct.pack(">3H", 1, 2, 3))
        data = png_chunk(b"IDAT", png_rows(13, 7, colour, depth, every_filter, number))
        seed(f"kind-{colour}-depth-{depth}", PNG_SIGNATURE + header(13, 7, depth, colour) + extra + data + end)

    # A compressed file as an encoder writes it, which the target uses
    # unchanged, with chunks to skip before the data and after it.
    rows = png_rows(40, 30, 2, 8, [1, 4, 2], 100)
    stream = deflate(rows, window=15)
    sound = (PNG_SIGNATURE + header(40, 30, 8, 2) + png_chunk(b"gAMA", struct.pack(">I", 45455)) +
             png_chunk(b"tEXt", b"Comment\x00the harbour") + png_chunk(b"IDAT", stream[:200]) +
             png_chunk(b"IDAT", stream[200:]) + png_chunk(b"tIME", bytes(7)) + end)
    seed("a-file-as-it-is", sound, as_is=True, plain=False)
    seed("a-file-as-it-is-a-byte-at-a-time", sound, piece=0, as_is=True, plain=False)
    seed("a-file-as-it-is-cut-short", sound[: len(sound) // 2], as_is=True, plain=False)
    seed("a-file-with-a-wrong-checksum", sound[:60] + bytes([sound[60] ^ 1]) + sound[61:], as_is=True, plain=False)
    # The checksum of the last data chunk is wrong. The PNG reader reads it
    # after the last row.
    last_crc = sound.index(b"tIME") - 5
    seed("the-last-data-chunk-with-a-wrong-checksum", sound[:last_crc] + bytes([sound[last_crc] ^ 1]) +
         sound[last_crc + 1:], as_is=True, plain=False)
    # The length of a later data chunk is more than a chunk may have.
    cut = sound.index(b"IDAT", sound.index(b"IDAT") + 4) - 4
    seed("a-later-chunk-of-data-too-long", sound[:cut] + b"\x80\x00\x00\x00IDAT" + sound[cut + 8:], as_is=True,
         plain=False)

    # The data in small chunks, with as many empty chunks between them as the
    # PNG reader skips, and then with one more.
    long_rows = png_rows(300, 4, 2, 8, [0], 101)
    seed("data-a-byte-to-a-chunk", PNG_SIGNATURE + header(300, 4, 8, 2) + png_chunk(b"IDAT", long_rows) + end,
         data_piece=0, empty=2, level=0)
    seed("too-many-empty-chunks", PNG_SIGNATURE + header(300, 4, 8, 2) + png_chunk(b"IDAT", long_rows) + end,
         data_piece=2, empty=3)
    # Less room than the picture needs: a byte less, and only 64 bytes.
    seed("a-byte-less-room", PNG_SIGNATURE + header(20, 3, 8, 6) + png_chunk(b"IDAT", png_rows(20, 3, 6, 8, [4], 102)),
         room=1)
    seed("little-room", PNG_SIGNATURE + header(5, 3, 1, 0) + png_chunk(b"IDAT", png_rows(5, 3, 0, 1, [1], 103)), room=2)
    # Files that the PNG reader rejects.
    seed("interlaced", PNG_SIGNATURE + header(8, 8, 8, 0, 1) + png_chunk(b"IDAT", png_rows(8, 8, 0, 8, [0], 104)) + end)
    seed("a-filter-there-is-not", PNG_SIGNATURE + header(8, 4, 8, 0) + png_chunk(b"IDAT", png_rows(8, 4, 0, 8, [0, 5], 105)))
    seed("a-palette-picture-without-a-palette",
         PNG_SIGNATURE + header(8, 4, 8, 3) + png_chunk(b"IDAT", png_rows(8, 4, 3, 8, [0], 106)))
    seed("a-chunk-it-must-know-and-does-not",
         PNG_SIGNATURE + header(8, 4, 8, 0) + png_chunk(b"ABCD", b"x") + png_chunk(b"IDAT", png_rows(8, 4, 0, 8, [0], 107)))
    seed("a-palette-of-the-wrong-length",
         PNG_SIGNATURE + header(8, 4, 8, 3) + png_chunk(b"PLTE", bytes(5)) + png_chunk(b"IDAT", png_rows(8, 4, 3, 8, [0], 108)))
    seed("two-headers", PNG_SIGNATURE + header(8, 4, 8, 0) + header(8, 4, 8, 0))
    seed("a-header-of-a-kind-there-is-not", PNG_SIGNATURE + header(8, 4, 3, 2))
    seed("a-wide-picture", PNG_SIGNATURE + header(0x7FFFFFFF, 1, 1, 0) + png_chunk(b"IDAT", b"\x00" * 64))
    seed("not-a-png", b"GIF89a" + bytes(20), as_is=True, plain=False)
    seed("nothing", b"")

    # The data after as many blocks that produce nothing as the inflater
    # accepts, and after one more, which the inflater rejects and zlib accepts.
    # Each is an empty stored block that is not the last.
    few_rows = png_rows(20, 3, 2, 8, [0], 103)
    stream = deflate(few_rows, window=15)
    for number, name in ((16, "the-data-after-empty-blocks"), (17, "the-data-after-too-many-empty-blocks")):
        blocks = stream[:2] + b"\x00\x00\x00\xff\xff" * number + stream[2:]
        seed(name, PNG_SIGNATURE + header(20, 3, 8, 2) + png_chunk(b"IDAT", blocks) + end, as_is=True, plain=False)
    # One row, and then the start of a block whose codes have no code lengths,
    # which nothing after it could make valid. The inflater rejects the block
    # there, and zlib reads on.
    row = few_rows[:61]
    cut_short = stream[:2] + b"\x00" + struct.pack("<HH", 61, 0xFFFF ^ 61) + row + b"\xcd" + bytes(6)
    seed("the-data-ends-in-a-header-that-nothing-completes",
         PNG_SIGNATURE + header(20, 3, 8, 2) + png_chunk(b"IDAT", cut_short) + end, as_is=True, plain=False)
