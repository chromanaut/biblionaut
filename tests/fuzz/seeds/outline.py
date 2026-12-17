"""The seeds of the fuzz target outline (tests/fuzz/outline_fuzz.cpp).

Its input: byte 0 (how many rows the target fills at once, minus one), the size in sixteenths of a
pixel per em, the units per em; then an outline.
"""

from __future__ import annotations

import struct

from .builders import outline_bytes
from .registry import write


def make() -> None:

    def seed(name: str, outline: bytes, size: float = 87.5, units: int = 1000, rows: int = 16) -> None:
        write("outline", name, bytes([rows - 1]) + struct.pack("<HH", round(size * 16), units) + outline)

    def box(left: int, bottom: int, right: int, top: int) -> list[tuple[int, int, int]]:
        return [(left, bottom, 0), (left, top, 0), (right, top, 0), (right, bottom, 0)]

    def round_one(radius: int, backwards: bool = False) -> list[tuple[int, int, int]]:
        k = radius * 5523 // 10000
        points = [(radius, 0, 0), (radius, k, 2), (k, radius, 2), (0, radius, 0), (-k, radius, 2), (-radius, k, 2),
                  (-radius, 0, 0), (-radius, -k, 2), (-k, -radius, 2), (0, -radius, 0), (k, -radius, 2),
                  (radius, -k, 2)]
        return [(x, -y, kind) for x, y, kind in points] if backwards else points

    # A capital letter as a font has one: an outer contour, and a counter
    # that winds the other way, in curves of the second degree.
    letter = [[(60, 0, 0), (60, 714, 0), (330, 714, 0), (560, 714, 1), (560, 530, 0), (560, 400, 1), (440, 370, 0),
               (600, 340, 1), (600, 190, 0), (600, 0, 1), (350, 0, 0)],
              [(150, 400, 0), (310, 400, 0), (460, 400, 1), (460, 530, 0), (460, 640, 1), (320, 640, 0),
               (150, 640, 0)]]
    seed("a-letter", outline_bytes(letter))
    seed("a-letter-a-row-at-a-time", outline_bytes(letter), size=141, rows=1)
    seed("a-letter-as-large-as-may-be", outline_bytes(letter), size=357, rows=7)
    seed("a-letter-too-large", outline_bytes(letter), size=400)
    seed("a-letter-at-a-size-that-is-none", outline_bytes(letter), size=0)
    seed("a-letter-at-a-size-past-the-largest", outline_bytes(letter), size=2000)
    seed("a-letter-of-no-units", outline_bytes(letter), units=0)
    seed("a-letter-of-many-units", outline_bytes(letter), units=65535, size=1024)
    seed("a-letter-smaller-than-a-pixel", outline_bytes(letter), size=1)
    seed("a-box-on-whole-pixels", outline_bytes([box(0, 0, 512, 512)]), size=20, units=1024)
    seed("a-box-below-and-left-of-the-pen", outline_bytes([box(-300, -250, 200, 100)]), size=33.3)
    seed("a-ring-of-curves-of-the-third-degree", outline_bytes([round_one(480), round_one(300, True)]), size=97.3,
         rows=5)
    seed("a-ring-filled-in", outline_bytes([round_one(480), round_one(300)]), size=64, rows=3)
    seed("begun-off-the-outline", outline_bytes([[(100, 0, 1), (100, 100, 0), (0, 0, 0)],
                                                 [(300, 0, 1), (300, 100, 1), (200, 100, 1), (200, 0, 1)]]), size=120)
    seed("ended-off-the-outline", outline_bytes([[(0, 0, 0), (400, 0, 0), (400, 400, 1)],
                                                 [(500, 0, 0), (900, 0, 0), (900, 200, 2), (700, 400, 2)]]))
    seed("one-point-and-no-points", outline_bytes([[(10, 10, 0)], [], [(50, 50, 1)]]))
    seed("nothing", b"")
    seed("no-contours", outline_bytes([]))
    seed("points-as-far-out-as-may-be", outline_bytes([[(0, 0, 0), (30000, -30000, 0), (60000, -60000, 0),
                                                       (59999, -59999, 0)]]), size=1, units=65535)
    seed("a-thousand-points", outline_bytes([[(i % 97 * 9, i % 89 * 8, 0) for i in range(1024)]]), size=60)
    seed("a-point-too-many", outline_bytes([[(i % 97 * 9, i % 89 * 8, 0) for i in range(1024)], [(5, 5, 0)]]))
    sound = outline_bytes(letter)
    seed("cut-short", sound[:-3])
    seed("cut-short-in-its-second-contour", sound[:-9], rows=2)
    seed("more-contours-than-bytes", bytes([9]) + sound[1:])
    seed("more-points-than-bytes", bytes([1, 200]) + sound[2:])
    seed("a-point-of-no-kind", bytes([1, 2, 0, 0, 3, 5]))
    seed("a-number-of-four-bytes", bytes([1, 1, 0x80, 0x80, 0x80, 1, 0]))
    seed("a-number-of-three-bytes", bytes([1, 2, 0, 0, 0x80, 0x80, 1, 0x80, 0x80, 2]))
    seed("a-curve-of-the-third-degree-with-one-point", outline_bytes([[(0, 0, 0), (500, 0, 0), (500, 500, 2),
                                                                      (0, 500, 0)]]))
    seed("a-curve-of-the-third-degree-with-three", outline_bytes([[(0, 0, 0), (500, 0, 2), (500, 500, 2),
                                                                  (0, 500, 2), (0, 250, 0)]]))
    seed("begun-with-a-curve-of-the-third-degree", outline_bytes([[(500, 0, 2), (500, 500, 2), (0, 0, 0)]]))
    seed("a-second-contour-that-is-none", outline_bytes([box(0, 0, 300, 300), [(400, 0, 0), (500, 0, 2)]]), rows=4)
