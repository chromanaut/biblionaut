"""The seeds of the fuzz target face_setting (tests/fuzz/face_setting_fuzz.cpp).

Its input: six bytes (the reader's choices, the image, and the page), then
queries.
"""

from __future__ import annotations

import struct

from .registry import declared, write


def make() -> None:

    def head(*, sans: bool = False, body: int = 1, image: int = 0, at_a_time: bool = False, size: int = 20,
             width: int = 400, height: int = 75, room: int = 255, beside: int = 0) -> bytes:
        """`body` is 0 for an unknown body class, 1 for serif, and 2 for sans.
        `height` is an eighth of the page's height. `room` is in units of 256
        bytes. `beside` selects the room beside the page's text: 0 for as much
        as any marker needs, 1 for none, 2 for 8 pixels, and 3 for 24."""
        choices = (1 if sans else 0) | (body << 1) | (image << 3) | (0x20 if at_a_time else 0) | (beside << 6)
        return bytes([choices, size]) + struct.pack("<H", width) + bytes([height, room])

    def length(em: int = 0, px: int = 0, percent: int = 0) -> bytes:
        """Each amount is a signed byte that represents 257 times its value."""
        return struct.pack("<bbb", em, px, percent)

    def block(size: int = 1000, *, multiple: int | None = None, line: bytes | None = None, indent: bytes = b"",
              left: bytes = b"", right: bytes = b"", before: bytes = b"", after: bytes = b"",
              heading: bool = False, marker: int | None = None, number: int = 1, from_right: bool = False,
              outer: tuple = (), drop_cap: bool = False) -> bytes:
        """`marker` is the marker as a record stores it, or None for no marker.
        `outer` has the markers of the items around the block's own, nearest
        first, each as its marker, its number, and its length. `drop_cap` is
        true for a block whose record marks a drop cap."""
        form = ((1 if multiple is not None or line is not None else 0) | (2 if multiple is not None else 0)
                | (4 if heading else 0) | ((marker + 1) << 3 if marker is not None else 0)
                | (0x80 if from_right else 0))
        written = bytes([16 if drop_cap else 0]) + struct.pack("<H", size) + bytes([form])
        written += struct.pack("<H", multiple) if multiple is not None else b""
        for one in (line or b"", indent, left, right, before, after):
            written += one or length()
        if marker is not None:
            written += struct.pack("<I", number) + bytes([len(outer)])
            for kind, outer_number, offset in outer:
                written += bytes([kind]) + struct.pack("<H", outer_number) + offset
        return written

    def run(bits: int = 0, family: int = 0, size: int = 1000, spacing: int = 0) -> bytes:
        """`spacing`, from -16 to 15, represents eight times its cube, in
        thousandths of the reader's size."""
        return bytes([1, bits, family | ((spacing & 31) << 3)]) + struct.pack("<H", size)

    def picture(declared: bytes, wide: int, high: int, of: int) -> bytes:
        return bytes([2]) + declared + struct.pack("<HH", wide, high) + bytes([of])

    every_class = b"".join(run(bits, family) for family in range(8) for bits in (0, 1, 2, 3))
    write("face_setting", "a-paragraph", head() + block() + run(2) + run(1) + run(3) + run(0, 2) + run(0, 3))
    write("face_setting", "a-heading-and-a-paragraph",
          head() + block(2000, heading=True) + run(1) + run(0, 2) + block() + run(2) + block(1400, heading=True))
    for body, name in ((1, "serif"), (2, "sans"), (0, "not-known"), (3, "said-as-three")):
        for sans in (False, True):
            write("face_setting", f"a-body-{name}-read-in-the-{'sans' if sans else 'serif'}",
                  head(sans=sans, body=body, size=30) + block() + every_class)
    # Sizes that map to each step, and sizes equally distant from two steps.
    sizes = (0, 500, 916, 917, 1000, 1124, 1125, 1126, 1250, 2000, 65535)
    write("face_setting", "sizes-of-blocks", head(size=24) + b"".join(block(size) + run(0, 0, 800) for size in sizes))
    write("face_setting", "sizes-of-runs", head(size=24) + block() + b"".join(run(2, 0, size) for size in sizes))
    for size in (0, 1, 22, 23, 27, 28, 255):
        write("face_setting", f"a-reader-who-asks-for-{size}", head(size=size) + block(1100) + run(2))
    # More faces in a block than the measure has numbers for. All the numbers
    # are available again for the next block.
    many = b"".join(run(bits, family, size) for size in (1000, 1200, 1500) for family in (0, 2, 3)
                    for bits in (0, 1, 2, 3))
    write("face_setting", "more-faces-than-numbers", head() + block() + many + many + block(1200) + many)
    write("face_setting", "more-faces-than-numbers-before-any-block", head(sans=True) + many + many)
    # Text that is raised, lowered, and both, in two sizes: in a block, in a
    # larger block, and in a block whose step is not a whole number of thirds or
    # fifths. Also at the smallest step, where raised text uses the face of the
    # text around it.
    moved = b"".join(run(bits, 0, size) for size in (800, 1000) for bits in (32, 64, 96, 33, 66))
    amounts = b"".join(run(0, 0, 1000, spacing) for spacing in (2, 3, 15, -2, -3, -16))
    write("face_setting", "letters-apart",
          head(size=24) + block() + amounts + block(3000) + amounts + run(2, 2, 500, 3) + run(0, 0, 0, 1))
    for limits in (1, 2, 3):
        write("face_setting", f"letters-apart-with-other-limits-{limits}",
              head(size=24) + bytes([0xE3, limits]) + block() + amounts + block(1500) + amounts)
    write("face_setting", "raised-and-lowered",
          head(size=30) + block() + run(0) + moved + block(1500) + moved + block(800) + moved)
    write("face_setting", "raised-at-the-smallest-step",
          head(size=20) + block() + run(0) + run(32, 0, 800) + run(32, 1, 900) + run(64, 0, 800))
    # List items with every kind of marker, and some without a marker. Then an
    # item without a margin for its marker, and one that is read from right to
    # left.
    write("face_setting", "markers",
          head(size=30) + b"".join(block(left=length(0, 40), marker=marker, number=number) + run(0)
                                   for marker, number in ((1, 1), (2, 2), (3, 3), (4, 12), (5, 7), (6, 28), (7, 0),
                                                          (8, 1994), (9, 4000), (0, 5), (14, 5)))
          + block(marker=4, number=0xFFFFFFFF) + block(left=length(0, 40), marker=8, number=3888, from_right=True))
    # Items whose markers need more room than there is beside the page's text:
    # without a margin, with a small margin, with a hanging indent, read from
    # right to left, and with lines too narrow to make room for the marker.
    for beside, name in ((1, "none"), (2, "8-pixels"), (3, "24-pixels")):
        write("face_setting", f"markers-with-room-beside-the-page-for-{name}",
              head(size=30, beside=beside)
              + b"".join(block(left=left, indent=indent, marker=marker, number=number) + run(0)
                         for left, indent, marker, number in ((b"", b"", 4, 12), (length(0, 3), b"", 8, 3888),
                                                              (length(0, 40), length(0, -40), 4, 7),
                                                              (b"", b"", 1, 1), (b"", b"", 2, 1)))
              + block(marker=8, number=1994, from_right=True) + run(0)
              + block(right=length(0, 0, 95), marker=8, number=3888) + run(0))
    # The first blocks of nested items, with the markers of the items around
    # them: an outer item that starts further out than the marker inside it, and
    # one that does not, three outer items, outer markers that are none or
    # unknown, lengths in em and percent, and a negative length. Then the same
    # blocks read from right to left.
    nested = ((length(0, 80), 1, 1, ((4, 3, length(0, 40)),)),
              (length(0, 50), 4, 12, ((6, 2, length(0, 4)),)),
              (length(0, 120), 2, 1, ((4, 12, length(0, 40)), (8, 1994, length(0, 80)), (1, 1, length(0, 120)))),
              (length(0, 80), 0, 1, ((0, 3, length(0, 40)), (14, 3, length(0, 60)), (7, 26, length(0, 80)))),
              (length(2, 0, 5), 3, 4, ((4, 7, length(1)), (5, 9, length(0, 0, 5)))),
              (length(0, 40), 4, 1, ((4, 2, length(0, -20)),)))
    for beside, name in ((0, "any-room"), (2, "8-pixels")):
        write("face_setting", f"markers-of-outer-items-with-{name}-beside-the-page",
              head(size=30, beside=beside)
              + b"".join(block(left=side, marker=marker, number=number, outer=outer) + run(0)
                         for side, marker, number, outer in nested)
              + b"".join(block(right=side, marker=marker, number=number, outer=outer, from_right=True) + run(0)
                         for side, marker, number, outer in nested))
    # Items that begin with a drop cap, which replaces the first line's indent.
    # The first line is indented or hangs, the item is read in either direction,
    # and some items have an outer item's marker.
    for beside, name in ((0, "any-room"), (2, "8-pixels")):
        write("face_setting", f"markers-of-items-with-drop-caps-with-{name}-beside-the-page",
              head(size=30, beside=beside)
              + b"".join(block(left=side, right=side, indent=indent, marker=marker, number=number, outer=outer,
                               from_right=from_right, drop_cap=True) + run(0)
                         for from_right in (False, True)
                         for side, indent, marker, number, outer in (
                             (b"", length(0, 24), 4, 3, ()), (length(0, 24), length(0, -24), 4, 3, ()),
                             (length(0, 40), length(1), 8, 1994, ((4, 12, length(0, 40)),)),
                             (length(0, 0, 45), length(0, 24), 8, 3888, ()))))
    write("face_setting", "margins-and-an-indent",
          head() + block(left=length(1), right=length(0, 2), indent=length(0, 0, 3))
          + block(indent=length(-2)) + block(left=length(-9), right=length(0, 0, -90))
          + block(left=length(0, 0, 20), right=length(0, 0, 20), indent=length(0, 0, 20))
          + block(left=length(127, 127, 127), right=length(-128, -128, -128)))
    write("face_setting", "line-heights",
          head(sans=True) + block(multiple=1200) + block(1400, multiple=1500) + block(multiple=65535)
          + block(multiple=1) + block(line=length(1)) + block(line=length(-1)) + block(line=length())
          + block(1400) + block(600))
    write("face_setting", "spaces-above-and-below",
          head() + block(before=length(1), after=length(0, 1)) + block(before=length(-1), after=length(0, 0, -1))
          + block(before=length(127, 127, 127), after=length(127, 127, 127)))
    write("face_setting", "pictures",
          head() + block() + picture(length(), 200, 150, 3) + picture(length(), 800, 300, 3)
          + picture(length(), 100, 5000, 3) + picture(length(1), 200, 150, 1) + picture(length(1), 0, 0, 0)
          + picture(length(), 0, 150, 3) + picture(length(-1), 65535, 65535, 3) + picture(length(), 65535, 1, 3))
    write("face_setting", "lengths",
          head(size=30) + b"".join(bytes([3]) + length(em, px, percent)
                                   for em, px, percent in ((1, 0, 0), (0, 1, 0), (0, 0, 1), (-1, 0, 0), (0, -1, 0),
                                                           (127, 127, 127), (-128, -128, -128), (3, -5, 7))))
    write("face_setting", "forgotten-part-of-the-way-through-a-block",
          head() + block() + run(1) + run(2) + bytes([7]) + run(3) + run(1) + many + block() + run(1) + many)
    for sans in (False, True):
        kind = "sans" if sans else "serif"
        write("face_setting", f"an-image-with-no-regular-serif-read-in-the-{kind}",
              head(sans=sans, image=1) + block() + every_class + block(1500) + run(2) + bytes([3]) + length(1, 1, 1))
        write("face_setting", f"more-sizes-than-steps-read-in-the-{kind}",
              head(sans=sans, image=2, size=60) + block() + run(3, 3, 3000) + block(700) + run() + block(3000))
        write("face_setting", f"an-image-of-a-fallback-face-read-in-the-{kind}",
              head(sans=sans, image=3) + block() + every_class + picture(length(), 1, 1, 3))
    for room in (255, 16, 4, 2, 1, 0):
        write("face_setting", f"a-face-at-a-time-with-room-for-{room}",
              head(at_a_time=True, room=room) + block() + many + bytes([7]) + block(1500) + many + many)
    write("face_setting", "a-face-at-a-time-in-an-image-with-no-regular-serif",
          head(at_a_time=True, image=1) + block() + every_class)
    def capital(text: bytes, size: int = 3000, bits: int = 0, family: int = 0) -> bytes:
        return bytes([11, bits, family]) + struct.pack("<H", size) + bytes([len(text)]) + text

    quote = "\u201c".encode()
    write("face_setting", "capitals-dropped",
          head(size=30) + block() + capital(b"T") + capital(b"W", 5000) + capital(quote + b"T")
          + capital(b"T", 1799) + capital(b"T", 1800) + capital(b"T", 4000) + capital(b"T", 4001)
          + capital(b"T", 3000, 2) + capital(b"T", 3000, 1) + capital(b"T", 3000, 0, 2) + capital(b"T", 3000, 0, 3)
          + block(1500, multiple=2000) + capital(b"W", 65535) + capital(quote + b"TW") + capital(b"TTTT"))
    # A Q, whose tail reaches below the baseline: beside lines that are far
    # apart, close together, and a pixel apart, and after a quotation mark.
    write("face_setting", "capitals-with-tails",
          head(size=30) + block() + capital(b"Q") + capital(b"Q", 5000) + capital(quote + b"Q") + capital(b"TQ")
          + block(multiple=3000) + capital(b"Q") + block(multiple=800) + capital(b"Q") + capital(b"Q", 5000)
          + block(line=length(0, 1)) + capital(b"Q") + block(1500, multiple=1000) + capital(b"Q", 3000, 2))
    acute, dot = "\u0301".encode(), "\u0323".encode()
    write("face_setting", "capitals-with-combining-marks",
          head(size=30) + block() + capital(b"T" + acute) + capital(b"Q" + dot, 5000) + capital(b"W" + acute + acute)
          + capital(b"Q" + dot + acute) + capital(quote + b"T" + acute) + capital(b"T" + acute, 3000, 2)
          + capital(b"T" + acute, 3000, 0, 2) + capital(acute) + capital(acute + b"T") + capital(quote + acute))
    write("face_setting", "capitals-not-dropped",
          head() + block() + capital(b"A") + capital(b"TA") + capital(b"") + capital(quote[:2])
          + capital(b"\xff") + block(left=length(0, 0, 40), right=length(0, 0, 40)) + capital(b"W", 5000)
          + block(line=length(6)) + capital(b"W", 5000))
    write("face_setting", "capitals-in-the-sans-and-read-a-face-at-a-time",
          head(sans=True, at_a_time=True, room=40) + block() + capital(b"T") + capital(b"W", 9000, 2)
          + bytes([7]) + capital(b"T") + capital(quote + b"T", 3000, 0, 1))
    write("face_setting", "capitals-in-images-with-no-outlines",
          head(image=2, size=40) + block() + capital(b"T") + capital(b"W", 5000))

    # The target queries every picture as a possible drop cap. Each has the
    # width and the height that the book declares, its own size, and bits that
    # state whether the chapter records that size. Some fit beside three lines
    # or two, by their own size or by a declared one. Others are too small, too
    # wide, or without a size, or are in a block that is too narrow for the
    # lines beside them. The last is in a block of larger text.
    def initial(wide: int, high: int, of: int = 3, width: bytes = b"", height: bytes = b"") -> bytes:
        return bytes([2]) + (width or length()) + (height or length()) + struct.pack("<HH", wide, high) + bytes([of])

    initials = (initial(71, 75) + initial(40, 40) + initial(71, 75, height=length(0, 1))
                + initial(71, 75, width=length(0, 1)) + initial(20, 28) + initial(161, 75) + initial(40, 40, 1)
                + initial(40, 40, 2) + initial(0, 40) + block(left=length(0, 0, 40), right=length(0, 0, 40))
                + initial(71, 75) + block(1500, multiple=2000) + initial(100, 300))
    write("face_setting", "pictures-dropped", head(size=30) + block() + initials)
    write("face_setting", "pictures-dropped-in-an-image-with-no-outlines", head(image=2, size=40) + block() + initials)
    def told(tables: tuple[bytes, bytes], fallback: bytes, book: bytes, chapter: list[bytes]) -> bytes:
        """Returns a query that passes a chapter's languages: the tags of the
        two hyphenators' tables, the default language, the book's language, and
        the chapter's languages."""
        tags = [*tables, fallback, book] + chapter
        return bytes([0x13, len(chapter)]) + b"".join(bytes([len(tag)]) + tag for tag in tags)

    def run_in(language: int, bits: int = 0) -> bytes:
        """Returns a run in the chapter's language with this number, where 0 is
        the book's language."""
        return bytes([1 | (language << 2), bits, 0]) + struct.pack("<H", 1000)

    every_language = b"".join(run_in(number) for number in range(9)) + run_in(63)
    write("face_setting", "an-english-book-with-german-in-it",
          head() + told((b"en-US", b"de-1996"), b"en", b"en", [b"de", b"EN-gb", b"enm", b"en_AU", b"", b"-en", b"ENG"])
          + block() + every_language
          + block(heading=True) + run_in(0) + run_in(2))
    write("face_setting", "a-german-book-with-english-in-it",
          head() + told((b"en-US", b"ger"), b"en", b"de-DE", [b"En", b"fr", b"deu"]) + block() + every_language)
    write("face_setting", "a-book-that-names-no-language",
          head() + told((b"en", b"de"), b"en", b"", [b"de", b"en"]) + block() + every_language
          + told((b"en", b"de"), b"ger", b"", [b"de", b"en"]) + block() + every_language
          + told((b"en", b"de"), b"", b"", [b"de"]) + block() + every_language)
    write("face_setting", "more-languages-than-a-chapter-has",
          head() + told((b"en-US", b"fr"), b"en", b"en", [b"en"] * 17) + block()
          + b"".join(run_in(number) for number in range(20)))
    write("face_setting", "languages-told-again",
          head() + block() + run_in(5) + told((b"en-US", b"fre"), b"en", b"fr", [b"en"]) + block() + every_language
          + told((b"", b"en"), b"en", b"en", [b"en"]) + every_language
          + told((b"x" * 31, b"en"), b"", b"x" * 31, [b"X" * 31]) + every_language)
    write("face_setting", "a-page-of-no-width", head(width=0, height=0) + block(left=length(1)) + run()
          + picture(length(), 5, 5, 3) + bytes([3]) + length(0, 0, 50))
    write("face_setting", "the-widest-page", head(width=65535, height=255) + block(left=length(0, 0, 10)) + run()
          + picture(length(), 65535, 9, 3) + bytes([3]) + length(0, 0, 127))
    write("face_setting", "a-thing-cut-short", head() + block()[:9])
    write("face_setting", "choices-and-no-more", head())
    write("face_setting", "nothing", b"")
