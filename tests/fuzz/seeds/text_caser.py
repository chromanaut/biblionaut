"""The seeds of the fuzz target text_caser (tests/fuzz/text_caser_fuzz.cpp).

Its input: byte 0 (the transform, and the room of each call beyond the least),
byte 1 (bytes passed), then text.
"""

from __future__ import annotations

from .registry import write


def make() -> None:

    def text(name: str, written: str | bytes, transform: int, room: int = 0, passed: int = 0) -> None:
        write("text_caser", name, bytes([transform | (room << 2), passed]) +
              (written.encode() if isinstance(written, str) else written))

    words = "don't jean-paul 3rd (hello) l\u00b7l\u00ed \u201cquoted\u201d it\u2019s e.g. hy\u00adphen e\u0301t\u00e9"
    text("uppercase-with-letters-that-grow", "stra\u00dfe \u01c6ungla \u0390 \u1fb7 \ufb03 \u0149 \u0250", 1)
    text("lowercase-with-a-dotted-capital", "\u0130STANBUL \u03a3\u039f\u03a6\u039f\u03a3 \u1e9e \u2c6f \u023a", 2)
    text("capitalize-words", words, 3, room=3)
    text("capitalize-after-passed-text", "it' s" + words, 3, passed=3)
    text("none-copies-the-text", words, 0, room=15)
    text("bytes-that-are-not-utf8", b"a\xffb \xc3 c \xed\xa0\x80d \xf0\x9f\x98", 3, passed=4)
    text("georgian-and-cherokee", "\u10d0\u10d1 \u13a0\u13a1 \uab70 \U0001e922 \U00010428", 1, room=1)
    text("nothing", b"", 1)
