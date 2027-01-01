"""The seeds of the fuzz target picture_maker
(tests/fuzz/picture_maker_fuzz.cpp).

Its input: byte 0 (JPEG or PNG, the levels, and the bytes per call), the size of
the picture to make, byte 5 (the room for rows, whether the file is a GIF, and
whether the maker reads it from a ByteStore), then the file.
"""

from __future__ import annotations

import random
import struct

from .builders import gif_lzw, gif_blocks, gif_screen, gif_image, gif_control, gif_indices
from .png import PNG_SIGNATURE, png_chunk
from .registry import write, made_for


def picture_maker_gifs() -> list[tuple[str, bytes]]:
    """Returns GIF files as an encoder writes them. The gif target's seeds are
    not valid GIF files, because they hold indices for that target to compress."""

    def image(indices: bytes, size: int, block: int = 255) -> bytes:
        return bytes([size]) + gif_blocks(gif_lzw(indices, size), block) + b"\x3b"

    gifs = [(f"code-size-{size}", gif_screen(19, 11, 1 << size, 80 + size) + gif_image(0, 0, 19, 11) +
             image(gif_indices(19 * 11, 1 << size, 90 + size), size)) for size in range(2, 9)]
    plain = gif_indices(30 * 20, 16, 100)
    gifs += [
        ("transparent", gif_screen(30, 20, 16, 101) + gif_control(True, 3) + gif_image(0, 0, 30, 20) + image(plain, 4)),
        ("extensions", gif_screen(30, 20, 16, 102) + b"\x21\xfe\x05hello\x00" + gif_control(True, 5) +
         gif_image(0, 0, 30, 20) + image(plain, 4)),
        ("its-own-table", gif_screen(30, 20, 4, 103) + gif_image(0, 0, 30, 20, entries=16, seed=104) + image(plain, 4)),
        ("no-table", gif_screen(30, 20) + gif_image(0, 0, 30, 20) + image(plain, 4)),
        ("smaller-than-the-screen", gif_screen(50, 40, 16, 105) + gif_image(7, 9, 30, 20) + image(plain, 4)),
        ("past-the-screen", gif_screen(25, 15, 16, 106) + gif_image(10, 5, 30, 20) + image(plain, 4)),
        ("version-87a", gif_screen(30, 20, 16, 107, b"87a") + gif_image(0, 0, 30, 20) + image(plain, 4)),
        ("blocks-of-a-byte", gif_screen(30, 20, 16, 108) + gif_image(0, 0, 30, 20) + image(plain, 4, 1)),
        ("the-table-filled", gif_screen(64, 64, 256, 109) + gif_image(0, 0, 64, 64) +
         image(random.Random(110).randbytes(64 * 64), 8)),
        ("interlaced", gif_screen(8, 8, 4, 111) + gif_image(0, 0, 8, 8, interlaced=True) +
         image(gif_indices(64, 4, 112), 2)),
        ("a-wide-screen", gif_screen(65535, 65535) + gif_image(0, 0, 1, 1) + image(b"\x00", 2)),
    ]
    # Cut short in its data. The data is in blocks of one byte, so that it still
    # yields some rows.
    whole = dict(gifs)["blocks-of-a-byte"]
    gifs.append(("cut-short", whole[: len(whole) // 2]))
    # Images far wider than their screens. The GIF reader decodes every pixel of
    # the rows that are on the screen. For the second image, that is more than
    # the maker's limit.
    gifs.append(("an-image-far-wider-than-its-screen", gif_screen(2, 4, 4, 113) + gif_image(0, 0, 65535, 4) +
                 image(bytes(65535 * 4), 2)))
    gifs.append(("an-image-of-more-pixels-than-the-limit", gif_screen(2, 300, 4, 114) + gif_image(0, 0, 65535, 300) +
                 image(b"\x00", 2)))
    return gifs


def make() -> None:
    """Makes seeds from the PNG and JPEG targets' seeds and from the GIF files
    above, in various sizes: larger and smaller, with two levels up to all of
    them, from a source that returns one byte or everything, and with too little
    room for the rows."""
    levels = {2: 0, 3: 1, 4: 2, 5: 3, 8: 4, 16: 5, 255: 6, 256: 7}
    rooms = {16384: 0, 4096: 1, 512: 2, 0: 3}

    def seed(name: str, file: bytes, *, jpeg: bool, width: int, height: int, level: int = 4, piece: int = 15,
             room: int = 16384, gif: bool = False, from_file: bool = False) -> None:
        # The target adds one to a width or a height from 1 to 95, and keeps 0.
        first = int(jpeg) | (levels[level] << 1) | (piece << 4)
        header = bytes([first]) + struct.pack("<2H", width, height) + bytes([rooms[room] | (4 if gif else 0) |
                                                                            (8 if from_file else 0)])
        write("picture_maker", name, header + file)

    pngs = made_for("png")
    jpegs = made_for("jpeg")
    gifs = picture_maker_gifs()
    shapes = [(29, 19, 4), (95, 63, 2), (5, 80, 16), (0, 9, 4), (63, 0, 256), (40, 30, 3), (95, 95, 255), (11, 11, 5),
              (1, 1, 8)]
    for number, (name, data) in enumerate(pngs[:24]):
        width, height, level = shapes[number % len(shapes)]
        seed(f"png-{name}", data[2:], jpeg=False, width=width, height=height, level=level,
             piece=(0 if number % 5 == 0 else 15))
    for number, (name, data) in enumerate(jpegs[:24]):
        width, height, level = shapes[(number + 3) % len(shapes)]
        seed(f"jpeg-{name}", data[2:], jpeg=True, width=width, height=height, level=level,
             piece=(0 if number % 5 == 0 else 15))
    for number, (name, file) in enumerate(gifs):
        width, height, level = shapes[(number + 6) % len(shapes)]
        seed(f"gif-{name}", file, jpeg=False, width=width, height=height, level=level,
             piece=(0 if number % 5 == 0 else 15), gif=True)
    png = pngs[0][1][2:]
    seed("png-too-little-room", png, jpeg=False, width=29, height=29, room=0)
    seed("png-a-little-room", png, jpeg=False, width=29, height=29, room=512)
    seed("png-read-as-jpeg", png, jpeg=True, width=29, height=29)
    seed("png-read-as-gif", png, jpeg=False, width=29, height=29, gif=True)
    seed("gif-too-little-room", gifs[0][1], jpeg=False, width=29, height=29, room=0, gif=True)
    # One row more than the maker allows, with one pixel in each. The header
    # alone decides.
    tall = PNG_SIGNATURE + png_chunk(b"IHDR", struct.pack(">IIBBBBB", 1, 65536, 8, 0, 0, 0, 0)) + png[33:]
    seed("png-too-many-rows", tall, jpeg=False, width=1, height=29)
    seed("nothing", b"", jpeg=False, width=29, height=29)
    # From a file that the maker reads at any position: progressive JPEGs, which
    # it makes from every scan, some of them cut short or with little room, and
    # a picture of each other kind.
    scans = dict(made_for("jpeg_scans"))
    for number, name in enumerate((
            "gray", "ycbcr-2x2", "ycbcr-4x1", "at-a-quarter", "a-coefficient-to-a-scan", "a-bit-to-a-scan",
            "the-averages-of-each-component-apart", "the-averages-last", "restarts", "restarts-in-runs-of-blocks",
            "no-end", "more-scans-than-are-decoded", "the-standard-tables-and-no-runs-of-blocks",
            "cut-short-in-its-last-scan", "cut-short-in-its-first-scan", "a-wrong-restart-marker", "a-table-left-out",
            "a-byte-of-data-changed")):
        width, height, level = shapes[(number + 2) % len(shapes)]
        seed(f"file-jpeg-{name}", scans[name][1:], jpeg=True, width=width, height=height, level=level,
             from_file=True, room=(512 if number % 4 == 3 else 16384))
    seed("file-jpeg-baseline", jpegs[0][1][2:], jpeg=True, width=29, height=19, from_file=True)
    seed("file-png", png, jpeg=False, width=29, height=19, from_file=True)
    seed("file-gif", gifs[0][1], jpeg=False, width=29, height=19, gif=True, from_file=True)
