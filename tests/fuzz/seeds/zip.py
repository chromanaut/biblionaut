"""The seeds of the fuzz target zip (tests/fuzz/zip_fuzz.cpp).

Its input: byte 0 (how entries are read), then a ZIP file.
"""

from __future__ import annotations

from .builders import Zip
from .registry import TEXT, write


def make() -> None:
    text = TEXT.encode()

    def seed(name: str, piece: int, file: bytes) -> None:
        write("zip", name, bytes([piece]) + file)

    book = Zip()
    book.add("mimetype", b"application/epub+zip")
    book.add("META-INF/", b"")
    book.add("OEBPS/one.xhtml", text, deflated=True)
    book.add("OEBPS/two.xhtml", text[:80])
    seed("stored-and-deflated", 5, book.finish())

    late = Zip()
    late.add("first", text[:100], deflated=True, descriptor=True)
    late.add("second", text[100:160], descriptor=True, extra=b"\x55\x54\x05\x00\x01\x00\x00\x00\x00")
    seed("sizes-after-the-data", 3, late.finish())

    commented = Zip()
    commented.add("only", text[:60], comment=b"an entry's own comment")
    seed("comment-after-the-end", 0, commented.finish(comment=b"a ZIP file's comment, which a reader has to look past"))

    seed("no-entries", 1, Zip().finish())

    # An entry with more data than the target reads in all. The target first
    # makes calls of one byte, up to its limit for small calls.
    long = Zip()
    long.add("short", text[:60])
    long.add("long", bytes(600000), deflated=True)
    long.add("after", text[:60], deflated=True)
    seed("more-than-is-read", 0, long.finish())

    many = Zip()
    for number in range(40):
        many.add(f"folder/{number:02d}-{'x' * (number % 7)}.txt", text[number : number + 30], deflated=number % 3 == 0)
    seed("forty-entries", 6, many.finish())

    same = Zip()
    same.add("twice", b"the first of two with one name")
    same.add("twice", b"the second")
    seed("one-name-twice", 2, same.finish())

    # Two names that differ only in case, which the EPUB standard forbids, and a
    # name that no other name matches in any case. Then two pairs of names that
    # differ only by the bit that makes an ASCII letter lowercase, in a byte
    # that is not an ASCII letter: "[" and "{", and the last bytes of "é" and
    # "É". A search begins after the entry that the previous search found, so a
    # search for one name of a pair can meet the other name first.
    cases = Zip()
    cases.add("OEBPS/Chapter.xhtml", b"the capital")
    cases.add("OEBPS/chapter.xhtml", b"the small letter")
    cases.add("OEBPS/Images/Cover.JPG", b"the only one")
    cases.add("OEBPS/x[1].xhtml", b"square brackets")
    cases.add("OEBPS/x{1}.xhtml", b"braces")
    cases.add("OEBPS/caf\u00e9.xhtml", b"a small accented letter")
    cases.add("OEBPS/caf\u00c9.xhtml", b"a capital accented letter")
    seed("one-name-in-two-cases", 2, cases.finish())

    odd = Zip()
    odd.add("another-way", text[:40], method=12)  # A compression method that the code does not read.
    odd.add("locked", text[:40], flags=0x0001)  # Marked as encrypted.
    odd.add("plain", text[:40])
    seed("entries-that-are-not-read", 4, odd.finish())

    # Entries with a false checksum or size in the directory, and a sound one.
    wrong = Zip()
    wrong.add("wrong-checksum", text[:70], crc=0x12345678)
    wrong.add("wrong-checksum-compressed", text, deflated=True, crc=0x12345678)
    wrong.add("holds-more-than-it-says", text, deflated=True, size=len(text) - 20)
    wrong.add("holds-less-than-it-says", text, deflated=True, size=len(text) + 20)
    wrong.add("sound", text[:50])
    seed("entries-that-are-not-what-the-directory-says", 3, wrong.finish())

    seed("more-entries-than-it-has", 7, book.finish(count=9))
    seed("as-many-entries-as-a-field-holds", 5, book.finish(count=0xFFFF))  # A ZIP64 file records this count.
