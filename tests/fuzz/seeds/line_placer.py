"""The seeds of the fuzz target line_placer (tests/fuzz/line_placer_fuzz.cpp).

Its input: byte 0 (whether the line shows a hyphen, whether there is a fallback
face, and the extra width), then a line's text. In the text, a byte of 1, 2, or
3 changes the style, a byte of 4, 5, or 6 gives the current style letter
spacing, a byte of 7 changes to a style that represents a picture, and a zero
byte cuts the text into pieces.
"""

from __future__ import annotations

from .registry import write


def make() -> None:

    def seed(name: str, written: bytes, *, hyphen: bool = False, fallback: bool = True, spread: int = 0) -> None:
        write("line_placer", name, bytes([(1 if hyphen else 0) | (0 if fallback else 2) | (spread << 2)]) + written)

    seed("a-line", b"the quick brown fox jumps over the lazy dog")
    seed("a-line-spread", b"the quick brown fox jumps over the lazy dog", spread=13)
    seed("a-line-spread-by-less-than-its-places", b"a b c d e f g h i j k l", spread=3)
    seed("spread-with-no-place", b"hyphenation", spread=40)
    seed("one-place", b"quick fox", spread=63)
    seed("ends-with-a-hyphen", b"the quick hyphen", hyphen=True)
    seed("a-hyphen-kerned", b"so of", hyphen=True)
    seed("a-hyphen-after-a-ligature", b"a puff", hyphen=True)
    seed("a-hyphen-in-italic", b"the \x02quick elf", hyphen=True)
    seed("ends-with-a-space", b"the quick ", hyphen=True, spread=5)
    seed("kerned", b"quo kz zk kk quiz")
    seed("kerned-across-pieces", b"q\0uo k\0z z\0k k\0k")
    seed("letters-joined", b"office waffle fish fffi")
    seed("joined-across-pieces", b"of\0fice wa\0f\0f\0le f\0i\0sh")
    seed("styles", b"plain \x02italic \x01plain \x03of no face \x01plain")
    seed("a-style-inside-a-word", b"qu\x02ick\x01ly of\x02f\x01ice k\x03z")
    seed("a-style-inside-a-character", b"caf\xc3\x02\xa9 \x01na\xc3\0\xafve")
    seed("spaces-of-two-styles", b"a \x02 \x01 b\x02 \x01c", spread=7)
    seed("runs-of-spaces", b"a  b \t c\r\rd \n e", spread=9)
    seed("begins-with-spaces", b"   a b", spread=4)
    seed("nothing-but-spaces", b"  \t  ", spread=11, hyphen=True)
    seed("letters-apart", b"\x04office quo \x02\x05fife kz\x01 so of", hyphen=True, spread=9)
    seed("letters-apart-across-pieces", b"\x04of\0f\0ice q\0uo \x02k\0z\x01k", spread=2)
    seed("letters-on-one-another", b"\x06quick \x03fox \x02\x06jumps", hyphen=True, spread=4)
    seed("a-long-stretch-apart", b"\x04" + b"b" * 251 + b"quiz" + b"k" * 300, hyphen=True)
    seed("marks-and-blanks-apart", "\x04e\u0301 a\u00a0\0\u00a0b\u00a0 \x02\x05e\0\u0301\u00a0\u00a0".encode(), hyphen=True)
    # Combining marks: U+0304 is above its letter, U+0323 below it, U+0338
    # through it, and U+0361 over two letters. The font draws U+0301 in the rows
    # of its letter.
    seed("marks-on-letters", "e\u0304x p\u0323 k\u0338u t\u0361s\u0301".encode(), spread=5)
    seed("two-marks-on-a-letter", "p\u0323\u0323\u0304\u0301 \x02p\u0304\u0304\u0323q".encode())
    seed("marks-after-a-ligature-and-a-blank", "fi\u0304 ffi\u0323 a\u00a0\u0304 qu\u0304 \x02kz\u0304".encode())
    seed("marks-with-no-letter", "\u0304a \u0323b\u0304 \u0304\u200b\u0304 c\x02\u0304\x01d\0\u0304 \x07\u0304\x01\u0304".encode())
    seed("marks-apart", "\x04o\u0304-\u0304 \x02\x06z\u0304k\u0361z".encode(), hyphen=True)
    seed("a-long-stretch-of-marks", b"b" * 247 + "\u0304p\u0323\u0304a".encode() + "\u0304".encode() * 60)
    seed("from-the-fallback", "αγ α\0γ f\x02α\x01γ".encode())
    seed("without-the-fallback", "αγ a".encode(), fallback=False)
    seed("not-drawn", "q\u00adu f\u200bi k\u2060z of\u00ad".encode(), hyphen=True)
    seed("only-what-is-not-drawn", "\u00ad\u200b \u2060".encode(), hyphen=True, spread=3)
    seed("not-utf-8", b"f\xff i\xc3 \xa9 \xe2\x80 of\xf0 fice\xed\xa0\x80", hyphen=True)
    seed("a-long-stretch", b"b" * 251 + b"quiz" + b"k" * 300, hyphen=True)
    seed("a-long-stretch-that-ends-inside-a-character", b"b" * 251 + "éééé".encode() + b"q" * 260 + "é".encode())
    seed("a-long-stretch-of-two-styles", b"k" * 200 + b"\x02" + b"z" * 300 + b"\x01k")
    # The placer cuts this stretch where its buffer is full, inside a character
    # that has more bytes than a character may have. A byte in another style
    # then continues the character, and stays in the character's style.
    seed("a-character-cut-in-a-long-stretch", b"b" * 251 + b"\xf0\x80\x80\x80\x02\x80 k")
    seed("a-cut-after-every-byte", b"\0".join(bytes([byte]) for byte in b"quo office kz fi of f i"), spread=6)
    seed("only-cuts-and-styles", b"\0\x02\0\x01\x03\0")
    # Inline pictures: between words, inside a word, side by side, at the line's
    # start, and at its end, where the line shows no hyphen. Also with letter
    # spacing, which does not affect them, and before bytes that continue a
    # character.
    seed("pictures", b"a \x07\x1a\x01 b\x07\x1a\x01c q\x07\x1a\x1a\x01u", spread=5)
    seed("a-picture-first-and-last", b"\x07\x1a\x01of\x07\x1a", hyphen=True)
    seed("a-picture-apart", b"\x04k\x07\x1a\x01k \x07\x1a \x01z", spread=2)
    seed("after-a-picture", b"o\x07\x1a\x80\x01\x80\xa9f\x07\x80\x01i", hyphen=True)
    write("line_placer", "nothing", b"")
