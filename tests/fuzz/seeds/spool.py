"""The seeds of the fuzz target spool (tests/fuzz/spool_fuzz.cpp).

Its input: byte 0 (the picture's width, the rows in a band, the number of bands,
and which of its reads the store fails), then the recording's chunks, each after
the number of its band.
"""

from __future__ import annotations

import random
import struct

from .registry import write

CHUNK = 512
END = 0xC0
# The furthest place, in 256ths of a pixel, at which the writer can end a line.
FURTHEST = 134217728


def make() -> None:
    """Makes recordings from the records that draw/src/spool.cpp describes:
    valid ones with every kind of record, and some that the writer never makes."""

    def seed(name: str, *chunks: tuple[int, bytes], width: int = 2, rows: int = 2, bands: int = 0, fails: int = 0) -> None:
        """The numbers select from the target's lists. `width` selects 1, 40,
        480, or 3,000 pixels, `rows` 1, 5, 16, or 64 rows, and `bands` 1, 2, 3,
        or 64 bands. `fails` makes no read fail, or the first, the second, or
        the fifth."""
        recording = b""
        for number, (band, records) in enumerate(chunks):
            assert len(records) <= CHUNK, name
            last = number == len(chunks) - 1
            recording += bytes([band]) + (records if last else records.ljust(CHUNK, bytes([END])))
        write("spool", name, bytes([width | (rows << 2) | (bands << 4) | (fails << 6)]) + recording)

    def short(dx: int, dy: int) -> bytes:
        return bytes([dx & 0x7F, dy & 0xFF])

    def middle(dx: int, dy: int) -> bytes:
        return (0x800000 | ((dx & 0x7FF) << 11) | (dy & 0x7FF)).to_bytes(3, "big")

    def move_on(dx: int, dy: int) -> bytes:
        return b"\xc1" + ((dx & 0xFFF) | ((dy & 0xFFF) << 12)).to_bytes(3, "little")

    def move(x: int, y: int) -> bytes:
        return b"\xc2" + (x & 0xFFFFFF).to_bytes(3, "little") + (y & 0xFFFFFF).to_bytes(3, "little")

    def move_far(x: int, y: int) -> bytes:
        return b"\xc3" + struct.pack("<2i", x, y)

    def line_on(dx: int, dy: int) -> bytes:
        return b"\xc4" + struct.pack("<2h", dx, dy)

    def line_far(x: int, y: int) -> bytes:
        return b"\xc5" + struct.pack("<2i", x, y)

    def pixels(count: float) -> int:
        return int(count * 256)

    def box(left: float, top: float, right: float, bottom: float) -> bytes:
        return struct.pack("<4i", *(int(edge * 4096) for edge in (left, top, right, bottom)))

    def fill(gray: int = 0, opacity: int = 255, rule: int = 0, within: bytes = b"") -> bytes:
        return bytes([0xC7 if within else 0xC6, rule, gray, opacity]) + within

    def ramp(stops: list[tuple[int, int, int]], *, at: int = 0, across: int = 40000, down: int = 900000, spread: int = 0,
             count: int | None = None, within: bytes = b"", opacity: int = 255, rule: int = 0) -> bytes:
        record = bytes([0xC9 if within else 0xC8, rule, opacity, 0]) + struct.pack("<3q", at, across, down)
        record += bytes([len(stops) if count is None else count, spread])
        for offset, gray, alpha in (stops + [(0, 0, 0)] * 8)[:8]:
            record += struct.pack("<iBB", offset, gray, alpha)
        return record + within

    one = 16777216
    square = (move(pixels(10), pixels(2)) + line_on(0, pixels(9)) + line_on(pixels(20), 0) + line_on(0, -pixels(9)))
    slanted = (move_on(300, -500) + middle(700, 1000) + short(-60, 100) + short(33, -128) + line_far(pixels(200), pixels(3)) +
               move_on(-2048, 2047))
    stops = [(0, 0, 255), (one // 3, 255, 128), (one // 3, 90, 255), (one, 200, 0)]
    everything = (square + fill(0x55) + slanted + fill(0, 128, 1, box(12.5, 1.25, 180, 9)) + square + ramp(stops) +
                  square + ramp(stops, spread=1, opacity=77, within=box(-3, 4.5, 21, 90)) + square + ramp(stops, spread=2))
    seed("every-kind-of-record", (0, everything))
    seed("every-kind-of-record-in-a-narrow-picture", (0, everything), width=0, rows=1)
    seed("every-kind-of-record-in-a-tall-band", (0, everything), width=1, rows=3)
    # Bands whose chunks alternate, and lines that continue from one chunk into
    # the band's next.
    seed("bands-with-chunks-in-turn", (0, square), (2, move(0, pixels(33)) + middle(900, 1000)), (0, fill(0x20)),
         (1, move(pixels(5), pixels(18)) + line_on(900, 2000)), (2, middle(-900, 1000) + fill(0x90)), (1, fill()), bands=2)
    seed("the-last-of-many-bands", (63, move(0, pixels(63)) + line_on(0, 200) + fill()), (0, square + fill()), rows=0, bands=3)
    seed("lines-that-no-filling-consumes", (0, square), (0, slanted))
    seed("fillings-with-no-lines", (0, fill() + ramp(stops) + fill(0x80, 3, 1)))
    seed("an-empty-chunk", (0, b""), (0, square + fill()))
    # Lines at, or to, the furthest places that the writer can record.
    seed("lines-as-far-as-they-go", (0, move_far(-FURTHEST, -FURTHEST) + line_far(FURTHEST, FURTHEST) + fill() +
                                     move_far(FURTHEST, -FURTHEST) + line_far(-FURTHEST, FURTHEST) + fill(0x44) +
                                     move_far(pixels(9), FURTHEST) + line_far(pixels(8), -FURTHEST) + fill(0x66)), width=3)
    # Lines to places that are further, which only damage produces.
    seed("a-line-across-every-number", (0, move_far(-2**31, -2**31) + line_far(2**31 - 1, 2**31 - 1) + fill()))
    seed("two-lines-across-every-number", (0, move(0, 0) + line_far(-2**31, -2**31) + line_far(2**31 - 1, 2**31 - 1) + fill()))
    seed("a-line-to-further-than-any-place", (0, square + line_far(FURTHEST + 1, 0) + fill()))
    seed("steps-to-further-than-any-place", (0, move_far(0, FURTHEST - 40) + short(0, 40) + short(3, 1) + fill()))
    seed("a-move-to-further-than-any-place", (0, move_far(-FURTHEST, 0) + move_on(-1, 0) + fill()))
    # Damage within the records.
    seed("a-line-from-nowhere", (0, short(4, 4) + fill()))
    seed("a-move-from-nowhere", (0, move_on(4, 4) + fill()))
    seed("a-line-from-nowhere-in-a-second-chunk", (0, square + fill()), (1, short(1, 50)), bands=1)
    seed("no-kind-of-record", (0, square + b"\xca" + bytes(20)))
    seed("a-rule-there-is-none-of", (0, square + fill(rule=2)))
    seed("a-spread-there-is-none-of", (0, square + ramp(stops, spread=3)))
    seed("more-stops-than-a-ramp-has", (0, square + ramp(stops, count=9)))
    seed("a-ramp-with-no-stops", (0, square + ramp([])))
    seed("a-ramp-of-the-furthest-numbers",
         (0, square + ramp([(-2**31, 0, 255), (2**31 - 1, 255, 0), (5, 9, 9)], at=2**63 - 1, across=-2**63, down=2**63 - 1) +
          square + ramp([(0, 3, 3), (1, 250, 250)], at=-2**63, across=2**63 - 1, down=-2**63, spread=1,
                        within=struct.pack("<4i", -2**31, -2**31, 2**31 - 1, 2**31 - 1))))
    lines = b"".join(short(n % 60, 100 if n % 2 else -100) for n in range(252))
    seed("a-record-past-the-chunk-s-end", (0, move(0, 300) + lines + b"\xc6"))
    seed("a-store-that-fails-at-once", (0, square + fill()), fails=1)
    seed("a-store-that-fails-at-the-second-chunk", (0, square), (0, fill()), fails=2)
    seed("a-store-that-fails-in-the-second-replay", (0, square + fill()), (1, move(0, pixels(20)) + line_on(0, 90) + fill()),
         bands=1, fails=3)
    # More fills of the widest band than the target lets the filler do.
    full = move(0, 0) + line_on(0, 4096) + fill(1, 9)
    seed("more-fillings-than-are-replayed", *[(0, full * (CHUNK // len(full)))] * 6, width=3, rows=2)
    rng = random.Random(3)
    seed("random-bytes", *[(rng.randrange(2), bytes(rng.randrange(256) for _ in range(CHUNK))) for _ in range(3)], bands=1)
