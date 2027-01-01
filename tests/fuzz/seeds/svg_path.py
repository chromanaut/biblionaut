"""The seeds of the fuzz target svg_path (tests/fuzz/svg_path_fuzz.cpp).

Its input: bytes 0 and 1 (how the target splits the data and the picture, and
how it draws the path), then path data.
"""

from __future__ import annotations

from .registry import write


def make() -> None:

    def seed(name: str, data: bytes, piece: int = 0, commands: int = 0, matrix: int = 0, even_odd: bool = False,
             tolerance: int = 0, rows: int = 0, keep: bool = False) -> None:
        first = piece | (commands << 3) | (matrix << 5) | (0x80 if even_odd else 0)
        second = tolerance | (rows << 2) | (0x20 if keep else 0)
        write("svg_path", name, bytes([first, second]) + data)

    every = (b"M10 4h20v8H10zm4 2l3 3 3-3q2 4 4 0t4 0c1 2 3 2 4 0s3-2 4 0a5 3 30 1 0 3 3A2 2 0 0 1 20 22"
             b"Q8 26 6 18T12 10C14 2 30 2 34 12S20 30 8 20V8H4z")
    seed("every-command", every)
    seed("every-command-a-byte-and-a-command-at-a-time", every, piece=1, commands=1, rows=1, keep=True)
    seed("every-command-through-a-matrix", every, piece=4, commands=2, matrix=2, tolerance=1, rows=4)
    seed("every-command-as-large-as-can-be", every, piece=3, commands=3, matrix=3, rows=3, keep=True)
    seed("numbers-run-together", b"M1.5.5L10-5 .5.5e1,2E-1 1e1 9", piece=2)
    seed("an-arc's-flags-run-together", b"M4 4a6 6 0 0112 12 6 6 0 10-12-12z", rows=2, keep=True)
    seed("a-circle", b"M36 14A12 12 0 0 1 24 26A12 12 0 0 1 12 14A12 12 0 0 1 24 2A12 12 0 0 1 36 14Z", tolerance=3, rows=5)
    seed("a-star-that-crosses-itself", b"M20 2L31 26 4 10H36L9 26Z", even_odd=True, rows=6, keep=True)
    seed("one-outline-inside-another", b"M2 2h36v24h-36zM8 8v12h24v-12zM14 12h12v4h-12z", even_odd=True, matrix=1, rows=1)
    seed("drawn-on-after-it-was-closed", b"M5 5L15 15zl20 0 0 8zZ m3 3 h4", piece=5, commands=1)
    seed("an-arc-of-enormous-radius", b"M2 2a17394593339182234 17394593339182234 0 0 0 30 20L2 22z", rows=7)
    seed("arcs-that-cannot-be-as-asked", b"M5 5a1 1 0 0 0 30 0a0 5 0 0 1 0 10A-9-4 400 1 1 5 5z", tolerance=2, rows=2)
    seed("far-outside-the-picture", b"M-500000-500000L500000 500000 20 9e9C-9e9 0 9e9 0 20 14z", matrix=1, rows=3, keep=True)
    seed("many-small-steps", b"M2 2" + b"l.1.05" * 200 + b"H2z", piece=6, commands=3, rows=4, keep=True)
    seed("a-mistake-part-of-the-way", b"M2 2h20v20 L1 1 L2,,2 h9", piece=2, commands=2)
    seed("not-path-data", b"L1 2 K 3")
    seed("nothing", b"")
