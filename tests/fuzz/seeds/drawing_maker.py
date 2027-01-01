"""The seeds of the fuzz target drawing_maker
(tests/fuzz/drawing_maker_fuzz.cpp).

Its input: byte 0 (the levels, the bytes per read, the memory for cells, and
whether the store fails), the width and the height of the picture to make, then
a file.
"""

from __future__ import annotations

from .registry import write, made_for


def make() -> None:
    """Makes seeds from the svg target's drawings, in several sizes: some that
    the maker draws in memory and some from a recording, with much and little
    memory for a band, and one with a store that fails."""

    def seed(name: str, file: bytes, width: int, height: int, level: int = 2, read: int = 3, cells: int = 0,
             fails: bool = False) -> None:
        write("drawing_maker", name, bytes([level | (read << 3) | (cells << 5) | (0x80 if fails else 0),
                                            width, height]) + file)

    shapes = [(39, 23), (159, 105), (89, 89), (20, 159), (120, 80), (159, 159), (7, 4)]
    drawings = made_for("svg")
    for number, (name, data) in enumerate(drawings[:30]):
        width, height = shapes[number % len(shapes)]
        seed(name, data[2:], width, height, level=number % 8, read=number % 4, cells=(1 if number % 3 == 1 else 0))
    held = dict(drawings)["long-path-data-held-until-its-tag-ends"][2:]
    seed("long-path-data-held-until-its-tag-ends", held, 159, 105, read=1)
    drawing = drawings[0][1][2:]
    # With six rows per band, this drawing needs more chunks than the 16 after
    # which the store fails.
    seed("a-store-that-fails", drawing, 159, 159, cells=2, fails=True)
    seed("bands-of-a-few-rows", drawing, 159, 100, cells=2)
    seed("no-memory-for-a-band", drawing, 159, 159, cells=3)
    seed("no-size", drawing, 0, 40)
    seed("nothing", b"", 40, 40)
