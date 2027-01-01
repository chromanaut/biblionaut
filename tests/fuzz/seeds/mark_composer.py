"""The seeds of the fuzz target mark_composer
(tests/fuzz/mark_composer_fuzz.cpp).

Its input: byte 0 (the length of a piece minus one, whether pieces end between
characters, and how often to flush), then text.
"""

from __future__ import annotations

from .registry import write


def make() -> None:

    def text(name: str, written: str | bytes, piece: int = 4, whole: bool = True, let_go: int = 0) -> None:
        choices = (piece - 1) | (0x10 if whole else 0) | (let_go << 5)
        write("mark_composer", name, bytes([choices]) + (written.encode() if isinstance(written, str) else written))

    text("letters-and-marks-apart", "cafe\u0301 e\u0302\u0323 A\u030a n\u0303o o\u0308 q\u0301 \u1eb9\u0301.")
    text("letters-and-marks-cut-anywhere", "Cafe\u0301 au lait, cre\u0300me bru\u0302le\u0301e.", piece=1, whole=False)
    text("hangul-by-its-letters", "\u1100\u1161\u11a8 \u1112\u1161\u11ab \uac00\u11a8 \uac01\u11a8", piece=2)
    text("arabic-marks-out-of-order", "\u064a\u0651\u064b\u0627 \u0644\u0651\u064e \u0632\u0651\u0650", piece=3)
    text("characters-that-are-one-already",
         "\u2329x\u232a \u1f77 \u2001 \u212b \u0958 \uf900 \u00ea\u0323 \u00e9\u0301", piece=5)
    text("more-marks-than-compose", "a" + "\u0308" * 31 + "\u0323" + "e" + "\u0301" * 40 + "\u0323.", piece=16)
    text("let-go-of-between-a-letter-and-its-mark", "a\u0301b\u0302c\u0303", piece=1, let_go=1)
    text("let-go-of-every-third-piece", "o\u0308u\u0308 a\u0300e\u0301", piece=2, let_go=3)
    text("bytes-that-are-none", b"a\xff\xcc\x81 \xe2\x82 e\xcc \xcc\x81\xc0\xaf", piece=3, whole=False)
    text("other-scripts", "\u039a\u03b1\u03bb\u03b7\u03bc\u03ad\u03c1\u03b1 \u0438\u0306 \u4e2d\u6587 "
         "\u0915\u093c \u0b47\u0b3e \u0dd9\u0dcf \u0bc6\u0bbe \u3046\u3099 \U0001d400 \U00011099\U000110ba \U0001f600",
         piece=7)
    text("nothing", b"")
