"""The seeds of the fuzz target gif (tests/fuzz/gif_fuzz.cpp).

Its input: byte 0 (how many bytes the source returns per call, the room for
rows, and whether the target uses the file unchanged), byte 1 (if the target
compresses the data, the length of its blocks, and where its clear codes and its
end code are), then a GIF file.
"""

from __future__ import annotations

import random

from .builders import gif_lzw, gif_blocks, gif_screen, gif_image, gif_control, gif_indices
from .registry import write


def make() -> None:

    def seed(name: str, file: bytes, *, piece: int = 6, room: int = 0, as_is: bool = False, blocks: int = 7,
             full: bool = False, clears: int = 0, no_end: bool = False, no_first: bool = False) -> None:
        first = piece | (room << 3) | (int(as_is) << 5)
        second = blocks | (int(full) << 3) | (clears << 4) | (int(no_end) << 6) | (int(no_first) << 7)
        write("gif", name, bytes([first, second]) + file)

    # Every code size, with the indices uncompressed for the target to compress.
    for size in range(2, 9):
        entries = 1 << size
        indices = gif_indices(19 * 11, entries, size)
        seed(f"code-size-{size}", gif_screen(19, 11, entries, size) + gif_image(0, 0, 19, 11) + bytes([size]) +
             gif_blocks(indices) + b"\x3b")
    plain = gif_indices(30 * 20, 16, 50)
    image = gif_image(0, 0, 30, 20) + b"\x04" + gif_blocks(plain)
    seed("transparent", gif_screen(30, 20, 16, 51) + gif_control(True, 3) + image + b"\x3b")
    seed("extensions", gif_screen(30, 20, 16, 52) + b"\x21\xfe\x05hello\x00" +
         b"\x21\xff\x0bNETSCAPE2.0\x03\x01\x00\x00\x00" + gif_control(True, 5) + image + b"\x3b")
    seed("text-takes-the-control", gif_screen(30, 20, 16, 53) + gif_control(True, 3) +
         b"\x21\x01\x0c" + bytes(12) + b"\x02hi\x00" + image + b"\x3b")
    seed("its-own-table", gif_screen(30, 20, 4, 54) + gif_image(0, 0, 30, 20, entries=8, seed=55) + b"\x04" +
         gif_blocks(plain) + b"\x3b")
    seed("no-table", gif_screen(30, 20) + image + b"\x3b")
    seed("smaller-than-the-screen", gif_screen(50, 40, 16, 56) + gif_image(7, 9, 30, 20) + b"\x04" +
         gif_blocks(plain) + b"\x3b")
    seed("past-the-screen", gif_screen(25, 15, 16, 57) + gif_image(10, 5, 30, 20) + b"\x04" + gif_blocks(plain) +
         b"\x3b")
    seed("of-no-size", gif_screen(25, 15, 16, 58) + gif_image(10, 5, 0, 20) + b"\x04" + gif_blocks(b"") + b"\x3b")
    # The table fills: the target clears it, or goes on using it while it is
    # full. Then a clear code after every code.
    many = random.Random(59).randbytes(64 * 64)
    filled = gif_screen(64, 64, 256, 60) + gif_image(0, 0, 64, 64) + b"\x08" + gif_blocks(many) + b"\x3b"
    seed("the-table-filled", filled, blocks=7)
    seed("the-table-going-on-full", filled, full=True, blocks=6)
    seed("clear-after-every-code", gif_screen(30, 20, 16, 61) + image + b"\x3b", clears=1, blocks=0)
    seed("no-end-code-no-first-clear", gif_screen(30, 20, 16, 62) + image + b"\x3b", no_end=True, no_first=True)
    # Files as an encoder writes them, which the target uses unchanged.
    sound = gif_screen(40, 30, 32, 63) + gif_control(True, 1) + gif_image(0, 0, 40, 30) + b"\x05" + \
        gif_blocks(gif_lzw(gif_indices(1200, 32, 64), 5)) + b"\x3b"
    seed("a-file-as-it-is", sound, as_is=True)
    seed("a-file-as-it-is-a-byte-at-a-time", sound, piece=0, as_is=True)
    seed("a-file-as-it-is-cut-short", sound[: len(sound) // 2], as_is=True)
    seed("a-file-of-version-87a", gif_screen(40, 30, 32, 63, b"87a") + sound[13 + 96:], as_is=True)
    seed("a-byte-less-room", sound, room=1, as_is=True)
    seed("little-room", sound, room=2, as_is=True)
    # Files that the GIF reader rejects.
    seed("interlaced", gif_screen(8, 8, 4, 65) + gif_image(0, 0, 8, 8, interlaced=True) + b"\x02" +
         gif_blocks(gif_indices(64, 4, 66)) + b"\x3b")
    seed("no-image", gif_screen(8, 8, 4, 67) + b"\x21\xfe\x01a\x00\x3b", as_is=True)
    seed("a-block-there-is-not", gif_screen(8, 8, 4, 68) + b"\x2d", as_is=True)
    seed("a-code-size-there-is-not", gif_screen(8, 8, 4, 69) + gif_image(0, 0, 8, 8) + b"\x0c\x01\x00\x00",
         as_is=True)
    seed("a-screen-of-no-size", gif_screen(0, 8, 4, 70) + b"\x3b", as_is=True)
    seed("codes-that-cannot-come", gif_screen(8, 8, 4, 71) + gif_image(0, 0, 8, 8) + b"\x02\x02\x9c\xff\x00",
         as_is=True)
    seed("a-wide-screen", gif_screen(65535, 65535) + gif_image(0, 0, 1, 1) + b"\x02" + gif_blocks(b"\x00"))
    # Three of the image's rows are on the screen, and the GIF reader decodes
    # all 2,000 pixels of each.
    seed("an-image-far-wider-than-its-screen", gif_screen(3, 5, 4, 72) + gif_image(1, 2, 2000, 9) + b"\x02" +
         gif_blocks(gif_indices(2000 * 3, 4, 73)) + b"\x3b")
    # A similar image, with more pixels than the target lets the GIF reader
    # decode. The data holds 45 of the image's rows, and has a clear code
    # whenever the table is full.
    seed("an-image-of-more-pixels-than-are-decoded", gif_screen(1, 65535, 4, 74) + gif_image(0, 0, 65535, 65535) +
         b"\x02" + gif_blocks(gif_lzw(bytes(65535 * 45), 2)) + b"\x3b", as_is=True)
    seed("not-a-gif", b"\x89PNG\r\n\x1a\n" + bytes(20), as_is=True)
    seed("nothing", b"", as_is=True)
