"""The seeds of the fuzz target face_measure (tests/fuzz/face_measure_fuzz.cpp).

Its input: byte 0 (the style, the fallback face), then text with a byte of 0 at each cut.
"""

from __future__ import annotations

from .registry import write


def make() -> None:

    def seed(name: str, written: bytes, *, style: int = 0, fallback: bool = True, small: bool = False,
             oldstyle: bool = False, spacing: int = 0) -> None:
        """`style` is which of the target's four styles the text is in; `small`, whether it is in small capitals;
        `oldstyle`, whether it has old-style figures; `spacing`, which of the target's amounts of letter spacing
        it has."""
        write("face_measure", name,
              bytes([style | (0 if fallback else 4) | (8 if small else 0) | (16 if oldstyle else 0) | (spacing << 5)]) +
              written)

    seed("a-word", b"hyphenation")
    seed("a-word-cut-in-pieces", b"hy\0phen\0ation")
    # Letters that the serif joins in ligatures: two f's and an i, an f and
    # an i, two f's, an f and an l.
    seed("letters-joined", b"office\0waffle\0fish\0offline\0fffi")
    seed("cut-inside-a-ligature", b"of\0fice")
    seed("cut-twice-inside-a-ligature", b"of\0f\0ice")
    seed("cut-after-two-letters-of-three", b"off\0ice")
    seed("glyphs-that-fall-in-a-letter-later", b"of\0fline")
    # Letters whose glyphs after a cut never come back into line with those
    # of the whole text: the serif joins an a and a b, and a b and an a.
    seed("glyphs-that-never-fall-in", b"a\0" + b"ba" * 20)
    seed("glyphs-that-fall-in-at-the-end", b"a\0baba")
    seed("nothing-but-f", b"f\0" + b"f" * 29)
    seed("nine-f", b"f\0ffffffff")
    seed("ten-f", b"f\0fffffffff")
    seed("letters-before-a-cut-that-is-given-up", b"of\0" + b"f" * 29)
    # A ligature narrower than its last letter, so that the text before a
    # later cut measures less than the text before an earlier one; and one
    # wider than its letters with a hyphen between them.
    seed("a-ligature-narrower-than-its-last-letter", b"x\0a\0b\0x")
    seed("a-ligature-wider-than-its-letters-and-a-hyphen", b"b\0a\0b\0ab")
    seed("three-a-and-fewer", b"aa\0aa\0a\0aaa\0ab\0a")
    seed("kerned", b"kz\0k\0zk\0q\0u\0kk\0k")
    seed("kerned-with-the-hyphen", b"af\0b\0f\0ab\0c")
    seed("a-ligature-kerned", b"c\0fi\0c\0f\0ic")
    seed("italic", b"of\0f\0ice\0kz\0k\0f", style=1)
    seed("a-style-with-no-face", b"of\0fice", style=2)
    seed("a-style-past-the-last", b"of\0fice", style=3)
    # In small capitals: the serif's small capitals of a to h, kerned, and
    # the letters past them as written, never the fallback's small i; in
    # the italic, which has none; in a style with no face of its own, which
    # uses the serif's; and in a style past the last one there can be, which
    # has no face at all.
    seed("in-small-capitals", b"abba\0ccfi\0hij\0Ab", small=True)
    seed("in-small-capitals-in-italic", b"abba\0fi", style=1, small=True)
    # In the italic, which has no small capitals: a j, which the italic draws as
    # its capital J, kerned against an a; a k, which the fallback draws as its
    # K; and a J and a K as written. In the serif, a j and a k as written.
    seed("capitals-for-small-capitals-the-face-lacks", b"ja\0kz\0Ja\0K", style=1, small=True)
    seed("no-capitals-in-a-face-with-small-capitals", b"ja\0kz", small=True)
    seed("in-small-capitals-with-no-face-of-its-own", b"ab\0ba", style=2, small=True)
    seed("in-small-capitals-past-the-last", b"ab\0ba", style=3, small=True)
    # With old-style figures: the serif's old-style figures of 0 to 4, two
    # 1s kerned, and the figures past them as written, never the fallback's
    # old-style 5; with small capitals too; in the italic, which has none;
    # and in a style with no face of its own.
    seed("with-oldstyle-figures", b"1911\0" + b"2025\0" + b"56\0" + b"0a1", oldstyle=True)
    seed("with-oldstyle-figures-and-small-capitals", b"ab12\0cd34\0" + b"9h", small=True, oldstyle=True)
    seed("with-oldstyle-figures-in-italic", b"1911\0" + b"20", style=1, oldstyle=True)
    seed("with-oldstyle-figures-with-no-face-of-its-own", b"11\0" + b"34", style=2, oldstyle=True)
    # With letter spacing, letters are not joined; with less than none, the
    # pen stops where it would go back. A mark follows its letter with no
    # spacing between them, and a run of blanks is one gap.
    for which, of in ((1, "a-pixel"), (2, "four-pixels"), (4, "less-a-pixel"), (6, "less-more-than-a-letter"),
                      (7, "less-far-more")):
        seed(f"letters-apart-by-{of}", b"of\0f\0ice\0kz\0kk\0f-a", spacing=which)
    seed("letters-apart-in-italic", b"of\0fice\0kz\0k", style=1, spacing=3)
    seed("letters-apart-past-the-last", b"of\0fice", style=3, spacing=3)
    seed("marks-and-blanks-apart", "e\u0301\0\u0301a\u00a0\u00a0\0\u2002\u00a0a\u00a0\0b\u00ad\u00a0".encode(), spacing=2)
    seed("marks-and-blanks-closer", "e\u0301\0\u0301a\u00a0\u00a0\0\u2002\u00a0a\u00a0\0b\u00ad\u00a0".encode(), spacing=5)
    seed("marks-and-blanks", "e\u0301a\u00a0\u00a0\0\u2002\u00a0a".encode())
    seed("from-the-fallback", "αγ\0δε\0f\0δ\0ε\0a".encode())
    seed("without-the-fallback", "αγ\0δ\0ε".encode(), fallback=False)
    seed("from-the-fallback-in-italic", "fi\0δ\0εf\0i".encode(), style=1)
    seed("not-drawn", "f\u00ad\0i\0f\u200bf\0\u00ad\0\u200b\0f\u00ad".encode())
    # The other characters that are never drawn: a word joiner and U+FEFF
    # between letters that are kerned and between letters that are joined,
    # a zero width non-joiner, a variation selector, the first and the last
    # character of each range of them, and the characters on either side of
    # a range, which are drawn.
    seed("a-word-joiner-between-letters", "z\u2060k\0f\ufeffi\0f\u2060\0fi\0k\ufeff\0k\u200cz".encode())
    seed("never-drawn",
         "a\ufe0e\0\u034f\u061c\0b\u200e\u200f\u202a\u202e\0\u2064\u206f\ufff8\0\U0001bca0\U0001d17a\0\U000e0001\U000e0fffc"
         .encode())
    seed("beside-the-never-drawn", "\u200a\u2010\0\u2029\u202f\0\u205f\u2070\0\ufdff\ufe10\0\ufffd\U000e1000".encode())
    seed("the-ligatures-own-characters", "\ufb01\0c\0c\0\ufb01\ufb02\0f".encode())
    seed("not-utf-8", b"f\xff\0i\0\xc3\0\xa9\0\xe2\x80\0of\xf0\0fice\xed\xa0\x80")
    seed("cut-inside-a-character", b"\xc3\0\xa9ffi\xe2\0\x80\0\x8bf")
    seed("a-cut-after-every-letter", b"\0".join(bytes([letter]) for letter in b"offafficabababaaaakzkfi" * 3))
    seed("a-long-stretch", b"office" * 60)
    seed("only-cuts", b"\0\0\0")
    write("face_measure", "nothing", b"")
