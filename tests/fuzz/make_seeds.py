#!/usr/bin/env python3
"""Writes the seed inputs of the fuzz targets, into inputs/<target>/seed-*.

A seed is an input that is known to take its target somewhere worth
starting from: a sound stream, a sound book, a table of contents with
entries in it, a language's hyphenation table and words for it, a drawing
that uses a little of everything. The fuzzing engine generates new inputs
by mutating the ones it has, so the code that the seeds reach is where it
begins. The program that runs through the kept inputs (see
tests/fuzz/CMakeLists.txt) runs the seeds too.

This script generates every seed from text written for the purpose: no
seed contains anything from a book. Each target's file describes the
layout of its input. The first byte or two hold the target's choices, and
the helpers below put them there.

Run it after changing how a target reads its input, or a version that the
seeds carry, and commit what it writes. The files named found-* beside the
seeds are inputs that once found a fault: this script leaves them alone.

With --check it writes nothing, and fails if the kept seeds are not the ones
it would write: a seed missing, one that it no longer makes, or one with
other bytes. CTest runs that as e2e.FuzzSeeds. So the script must make the
same bytes on every system and with every version of Python: use no floating
point whose last bit can decide a byte, no order of a set, and no clock.

Python's zlib, which compresses some seeds, is the exception: another
implementation of it, such as zlib-ng, writes other streams for the same
data. The script recognizes one by a sample. It then leaves the targets with
compressed seeds as they are, and with --check compares only the names of
their seeds.

Usage: tests/fuzz/make_seeds.py [--check] [--inputs FOLDER]
  --inputs names the folder of the kept inputs (default: inputs/ beside this
  script).
"""

from __future__ import annotations

import argparse
import hashlib
import random
import re
import struct
import sys
import zlib
from pathlib import Path

INPUTS = Path(__file__).resolve().parent / "inputs"
REPOSITORY = Path(__file__).resolve().parent.parent.parent


def declared(header: str, name: str) -> int:
    """The value that a header in the repository declares for a constant
    (`inline constexpr std::uint16_t kName = 3;`), so that a seed carries
    the version that the code currently reads, not an older one."""
    match = re.search(r"\b" + name + r"\s*=\s*(\d+)\s*;", (REPOSITORY / header).read_text(encoding="utf-8"))
    assert match, f"{header} declares no {name}"
    return int(match.group(1))


# The versions that a seed must carry for the code to read it.
BUNDLE_FORMAT = declared("epub/include/epub/bundle.h", "kBundleFormat")
PLACE_FORMAT = declared("epub/include/epub/place_file.h", "kPlaceFormat")
SETTINGS_FORMAT = declared("reader/include/reader/settings_file.h", "kSettingsFormat")
# The versions of the import rules that a bundle's header page also carries.
# The code that opens a bundle only returns them, so they are numbers of the
# seeds' own: with the importer's, each change to its rules would rewrite
# every seed that holds a bundle.
TEXT_RULES = 12
IMPORT_VERSION = 13

TEXT = (
    "The lamp was lit before anyone had asked for it, and the harbour went on with its evening. "
    "Nobody on the quay looked up. The lamp was lit, and the harbour went on, and the evening with it. "
) * 3


# Every seed made so far: target, then name, then bytes.
SEEDS: dict[str, dict[str, bytes]] = {}
# The targets with a seed that zlib compressed, or that was made from such a
# seed, and whether the target whose seeds are being made is one.
COMPRESSED: set[str] = set()
usesZlib = False


def compressor(level: int = 9, strategy: int = zlib.Z_DEFAULT_STRATEGY, window: int = -15):
    """A compressor of zlib's: of a raw DEFLATE stream, or, with a window of 15, of one with zlib's header and
    trailer. Seeds are compressed with this and nothing else, so that the script knows which are."""
    global usesZlib
    usesZlib = True
    return zlib.compressobj(level, zlib.DEFLATED, window, 8, strategy)


def deflate(data: bytes, level: int = 9, strategy: int = zlib.Z_DEFAULT_STRATEGY, window: int = -15) -> bytes:
    """`data` as a raw DEFLATE stream, with no header or trailer."""
    made = compressor(level, strategy, window)
    return made.compress(data) + made.flush()


# What sample_streams() returns with the zlib that the kept seeds were
# compressed with, which is version 1.2.12 as macOS has it. To move the seeds
# to another zlib, for example once macOS has a newer one that compresses in
# another way, set this to what sample_streams() returns with that zlib, run
# the script with it, and commit the seeds that it writes.
SAMPLE = "909487a53e31720528cdaf8e9e1c5a06e8de309e7dc67047c60208da489d60fa"


def sample_streams() -> str:
    """A checksum of what this Python's zlib compresses a few samples to: text, runs of one byte, and bytes that do
    not compress, with each way of compressing that the seeds use."""
    noise = random.Random(1).randbytes(40000)
    samples = [TEXT.encode() * 20, b"".join(bytes([i % 7]) * (i % 300) for i in range(400)), noise,
               bytes(byte & 15 for byte in noise)]
    digest = hashlib.sha256()
    for sample in samples:
        for level, strategy in ((9, zlib.Z_DEFAULT_STRATEGY), (9, zlib.Z_FIXED), (0, zlib.Z_DEFAULT_STRATEGY)):
            digest.update(deflate(sample, level, strategy))
    return digest.hexdigest()


def write(target: str, name: str, data: bytes) -> None:
    seeds = SEEDS.setdefault(target, {})
    assert name not in seeds, f"two seeds of {target} have the name {name}"
    seeds[name] = data
    if usesZlib:
        COMPRESSED.add(target)


def made_for(target: str) -> list[tuple[str, bytes]]:
    """The seeds made for a target so far, in the order of their names, to make another target's from."""
    global usesZlib
    usesZlib = usesZlib or target in COMPRESSED
    return sorted(SEEDS[target].items())


class DeflateWriter:
    """A DEFLATE stream written a field at a time, for streams that no
    compressor can be made to write."""

    def __init__(self) -> None:
        self.data = bytearray()
        self.used = 0

    def bit(self, bit: int) -> None:
        if self.used % 8 == 0:
            self.data.append(0)
        self.data[-1] |= bit << (self.used % 8)
        self.used += 1

    def bits(self, value: int, count: int) -> None:
        """Writes a field, lowest bit first, as the format packs every field
        except a prefix code's pattern."""
        for i in range(count):
            self.bit((value >> i) & 1)

    def pattern(self, pattern: int, count: int) -> None:
        """Writes a prefix code's pattern, highest bit first."""
        for i in reversed(range(count)):
            self.bit((pattern >> i) & 1)


def patterns_of(lengths: list[int]) -> list[int]:
    """The bit patterns of a prefix code, computed from the length of each
    symbol's pattern (0 for a symbol with none) by the rule of RFC 1951,
    section 3.2.2."""
    counts = [0] * 17
    for length in lengths:
        counts[length] += 1
    counts[0] = 0
    following = [0] * 17
    pattern = 0
    for bits in range(1, 16):
        pattern = (pattern + counts[bits - 1]) << 1
        following[bits] = pattern
    patterns = [0] * len(lengths)
    for symbol, length in enumerate(lengths):
        if length:
            patterns[symbol] = following[length]
            following[length] += 1
    return patterns


# ---- inflate: byte 0 (how output and input are split), then a stream ----


def inflate_seeds() -> None:
    text = TEXT.encode()

    def seed(name: str, output_piece: int, source_piece: int, stream: bytes) -> None:
        write("inflate", name, bytes([output_piece | (source_piece << 3)]) + stream)

    seed("stored", 6, 6, deflate(text[:120], level=0))
    seed("fixed-codes", 0, 6, deflate(text[:90], strategy=zlib.Z_FIXED))
    seed("dynamic-codes", 4, 3, deflate(text))
    seed("nothing-in-it", 1, 0, deflate(b""))
    seed("followed-by-more", 3, 5, deflate(text[:200]) + b"what comes after the stream")

    # Three blocks, and between them the empty stored block that a
    # compressor writes when a flush tells it to align its output to a byte
    # boundary.
    stream = compressor()
    blocks = stream.compress(text[:150]) + stream.flush(zlib.Z_FULL_FLUSH)
    blocks += stream.compress(text[150:300]) + stream.flush(zlib.Z_SYNC_FLUSH)
    blocks += stream.compress(text[300:]) + stream.flush()
    seed("three-blocks", 5, 4, blocks)

    # A repeat from a long distance back: some random bytes, then the first
    # of them again.
    chooser = random.Random(7)
    noise = bytes(chooser.randrange(256) for _ in range(1500))
    seed("far-back", 7, 6, deflate(noise + noise[:400]))

    # Blocks that produce nothing: the most consecutive ones that the
    # inflater allows, then one more, which the inflater rejects and zlib
    # accepts.
    empty = bytes([0x00, 0x00, 0x00, 0xFF, 0xFF])  # A stored block, not the last, of no bytes.
    last = bytes([0x01, 0x03, 0x00, 0xFC, 0xFF]) + b"end"  # The last block, stored: three bytes.
    seed("empty-blocks", 2, 6, empty * 16 + last)
    seed("too-many-empty-blocks", 6, 6, empty * 17 + last)
    # And 6 KB of them, read a byte at a time: more than a call that
    # requests one byte may consume from its source. An inflater that did
    # not reject them would have to return partway through them.
    seed("a-long-run-of-empty-blocks", 0, 6, empty * 1200 + last)

    # A stored block that lies across the end of the 32 KB window. The
    # inflater copies output into the window in runs, and a run has to stop
    # at the window's end and continue from its start. The target requests
    # 257 bytes at a time: with a size that divides the window's, such as
    # 1 KB, every run would end at the window's end anyway.
    stream = compressor()
    across = stream.compress((text * 80)[:32700]) + stream.flush(zlib.Z_FULL_FLUSH)
    kept = bytes(chooser.randrange(256) for _ in range(200))
    across += bytes([0x01]) + struct.pack("<HH", len(kept), len(kept) ^ 0xFFFF) + kept
    seed("stored-across-the-windows-end", 5, 6, across)

    # Distances written in the longest encoding the format allows: a
    # pattern of 15 bits and 13 extra bits, 28 in all. That is more than the
    # inflater holds in its bit buffer once it has read the pattern, so it
    # has to refill the buffer in the middle of a distance. No compressor
    # assigns the longest patterns to the furthest distances, so this script
    # writes the block's codes itself: two letters, the end, and repeats of
    # 3 and of 258; and distances of about 2,000 in one bit, the two
    # furthest in 15, and thirteen more that nothing uses, to fill the
    # patterns in between.
    literals = [0] * 286
    for symbol, length in ((ord("a"), 2), (ord("b"), 2), (256, 2), (257, 3), (285, 3)):
        literals[symbol] = length
    distances = [0] * 30
    distances[21] = 1
    for symbol in range(13):
        distances[symbol] = symbol + 2
    distances[28] = distances[29] = 15
    literal_patterns = patterns_of(literals)
    distance_patterns = patterns_of(distances)
    far = DeflateWriter()
    far.bits(1, 1)  # The last block,
    far.bits(2, 2)  # with its own codes:
    far.bits(len(literals) - 257, 5)
    far.bits(len(distances) - 1, 5)
    far.bits(19 - 4, 4)
    # every length written as four bits that hold the length itself. That
    # is the code-length code in which the lengths 0 to 15 have four bits
    # each, and the three repeat codes, which come first, have none.
    for i in range(19):
        far.bits(0 if i < 3 else 4, 3)
    for length in literals + distances:
        far.pattern(length, 4)
    for _ in range(2000):
        letter = ord("a") + chooser.randrange(2)
        far.pattern(literal_patterns[letter], 2)
    for _ in range(100):  # 258 from 2,000 back, until the output reaches 24,577 back.
        far.pattern(literal_patterns[285], 3)
        far.pattern(distance_patterns[21], 1)
        far.bits(2000 - 1537, 9)
    for turn in range(24):  # Each starting at a different bit of a byte.
        for _ in range(turn % 4):
            far.pattern(literal_patterns[ord("a")], 2)
        far.pattern(literal_patterns[257], 3)
        far.pattern(distance_patterns[28 + turn % 2], 15)
        far.bits(turn * 101, 13)
    far.pattern(literal_patterns[256], 2)
    # From a source that returns a byte at a time, so that the inflater's
    # buffered input runs out at every place it can, the middle of a
    # distance among them; and once more with the stream's end missing,
    # which cuts the last distance in the middle.
    seed("distances-written-the-longest-way", 7, 0, bytes(far.data))
    seed("cut-short-in-a-long-distance", 7, 6, bytes(far.data)[:-2])

    # Streams with one error each, which the inflater has to detect. A
    # stored block records its length twice, the second time with every bit
    # inverted: here the two disagree.
    seed("stored-with-lengths-that-disagree", 6, 6, bytes([0x01, 0x03, 0x00, 0xFC, 0xFE]) + b"end")
    # A repeat from before the start of the output: the first symbol in
    # the stream, with the fixed codes, is "the 3 bytes 1 back".
    seed("repeat-from-before-the-start", 6, 6, bytes([0x03, 0x02, 0x00]))
    # A sound stream with its last bytes missing.
    seed("cut-short", 6, 6, deflate(text)[:-9])


# ---- zip: byte 0 (how entries are read), then a ZIP file ----


class Zip:
    """A ZIP file written a field at a time, so that a seed holds exactly what it tests."""

    def __init__(self) -> None:
        self.data = b""
        self.records: list[bytes] = []

    def add(
        self,
        name: str,
        contents: bytes,
        *,
        deflated: bool = False,
        descriptor: bool = False,
        extra: bytes = b"",
        comment: bytes = b"",
        method: int | None = None,
        flags: int = 0,
        crc: int | None = None,
        size: int | None = None,
    ) -> None:
        """Adds an entry. `crc` and `size`, where given, are the checksum and
        the size that the file records for the contents in place of the
        true ones."""
        stored = deflate(contents) if deflated else contents
        method = (8 if deflated else 0) if method is None else method
        flags |= 0x0008 if descriptor else 0
        crc = zlib.crc32(contents) if crc is None else crc
        size = len(contents) if size is None else size
        encoded = name.encode()
        sizes = (0, 0, 0) if descriptor else (crc, len(stored), size)
        offset = len(self.data)
        self.data += struct.pack("<IHHHHHIIIHH", 0x04034B50, 20, flags, method, 0, 0x21, *sizes, len(encoded), len(extra))
        self.data += encoded + extra + stored
        if descriptor:
            self.data += struct.pack("<IIII", 0x08074B50, crc, len(stored), size)
        self.records.append(
            struct.pack(
                "<IHHHHHHIIIHHHHHII",
                0x02014B50, 20, 20, flags, method, 0, 0x21, crc, len(stored), size,
                len(encoded), len(extra), len(comment), 0, 0, 0, offset,
            )
            + encoded + extra + comment
        )

    def finish(self, comment: bytes = b"", count: int | None = None) -> bytes:
        directory = b"".join(self.records)
        count = len(self.records) if count is None else count
        end = struct.pack("<IHHHHIIH", 0x06054B50, 0, 0, count, count, len(directory), len(self.data), len(comment))
        return self.data + directory + end + comment


def zip_seeds() -> None:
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

    many = Zip()
    for number in range(40):
        many.add(f"folder/{number:02d}-{'x' * (number % 7)}.txt", text[number : number + 30], deflated=number % 3 == 0)
    seed("forty-entries", 6, many.finish())

    same = Zip()
    same.add("twice", b"the first of two with one name")
    same.add("twice", b"the second")
    seed("one-name-twice", 2, same.finish())

    # Two names that differ only in case, which the EPUB standard forbids;
    # one that no other name matches in any case; and two pairs of names that
    # differ only in a byte that is no ASCII letter, by the bit that makes an
    # ASCII letter small: "[" and "{", and the last bytes of "é" and "É".
    # Each pair is in a search's way, since a search begins after the entry
    # that the last one found.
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

    # Entries for which the directory records something false.
    wrong = Zip()
    wrong.add("wrong-checksum", text[:70], crc=0x12345678)
    wrong.add("wrong-checksum-compressed", text, deflated=True, crc=0x12345678)
    wrong.add("holds-more-than-it-says", text, deflated=True, size=len(text) - 20)
    wrong.add("holds-less-than-it-says", text, deflated=True, size=len(text) + 20)
    wrong.add("sound", text[:50])
    seed("entries-that-are-not-what-the-directory-says", 3, wrong.finish())

    seed("more-entries-than-it-has", 7, book.finish(count=9))
    seed("as-many-entries-as-a-field-holds", 5, book.finish(count=0xFFFF))  # What a ZIP64 file records.


# ---- xml: byte 0 (memory, how the source returns bytes, what the handler does), then a document ----

XHTML = b"""<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE html PUBLIC "-//W3C//DTD XHTML 1.1//EN" "http://www.w3.org/TR/xhtml11/DTD/xhtml11.dtd">
<html xmlns="http://www.w3.org/1999/xhtml" xmlns:epub="http://www.idpf.org/2007/ops" xml:lang="en">
<head><title>The Lamp</title><link rel="stylesheet" type="text/css" href="../style.css"/></head>
<body>
<h1 id="start" class="chapter">One</h1>
<p class="first">The lamp was lit before anyone had asked for it,&nbsp;and the harbour went on &amp; on.</p>
<!-- a remark that is not part of the text -->
<p>Caf&#233; &#x2014; <em>nobody</em> <span epub:type="noteref">looked</span> up.<br/><img src="lamp.jpg" alt="A lamp"/></p>
<?page 2?><![CDATA[text that is <not> markup]]>
</body>
</html>
"""


def xml_seeds() -> None:

    def seed(name: str, memory: int, source: int, behaviour: int, document: bytes) -> None:
        write("xml", name, bytes([memory | (source << 2) | (behaviour << 5)]) + document)

    seed("a-chapter", 0, 0, 0, XHTML)
    seed("a-chapter-a-byte-at-a-time", 0, 1, 0, XHTML)
    seed("stopped-at-the-third-thing", 0, 0, 3, XHTML)
    seed("stopped-at-an-element-with-nothing-in-it", 0, 0, 2, b"<a><b/><c/></a>")
    seed("used-from-inside", 1, 4, 6, XHTML)
    seed("stopped-between-steps", 0, 5, 7, XHTML * 3)
    seed("too-little-memory", 2, 0, 0, b"<a>" + b"<b c='d'>" * 300 + b"</b>" * 300 + b"</a>")
    seed("no-memory-to-begin", 3, 0, 0, XHTML)
    seed("two-bytes-a-character", 0, 3, 0, "﻿<?xml version='1.0' encoding='UTF-16'?><a b='c'>dé中\U0001f600</a>".encode("utf-16-le"))
    seed("one-byte-a-character", 0, 2, 0, b"<?xml version='1.0' encoding='ISO-8859-1'?><a b='\xe9'>caf\xe9 \xfc</a>")
    seed(
        "declarations-of-its-own",
        1,
        0,
        0,
        b'<!DOCTYPE a [<!ENTITY me "a long piece of text"><!ATTLIST a kind CDATA "plain">'
        b"<!ELEMENT a (#PCDATA|b)*>]><a>it is &me;.<b kind='other'/>&nbsp;</a>",
    )
    seed("many-attributes", 0, 6, 0, b"<a " + b" ".join(b'n%d="value %d"' % (i, i) for i in range(40)) + b">text</a>")
    seed("not-xml", 0, 0, 0, b"<a><b>one</c></a>")
    seed("nothing", 0, 0, 0, b"")
    # Tokens that the parser shortens with 16 KB of memory, and that the limiter by itself shortens further.
    long_text = ("a long description, café — &amp; more; " * 60).encode()
    seed("a-long-comment", 1, 0, 0, b"<a><!-- " + long_text.replace(b"--", b"- -") * 2 + b" --><b>after</b></a>")
    seed("a-long-instruction", 1, 4, 0, b"<?xml version='1.0'?><a><?note " + long_text + b" ?><b>after</b></a>")
    seed("long-values", 1, 6, 0,
         b'<a><img alt="' + long_text + b"\" title='" + long_text + b"' src=\"picture.jpg\"/><b>after</b></a>")
    seed("more-attributes-than-a-tag-has-room-for", 1, 0, 0,
         b"<a><img " + b" ".join(b'n%d="value %d &lt; &#x2014;"' % (i, i) for i in range(120)) + b" /><b>after</b></a>")
    # Characters of two, three and four bytes, and references, wherever a limit falls.
    seed("a-comment-of-long-characters", 1, 0, 0, "<a><!--".encode() + "—é😀".encode() * 120 + b"--><b>after</b></a>")
    seed("an-instruction-of-long-characters", 1, 2, 0,
         b"<a><?note " + "😀—".encode() * 150 + b"?><b>after</b></a>")
    seed("values-of-references-and-long-characters", 1, 4, 0,
         b'<a><img alt="' + b"&amp;&#x2014;" * 90 + b"\" title='" + "é—&lt;😀".encode() * 90
         + b"' src=\"picture.jpg\"/><b>after</b></a>")
    seed("long-tokens-in-a-subset", 1, 3, 0,
         b"<!DOCTYPE a [<!-- it's \" a ]> subset " + b"s" * 400 + b" --><!ENTITY me \"]><!-- '\"><?note " + b"n" * 400
         + b"?>]><a b=\"it's\"><!-- " + b"c" * 400 + b" -->&me;</a>")


# ---- package: byte 0, then (for a book that the target builds) container.xml and the package file ----

CONTAINER = (
    b'<?xml version="1.0"?>\n<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container">'
    b'<rootfiles><rootfile full-path="%s" media-type="application/oebps-package+xml"/></rootfiles></container>\n'
)

PACKAGE_3 = b"""<?xml version="1.0" encoding="UTF-8"?>
<package xmlns="http://www.idpf.org/2007/opf" version="3.0" unique-identifier="id">
<metadata xmlns:dc="http://purl.org/dc/elements/1.1/">
<dc:identifier id="id">urn:uuid:00000000-0000-4000-8000-000000000000</dc:identifier>
<dc:title>A  Made
 Book</dc:title><dc:creator>Nobody at All</dc:creator><dc:language>en</dc:language>
<meta property="dcterms:modified">2026-01-01T00:00:00Z</meta>
</metadata>
<manifest>
<item id="nav" href="nav.xhtml" media-type="application/xhtml+xml" properties="nav"/>
<item id="ncx" href="toc.ncx" media-type="application/x-dtbncx+xml"/>
<item id="cover" href="cover.jpg" media-type="image/jpeg" properties="cover-image"/>
<item id="c1" href="ch1.xhtml" media-type="application/xhtml+xml"/>
<item id="c2" href="text/ch2.xhtml" media-type="application/xhtml+xml"/>
<item id="c3" href="ch%203.xhtml" media-type="application/xhtml+xml"/>
<item id="n" href="notes.xhtml" media-type="application/xhtml+xml"/>
<item id="css" href="style.css" media-type="text/css"/>
<item id="up" href="../ch4.xhtml" media-type="application/xhtml+xml"/>
<item id="gone" href="gone.xhtml" media-type="application/xhtml+xml"/>
<item id="c2-again" href="text/ch2.xhtml" media-type="application/xhtml+xml"/>
</manifest>
<spine toc="ncx">
<itemref idref="c1"/><itemref idref="c2-again"/><itemref idref="c2"/><itemref idref="c3"/><itemref idref="up"/>
<itemref idref="n" linear="no"/><itemref idref="gone"/><itemref idref="nothing"/><itemref idref="c1"/>
</spine>
</package>
"""

PACKAGE_2 = b"""<?xml version="1.0"?>
<package xmlns="http://www.idpf.org/2007/opf" version="2.0" unique-identifier="id">
<metadata xmlns:dc="http://purl.org/dc/elements/1.1/" xmlns:opf="http://www.idpf.org/2007/opf">
<dc:title>An Older Made Book</dc:title><dc:creator opf:role="aut">Nobody</dc:creator><dc:language>en-GB</dc:language>
<meta name="cover" content="cover"/>
</metadata>
<manifest>
<item id="ncx" href="toc.ncx" media-type="application/x-dtbncx+xml"/>
<item id="cover" href="cover.jpg" media-type="image/jpeg"/>
<item id="c1" href="ch1.xhtml" media-type="application/xhtml+xml"/>
<item id="c2" href="text/ch2.xhtml" media-type="application/xhtml+xml"/>
</manifest>
<spine toc="ncx"><itemref idref="c1"/><itemref idref="c2"/></spine>
<guide><reference type="cover" title="Cover" href="ch1.xhtml"/></guide>
</package>
"""


def package_seeds() -> None:

    def made(name: str, choices: int, container: bytes, package: bytes) -> None:
        write("package", name, bytes([choices]) + struct.pack("<H", len(container)) + container + package)

    usual = CONTAINER % b"OEBPS/content.opf"
    made("epub-3", 0x00, usual, PACKAGE_3)
    made("epub-2", 0x00, usual, PACKAGE_2)
    made("compressed-and-last-first", 0x30, usual, PACKAGE_3)
    made("zip-with-a-comment", 0x50, usual, PACKAGE_2)
    made("little-room-for-the-package", 0x04, usual, PACKAGE_3)
    made("no-room-for-the-package", 0x06, usual, PACKAGE_2)
    made("little-room-for-the-parser", 0x08, usual, PACKAGE_3)
    made("package-named-with-percent", 0x00, CONTAINER % b"OEBPS/content%2Eopf", PACKAGE_2)
    made("package-that-is-not-there", 0x00, CONTAINER % b"OEBPS/other.opf", PACKAGE_2)
    made("container-that-names-nothing", 0x00, b"<container><rootfiles/></container>", PACKAGE_2)
    made("package-cut-short", 0x10, usual, PACKAGE_3[: PACKAGE_3.index(b"</spine>") + 8])
    made("package-with-no-spine", 0x00, usual, PACKAGE_3[: PACKAGE_3.index(b"<spine")] + b"</package>")
    # One file under a hundred ids, the first of them the nav, and a spine
    # that lists each id twice: two hundred documents that are one entry.
    ids = [b"id%d" % i for i in range(100)]
    items = b"".join(
        b'<item id="%s" href="ch1.xhtml" media-type="application/xhtml+xml"%s/>\n'
        % (name, b' properties="nav"' if i == 0 else b"")
        for i, name in enumerate(ids)
    )
    refs = b"".join(b'<itemref idref="%s"/>' % name for name in ids)
    manifest = PACKAGE_3[PACKAGE_3.index(b"<manifest>") : PACKAGE_3.index(b"</spine>") + 8]
    made(
        "one-file-under-a-hundred-ids",
        0x00,
        usual,
        PACKAGE_3.replace(manifest, b"<manifest>\n" + items + b"</manifest>\n<spine>\n" + refs + refs + b"\n</spine>"),
    )

    # A book made where file names ignore case: the container names the
    # package, and the package its files, in other cases than the ZIP file
    # does.
    made(
        "paths-in-other-cases",
        0x00,
        CONTAINER % b"oebps/Content.OPF",
        PACKAGE_3.replace(b'href="nav.xhtml"', b'href="NAV.xhtml"')
        .replace(b'href="cover.jpg"', b'href="Cover.JPG"')
        .replace(b'href="ch1.xhtml"', b'href="Ch1.XHTML"')
        .replace(b'href="text/ch2.xhtml"', b'href="Text/CH2.xhtml"'),
    )

    # The same kind of book, given as the bytes of a whole ZIP file.
    book = Zip()
    book.add("mimetype", b"application/epub+zip")
    book.add("META-INF/container.xml", usual, deflated=True)
    book.add("OEBPS/content.opf", PACKAGE_2, deflated=True)
    book.add("OEBPS/toc.ncx", b"<ncx/>")
    book.add("OEBPS/cover.jpg", b"not a picture")
    book.add("OEBPS/ch1.xhtml", b"<html/>", deflated=True)
    book.add("OEBPS/text/ch2.xhtml", b"<html/>")
    write("package", "a-whole-zip-file", bytes([0x01]) + book.finish())


# ---- toc: bytes 0 and 1, then the nav, the NCX, or both ----

NAV = b"""<?xml version="1.0" encoding="UTF-8"?>
<html xmlns="http://www.w3.org/1999/xhtml" xmlns:epub="http://www.idpf.org/2007/ops">
<head><title>Contents</title></head>
<body>
<nav epub:type="toc" id="toc"><h1>Contents</h1>
<ol>
<li><a href="ch1.xhtml">One</a></li>
<li><span>Part  the
 Second</span>
<ol>
<li><a href="text/ch2.xhtml#start">Two</a></li>
<li><a href="ch%203.xhtml#a-place">Three &amp; <em>a half</em></a><ol><li><a href="ch%203.xhtml#deeper">Deeper</a></li></ol></li>
</ol></li>
<li><a href="notes.xhtml">Notes</a></li>
<li><a href="nowhere.xhtml#x">Nowhere</a></li>
<li><a href="#toc">Here</a></li>
</ol></nav>
<nav epub:type="landmarks"><ol><li><a epub:type="bodymatter" href="ch1.xhtml">Start</a></li></ol></nav>
</body>
</html>
"""

NCX = b"""<?xml version="1.0" encoding="UTF-8"?>
<ncx xmlns="http://www.daisy.org/z3986/2005/ncx/" version="2005-1">
<head><meta name="dtb:depth" content="3"/></head>
<docTitle><text>A Made Book</text></docTitle>
<navMap>
<navPoint id="p1" playOrder="1"><navLabel><text>One</text></navLabel><content src="ch1.xhtml"/></navPoint>
<navPoint id="p2" playOrder="2"><navLabel><text>Part the
 Second</text></navLabel><content src="text/ch2.xhtml"/>
<navPoint id="p3" playOrder="3"><navLabel><text>Two</text></navLabel><content src="text/ch2.xhtml#start"/></navPoint>
<navPoint id="p4" playOrder="4"><navLabel><text>Three</text></navLabel><content src="ch%203.xhtml#a-place"/>
<navPoint id="p5" playOrder="5"><navLabel><text>Deeper</text></navLabel><content src="ch%203.xhtml#deeper"/></navPoint>
</navPoint></navPoint>
<navPoint id="p6" playOrder="6"><navLabel><text>Notes</text></navLabel><content src="notes.xhtml"/></navPoint>
</navMap>
<pageList><pageTarget id="pg1" type="normal" value="1"><navLabel><text>1</text></navLabel><content src="ch1.xhtml#p1"/></pageTarget></pageList>
</ncx>
"""


def toc_seeds() -> None:

    def seed(name: str, tables: int, kind: int, stop: int, *files: bytes, deflated: bool = False, parser: int = 0) -> None:
        choices = tables | (kind << 2) | (0x10 if deflated else 0) | (stop << 5)
        body = files[0] if len(files) == 1 else struct.pack("<H", len(files[0])) + files[0] + files[1]
        write("toc", name, bytes([choices, parser]) + body)

    seed("nav", 0, 0, 0, NAV)
    seed("ncx", 1, 0, 0, NCX)
    seed("both-and-the-best-is-asked-for", 2, 0, 0, NAV, NCX, deflated=True)
    seed("both-and-the-ncx-is-asked-for", 2, 2, 0, NAV, NCX)
    seed("a-nav-and-the-ncx-is-asked-for", 0, 2, 0, NAV)
    seed("nav-stopped-after-two", 0, 1, 2, NAV, deflated=True)
    seed("ncx-stopped-after-one", 1, 2, 1, NCX)
    seed("nav-cut-short", 0, 0, 0, NAV[: NAV.index(b"Notes")])
    seed("ncx-with-little-room-for-the-parser", 1, 0, 0, NCX, parser=1)
    long_label = ("A label that goes on, and on, with café and 中文 in it; " * 8).encode()
    seed("nav-with-a-long-label", 0, 0, 0, NAV.replace(b"One", long_label, 1))
    seed("not-a-table-of-contents", 0, 0, 0, XHTML)
    # The best of the two is asked for, and the nav gives no entry: the
    # reader reads the NCX in its place.
    seed("both-and-the-nav-is-no-table-of-contents", 2, 0, 0, XHTML, NCX)
    seed("both-and-the-nav-stops-being-xml-at-once", 2, 0, 0, b"<html><body><nav>&nbsp; never closed", NCX,
         deflated=True)


# ---- region_heap: byte 0 (the block), then requests of three bytes ----


def region_heap_seeds() -> None:

    def seed(name: str, block: int, offset: int, requests: list[tuple[int, int]]) -> None:
        body = b"".join(bytes([what]) + struct.pack("<H", number) for what, number in requests)
        write("region_heap", name, bytes([block | (offset << 3)]) + body)

    chooser = random.Random(11)

    def some(kinds: list[int], count: int) -> list[tuple[int, int]]:
        return [(chooser.choice(kinds), chooser.randrange(65536)) for _ in range(count)]

    # A piece freed twice, where its old record still reads "in use": the
    # requests allocate two pieces and free them in that order, so that the
    # second merges with the free space that the first left, and its record
    # remains inside that space. Then request 4 frees the second again,
    # with a number that selects the second of the freed pieces. A heap
    # that trusted the bytes at that address would accept the second free.
    seed("a-piece-given-back-twice", 0, 0, [(0, 32), (0, 32), (2, 0), (2, 0), (4, 4), (0, 48), (0, 16), (5, 4)])

    # As a parser uses it: mostly allocating, some resizing, some freeing.
    seed("as-a-parser-would", 0, 0, some([0, 0, 0, 1, 2, 3, 3, 7], 80))
    seed("with-mistakes", 1, 0, some([0, 0, 1, 2, 2, 3, 4, 4, 5], 80))
    seed("a-block-that-starts-anywhere", 2, 3, some([0, 1, 2, 3, 4, 5, 7], 40))
    seed("a-small-block", 3, 0, some([0, 2, 3, 4, 7], 30))
    seed("blocks-too-small-to-use", 6, 1, some([0, 2, 4, 5, 7], 12))
    seed("no-block", 7, 0, some([0, 2, 4], 6))
    seed("everything-taken-back", 0, 0, some([0, 0, 1, 2], 20) + [(6, 0)] + some([0, 3, 4, 5], 20))
    seed("the-largest-block", 4, 0, some([0, 0, 1, 3], 60))


# ---- hyphenator: byte 0 (how the input supplies the language, room for places), a table or patterns, then words ----

# A language invented for the purpose: its patterns, in TeX's notation, and
# words for them to match.
PATTERNS = [
    "1a", "1e", "1i", "1o", "1u", "hy3ph", ".un1", "4m1p", "n2at", "he2n", "hena4", "1na", "2io", "o2n", "1tio",
    "2ph.", "a1b2c", "l1l", "t2h", ".ha2", "e4d.", "1b", "1d", "2bb", "r1b",
]
WORDS = ["hyphenation", "Unhappy", "lamp", "HARBOUR", "evening", "the", "nobody", "lighted", "a", "", "millennium"]


class HyphenTable:
    """A hyphenation table (layout/hyphenator.h) written in the simplest
    way: the patterns' tree as it is, a state for every node that has
    children, and no sharing of anything that occurs twice. A seed can
    change the table's pieces before `data()` assembles them, to make a
    table that is wrong somewhere.

    `alphabet` holds the language's lowercase letters. Each is a letter of
    the table, and so is its uppercase form where it has one."""

    def __init__(self, patterns: list[str], left: int, right: int, alphabet: str = "abcdefghijklmnopqrstuvwxyz") -> None:
        number = {letter: at + 1 for at, letter in enumerate(alphabet)}
        # The tree: the node that each letter leads to from each node, and
        # the numbers of the pattern that ends at a node, encoded as the
        # table stores them.
        children: list[dict[int, int]] = [{}]
        numbers_at = [b""]
        self.deepest = 1
        for text in patterns:
            letters: list[int] = []
            numbers = [0]
            for character in text:
                if character.isdigit():
                    numbers[-1] = int(character)
                else:
                    letters.append(0 if character == "." else number[character])
                    numbers.append(0)
            node = 0
            for letter in letters:
                if letter not in children[node]:
                    children[node][letter] = len(children)
                    children.append({})
                    numbers_at.append(b"")
                node = children[node][letter]
            # Each nonzero number, with its place counted back from the
            # pattern's end.
            pairs = sorted((len(letters) - place, value) for place, value in enumerate(numbers) if value)
            numbers_at[node] = bytes([len(pairs)]) + bytes(byte for pair in pairs for byte in pair) if pairs else b""
            self.deepest = max(self.deepest, len(letters))

        # Each node that has children is a state. This computes where each
        # state's edges begin, the root's first. (The loop appends to the
        # list that it iterates over.)
        start = {0: 0} if children[0] else {}
        order = list(start)
        count = len(children[0])
        for node in order:
            for letter in sorted(children[node]):
                child = children[node][letter]
                if children[child]:
                    start[child] = count
                    count += len(children[child])
                    order.append(child)
        self.edges: list[list[int]] = []  # Each: the letter, the next state, the value.
        self.values = b""
        for node in order:
            for letter in sorted(children[node]):
                child = children[node][letter]
                value = 0
                if numbers_at[child]:
                    value = len(self.values) + 1
                    self.values += numbers_at[child]
                if letter == max(children[node]):
                    value |= 0x8000
                self.edges.append([letter, start.get(child, 0xFFFF), value])

        listed = {}
        for letter, which in number.items():
            listed[ord(letter)] = which
            if len(letter.upper()) == 1:
                listed[ord(letter.upper())] = which
        self.listed = sorted(listed.items())  # Each: the code point, which letter.
        self.version = 2
        self.language = b"en-US"
        self.left = left
        self.right = right
        self.widest = max([len(leading) for leading in children if leading], default=1)

    def data(self) -> bytes:
        header = b"BNHY" + bytes([self.version, self.left, self.right, self.deepest])
        header += struct.pack("<HHH", len(self.listed), len(self.edges), len(self.values))
        header += bytes([self.widest, len(self.language)]) + self.language
        listed = b"".join(struct.pack("<I", code_point)[:3] + bytes([which]) for code_point, which in self.listed)
        edges = b"".join(struct.pack("<BHH", *edge) for edge in self.edges)
        return header + listed + edges + self.values


def hyphenator_seeds() -> None:
    words = "\n".join(WORDS).encode()

    def table(name: str, room: int, language: HyphenTable, asked: bytes = words) -> None:
        write("hyphenator", name, bytes([room << 1]) + language.data() + asked)

    def patterns(name: str, room: int, left: int, right: int, written: str, asked: bytes = words) -> None:
        fewest = (left - 1) | ((right - 1) << 3)
        write("hyphenator", name, bytes([1 | (room << 1), fewest]) + written.encode() + b"\n" + asked)

    table("a-language", 7, HyphenTable(PATTERNS, 2, 3))
    table("little-room-for-places", 1, HyphenTable(PATTERNS, 1, 1))
    table("no-patterns", 7, HyphenTable([], 2, 2))

    # Letters of two, three and four bytes, some with capitals, and one
    # (the sharp s) with none.
    wider = HyphenTable(["1é", "é1t", "λ1λ", "1𐐨", "s2ß", "д1д", "1a", ".r2", "ß1e"], 1, 1, "aeilmnrstéßλд𐐨")
    table("letters-of-several-bytes", 7, wider,
          "résumé\nÉTÉ\nλλλλ\nΛΛλλ\nStraße\n𐐨𐐨𐐨𐐀\nдддаДД\nété-λλλ".encode())

    # Characters beyond ASCII that the language has no letter for, each
    # with the same low seven bits as a letter that it has: é as i, ï as o,
    # ü as an uppercase letter of that kind, ā as a, and the long s as a
    # word's end would have. The patterns allow a break before every
    # letter, so a break would appear beside each of these characters if
    # the hyphenator mistook it for that letter.
    table("characters-past-the-plain-ones", 7, HyphenTable(["1a", "1e", "1i", "1o", "1u", "1n", "1v", "1r"], 1, 1),
          "aéa\nnaïve\nüber\nrāna\noſo\nné\néé\nvoilà\n".encode())

    # A first state that differs from a correct one: two of its edges on
    # one letter, of which the hyphenator follows the first; and no edge
    # marked last, or more edges than the table declares a state may have,
    # so that some of its letters cannot be reached.
    twice = HyphenTable(PATTERNS, 1, 1)
    twice.edges[3][0] = twice.edges[1][0]
    twice.edges[6][0] = twice.edges[2][0]
    table("two-edges-of-the-first-state-on-one-letter", 7, twice)
    narrow = HyphenTable(PATTERNS, 1, 1)
    narrow.widest = 4
    table("a-first-state-wider-than-the-table-says", 7, narrow)
    onward = HyphenTable(PATTERNS, 1, 1)
    first_state = next(at for at, edge in enumerate(onward.edges) if edge[2] & 0x8000)
    onward.edges[first_state][2] &= 0x7FFF
    onward.widest = first_state + 6
    table("a-first-state-that-runs-on-into-the-next", 7, onward)

    # Words that contain characters other than letters, and words with
    # bytes that are not valid UTF-8: a character encoded in more bytes than
    # it needs (a slash, and then a letter, where a break would otherwise
    # fall), a lone continuation byte, half of a surrogate pair, a byte that
    # can begin no character, a code point beyond the last, and a character
    # cut short by the word's end.
    table("words-with-other-things-in-them", 7, HyphenTable(PATTERNS, 2, 2),
          b"well-known\ndon't\ne-mail\n3rd\nhalf/way\nlamp.\n(harbour)\nna\xc3\xafve")
    table("words-that-are-not-utf-8", 7, HyphenTable(PATTERNS, 2, 2), b"\n".join([
        b"lamp\xc0\xaflight", b"ev\xc1\xa5ning", b"even\x80ing", b"harb\xed\xa0\x80our", b"hyph\xf5\x80\x80\x80enation", b"\xff",
        b"noth\xf4\x90\x80\x80ing", b"nob\xe0\x80\xafody", b"lighted\xe2\x82",
    ]))

    # As long as a word may be, one letter longer, and far longer.
    table("words-too-long", 7, HyphenTable(PATTERNS, 2, 2),
          ("ab" * 31 + "a" + "\n" + "ab" * 32 + "\n" + "hyphenation" * 30).encode())

    # Tables that open but are wrong further in. Numbers that do not fit
    # their pattern: a place further back than the pattern is long, more
    # numbers than there are bytes for, and an edge whose numbers start past
    # the end of all the numbers.
    wrong = HyphenTable(PATTERNS, 2, 2)
    values = bytearray(wrong.values)
    values[1] = 200
    values[3] = 0x40
    wrong.values = bytes(values)
    wrong.edges[4][2] |= 0x7FFF
    table("numbers-that-are-not-their-patterns", 7, wrong)

    # No edge is marked as the last of its state, and the table declares
    # that a state may have 255 edges: the hyphenator reads each state on
    # into the states after it, and the last state on to the end of the
    # edges.
    endless = HyphenTable(PATTERNS, 2, 2)
    for edge in endless.edges:
        edge[2] &= 0x7FFF
    endless.widest = 255
    table("states-with-no-last-edge", 7, endless)

    astray = HyphenTable(PATTERNS, 2, 2)
    astray.edges[0][1] = 0xFFFE
    astray.edges[2][1] = len(astray.edges)
    astray.edges[5][1] = len(astray.edges) - 1
    table("edges-that-lead-past-the-last", 7, astray)

    # A tree that is not a tree: each edge leads back to the first state,
    # so that every run of these two letters is a pattern, up to the
    # longest pattern that the table allows.
    around = HyphenTable(["a1", "1b"], 1, 1, "ab")
    for edge in around.edges:
        edge[1] = 0
    around.deepest = 65
    around.widest = 255
    table("a-table-that-goes-round", 7, around, ("a" * 63 + "\n" + "ab" * 31 + "\nABBA\n" + "b" * 64).encode())

    most = HyphenTable(PATTERNS, 2, 3)
    most.deepest = 65
    most.widest = 255
    table("as-much-work-as-a-table-may-ask-for", 7, most)

    # Tables that hold more than they declare, where the work allowed for a
    # word is so small that work that follows what a table holds, and not
    # what it declares, exceeds the bound at once: patterns longer than the
    # declared longest, states with more edges than the declared widest,
    # and a pattern with more numbers than it has places.
    longer = HyphenTable(["a1", "1b"], 1, 1, "ab")
    for edge in longer.edges:
        edge[1] = 0
    longer.deepest = 2
    longer.widest = 1
    table("patterns-longer-than-the-table-says", 7, longer, ("a" * 63 + "\n" + "ab" * 20 + "\nabba").encode())
    wide = HyphenTable(PATTERNS, 2, 3)
    wide.deepest = 1
    wide.widest = 1
    table("states-wider-than-the-table-says", 7, wide)
    crowded = HyphenTable(["a1"], 1, 1, "ab")
    crowded.values = bytes([200]) + bytes([1, 1]) * 200
    table("more-numbers-than-a-pattern-has-places", 7, crowded, ("a" * 40 + "\nabab\na").encode())

    # Tables that the hyphenator rejects.
    unordered = HyphenTable(PATTERNS, 2, 3)
    unordered.listed[3], unordered.listed[4] = unordered.listed[4], unordered.listed[3]
    table("letters-out-of-order", 7, unordered)
    other = HyphenTable(PATTERNS, 2, 3)
    other.version = 1
    other.language = b""
    table("another-version", 7, other)
    unnamed = HyphenTable(PATTERNS, 2, 3)
    unnamed.language = b""
    table("a-language-that-names-none", 7, unnamed)
    odd = HyphenTable(PATTERNS, 2, 3)
    odd.language = bytes(range(0xFF, 0xFF - 32, -1))
    table("a-language-of-any-bytes-as-long-as-may-be", 7, odd)
    too_long = HyphenTable(PATTERNS, 2, 3)
    too_long.language = b"x" * 33
    table("a-language-longer-than-may-be", 7, too_long)
    none_before = HyphenTable(PATTERNS, 2, 3)
    none_before.left = 0
    table("no-letters-before-a-break", 7, none_before)
    end_listed = HyphenTable(PATTERNS, 2, 3)
    end_listed.listed[0] = (end_listed.listed[0][0], 0)
    table("a-letter-that-is-a-words-end", 7, end_listed)
    write("hyphenator", "cut-short", bytes([7 << 1]) + HyphenTable(PATTERNS, 2, 3).data()[:-7])
    write("hyphenator", "nothing", b"")

    patterns("patterns", 7, 2, 3, " ".join(PATTERNS))
    patterns("patterns-and-little-room", 2, 1, 1, " ".join(PATTERNS))
    patterns("patterns-that-disagree", 7, 1, 1, "1a 2a a1 a2 1a1 3a4 a3b b4a .a5 5a. .1b b1. 1ab1 a6b",
             b"abba\nbaobab\nAb\nba\na\nabababababab\nbbbbaaaa")
    patterns("no-patterns-in-text", 7, 2, 2, "")
    patterns("patterns-that-are-not", 7, 2, 2, "123 . .. a..b 4 hy3phenationally9longer {}~ 1é",
             b"hyphenationally\nlonger\nab\n" + b"a" * 70)


# ---- css: byte 0 (how the source returns bytes), then a style sheet ----

SHEET = b"""@charset "utf-8";
@import url("more.css");
/* The body, and what is in it. */
body { margin: 0 5%; font: 1em/1.4 Georgia, "Times New Roman", serif; text-align: justify }
h1, h2, h3.sub { font-weight: bold; text-align: center; page-break-before: always; margin: 2em 0 1em }
p { text-indent: 1.5em; margin: 0; widows: 2 }
p.first, h1 + p, blockquote > p:first-child { text-indent: 0 }
p.first::first-letter { float: left; font-size: 3em; line-height: 1; padding: 0 0.1em 0 0 }
div#cover img, .full { width: 100%; height: auto }
a:link, a:visited { text-decoration: none; color: #036 }
.sc { font-variant: small-caps } sup { vertical-align: super; font-size: 75% }
table td[colspan], li::before { display: none }
html { font-variant-numeric: oldstyle-nums } td { font-variant-numeric: tabular-nums lining-nums }
"""

MEDIA_SHEET = b"""@media not amzn-mobi { .k { margin-left: 12pt } }
@media amzn-kf8 { .k { margin-left: 0 } }
@media screen and (max-width: 420px) { body { margin: 0 } }
@media all { @media print { p { display: none } } i { font-style: normal !important } }
@font-face { font-family: "A Face"; src: url(data:font/ttf;base64,AAAA;BBBB) }
@page { margin: 1em; @bottom-center { content: counter(page) } }
@import 'late.css' screen;
.after { float: right; margin: 1px 2px 3px 4px; break-inside: avoid-page }
"""

MISTAKES_SHEET = (b"\xef\xbb\xbf<!--\n} p { margin-top: 1em margin-bottom: 2em; text-indent: 0 }\n"
                  b"p { b { margin: 0 } float: left } i { width: calc(1em; float: left }\n"
                  b"@import url(a.css; q { } u { font-family: \"open;\n margin: 1 em; margin-top: 1em }\n"
                  b"s, , t,, { padding: 1px -1px; height: 5vh; width: 99999999999999px; line-height: 1e3 }\n"
                  b".\\31 0, .a\\:b, DIV.Up#Id, .\\0, .x\\0z, #a#b, p..q { line-height: 1.2.3; line-height: 120% }\n"
                  b"-->\n.end { font: bold 2em; font: caption; font: italic 700 x-large/normal a , \"B  c\" ")

# Attribute conditions of every form in a selector, and the element
# directly after another; then brackets that hold no valid condition.
ATTRIBUTES_SHEET = rb"""@namespace epub "http://www.idpf.org/2007/ops";
h2 + p, h1+p.first, div > h2 + p i { text-indent: 0 }
section[epub|type~="chapter"] > p, [hidden], a[href^='#'], td[colspan="2"] p, li[class] + li { margin: 0 }
[lang|=en], [title$="say \"hi\""], [data-x*=q i], [ *|type = "a" S ], [|title], [a|b|=c] { margin: 0 }
[EPUB|Type~="Note"], [\65 pub|t\79pe], [a="1\
2"], [a='\41 b\0 c'], [a=\31 0], [a="]{,;"], a.x[href]#y[rel=""]:link { margin: 0 }
[], [a=], [a=1], [=b], [a b], [a=b ii], [a==b], [a~b], [a|], [a|b|c], [*|], [a='b'x], h|p { margin: 0 }
p[a][b][c][d][e][f][g][h][i], p[a] q[b] r[c] s[d] t[e] u[f] v[g] w[h], + p, p + + q, a ~ b { margin: 0 }
[a , b { margin: 0 }
[a="b
], b { margin: 0 }
.caf\e9, .\1F600 z, .-x, [a='\e9\1F600 '] { margin: 0 }
*, * > p, div *[x], 1a, p$, li:nth-child(2n+1) + li, p:not(.a, [b="c)"]) + q { margin: 0 }
p:, q::, li:lang("\)") { margin: 0 }
.end[x] { float: left }
"""

# Values that are cut short: by the end of the brackets' text after a
# backslash, by the end of the line, and with something after them.
CUT_SHORT_SHEET = (b'[a=b i i], [a="b\\ \n{ margin: 0 }\n[a="b\n{ margin: 0 }\n[a=b, c { margin: 0 }\n'
                   b'[a="b\\\n c"], [a=\'b { margin: 0 }\n.end { float: left }\n')


# Font families of every kind: named by a keyword, by a known name however
# it is written, by a short known name that counts only as a whole word,
# and by nothing; and names that contain a known name but must not match
# it.
FAMILIES_SHEET = rb"""body { font-family: "AGaramondPro-Italic-0855", Georgia, serif }
h1 { font-family: 'Trade Gothic LT Std', Arial-R, sans-serif; font: italic bold 1.5em/1.2 "Helvetica Neue", Arial }
pre, code { font-family: "Letter Gothic", Ubuntu Mono, "Courier New", monospace }
.hand { font-family: Monotype Corsiva, "Bradley Hand", cursive }
.icon { font-family: "Material Icons", FontAwesome, fantasy }
.odd { font-family: Monotype Sorts, Handel, "Shift Light", "No Such Face" }
.free { font-family: "Hand of Handel", Georgia } .freer { font-family: Mono Monotype Monotype, serif }
.words { font-family: Aerial, Sometimes, Latona, Times_New_Roman, TIMES, lato-light }
.far { font-family: \65 b garamond, "caf\e9  sans", ui-monospace, system-ui, math, "", ,, }
.end { font-family: inherit; font: 12px x }
"""


# A list item's marker, set by its own property and by the shorthand that
# sets three things at once; and values that the CSS reader ignores.
LISTS_SHEET = rb"""ol.toc, nav ol { list-style-type: none } ul { list-style-type: square }
ol.a { list-style-type: lower-alpha } ol.b { list-style-type: UPPER-LATIN } ol.i { list-style-type: lower-roman }
ol.z { list-style-type: decimal-leading-zero; list-style-type: lower-greek }
ul.plain { list-style: none } ul.in { list-style: circle inside url("dot.png") } ul.pic { list-style: url(d.png) }
ul.two { list-style: disc square } ul.odd { list-style: none disc; list-style: outside none upper-roman }
li { list-style: inherit !important; list-style-position: inside; list-style-image: none; list-style: url(x }
.end { list-style: initial; list-style: ; list-style-type: disc inside }
"""


# The borders along a box's top and bottom, set by every property and
# shorthand that sets them; and values that the CSS reader ignores.
BORDERS_SHEET = rb"""hr { border: none; border-top: 1px solid #000; width: 25%; margin: 1.5em auto }
hr.space { border: 0; height: 2em } hr.thin { border-style: inset none; border-width: thin 0 thick }
p.box { border: thick double RGB(0, 0, 0); border-bottom: medium dashed currentColor }
h2 { border-bottom-style: Groove; border-bottom-width: 0.1em; border-top-width: 2pt; border-top-style: hidden }
.odd { border: solid solid; border: 1px 2px; border: red blue; border: #12 solid; border: solid 10% }
.more { border-style: solid none dotted ridge outset; border-width: 1px inherit; border-top: inherit }
.end { border: initial !important; border-left: 1px solid; border-color: red; border: ; border-top-width: -1px }
"""


def css_seeds() -> None:

    def seed(name: str, source: int, sheet: bytes) -> None:
        write("css", name, bytes([source]) + sheet)

    seed("a-sheet", 0, SHEET)
    seed("a-sheet-a-byte-at-a-time", 1, SHEET)
    seed("media-and-other-at-rules", 3, MEDIA_SHEET)
    seed("mistakes", 5, MISTAKES_SHEET)
    seed("what-is-asked-of-attributes", 0, ATTRIBUTES_SHEET)
    seed("what-is-asked-of-attributes-a-few-bytes-at-a-time", 3, ATTRIBUTES_SHEET)
    seed("values-of-attributes-cut-short", 2, CUT_SHORT_SHEET)
    seed("a-style-attribute", 0, b"margin-left: 2em; font-weight: 700 !important; color: red; font-family: \"a;b\", serif")
    seed("a-media-query", 0, b"only screen and (max-width: 420px), not amzn-mobi")
    seed("what-stands-before-an-item-of-a-list", 0, LISTS_SHEET)
    seed("what-stands-before-an-item-of-a-list-two-bytes-at-a-time", 2, LISTS_SHEET)
    seed("the-lines-along-a-top-and-a-bottom", 0, BORDERS_SHEET)
    seed("the-lines-along-a-top-and-a-bottom-two-bytes-at-a-time", 2, BORDERS_SHEET)
    seed("the-kinds-of-face", 0, FAMILIES_SHEET)
    seed("the-kinds-of-face-a-few-bytes-at-a-time", 3, FAMILIES_SHEET)
    seed("what-comes-before-and-after", 0,
         b"q::before { content: open-quote } q:after { content: close-quote } .n::before { content: no-open-quote }\n"
         b".n::after { content: no-close-quote } .e::before, .e::after { content: \"\" } .s::before { content: '' }\n"
         b".x::before { content: none } .y::after { content: normal } .z::before { content: inherit }\n"
         b".kept { quotes: none } .back { quotes: auto } .list { quotes: \"<\" \">\" }\n"
         b".text::before { content: \"(\" } .two::after { content: open-quote \"x\" } .what::after { content: attr(x) }\n"
         b"p::before::after { content: none } p::after .x { content: none } .misplaced { content: open-quote }\n")
    seed("how-white-space-is-laid-out", 0,
         b"pre { white-space: pre } .w { white-space: Pre-Wrap } .l { white-space: pre-line } .n { white-space: nowrap }\n"
         b".b { white-space: break-spaces } .i { white-space: inherit } .x { white-space: initial; white-space: normal }\n"
         b".moz { white-space: -moz-pre-wrap } .two { white-space: collapse wrap } .none { white-space: }\n")
    seed("how-an-element-is-placed", 0,
         b"sub, sup { vertical-align: baseline; position: relative } sup { top: -0.5em } sub { bottom: -0.25em }\n"
         b".s { position: Static } .a { position: absolute; top: 10% } .f { position: fixed } .k { position: sticky }\n"
         b".i { position: inherit; top: inherit; bottom: initial } .w { position: -webkit-sticky }\n"
         b".t { top: 1px 2px } .b { bottom: auto; top: none } .l { left: 0 }\n")
    seed("how-letters-are-cased", 0,
         b".u { text-transform: Uppercase } .l { text-transform: lowercase } .c { text-transform: capitalize }\n"
         b".n { text-transform: none } .i { text-transform: inherit } .x { text-transform: initial }\n"
         b".w { text-transform: full-width } .two { text-transform: uppercase full-width } .e { text-transform: }\n")
    seed("how-far-apart-letters-are", 0,
         b"h1 { letter-spacing: 0.12em } .p { letter-spacing: -1PX } .r { letter-spacing: .1rem } .z { letter-spacing: 0 }\n"
         b".n { letter-spacing: Normal } .i { letter-spacing: inherit } .x { letter-spacing: initial }\n"
         b".c { letter-spacing: 10% } .u { letter-spacing: 2 } .a { letter-spacing: auto } .e { letter-spacing: }\n"
         b".two { letter-spacing: 1px 2px } .far { letter-spacing: 99999999999em }\n")
    seed("a-list-of-families", 0, b'"AGaramondPro-Italic-0855", Monotype Sorts, "Shift Light", Arial-R, sans-serif')
    seed("a-family-with-a-long-name", 0,
         b"x " * 70 + b"garamond, " + b"q" * 70 + b"courier, " + b"1 2 3 " * 30 + b"script")
    seed("longer-than-there-is-room-for", 6,
         b", ".join(b"p.class-number-%d" % n for n in range(80)) + b" { margin: 0 }\nq { font-family: " + b"x" * 600 +
         b"; float: left }\n" + b" > ".join(b"a" for _ in range(9)) + b" {}\np" + b".c" * 13 + b" {}\n")
    seed("nothing", 0, b"")


# ---- css_rules: byte 0 (how much memory, and how the target orders the sheets), then
# ---- sheets and a document, a byte of zero between them ----
#
# A document is a line for each event that a parser reports:
# `<name|attribute|value` for an element that opens, `>` for one that
# closes, `"` and some text for text, `#` for a picture.

RULES_SHEET = rb"""body { margin: 0 5%; font-family: Georgia, "Times New Roman", serif }
h1, h2 { text-align: center; page-break-before: always; margin: 2em 0 1em; font-weight: bold }
p { text-indent: 1.5em; margin: 0 }
h2 + p, p.first, blockquote > p { text-indent: 0 }
p.first::first-letter, .drop::first-letter { float: left; font-size: 3em; line-height: 1 }
div.note p, div.note li > p { margin-left: 2em !important; font-size: 0.9em }
#end, p#end.first { text-align: right; margin-left: 0 }
.i { font-style: italic } .b.i { font-weight: bold } .I { text-decoration: underline }
section[epub|type~="dedication"] > p, [hidden], a[href^='#'] { text-align: center; display: none }
[lang|=en] i, [title$="s" i], [ *|type = "note" ] p { vertical-align: super }
hgroup > h2 + p + p, hgroup > h2 + p + p + p, tr + tr td, td + td { font-variant: small-caps }
ol > li + li > p, div div div > p, * + blockquote { margin-top: 1em; margin-top: 2em; padding: 1px 2px }
a > b c, a > b > c d { width: 50%; height: auto; width: 99999px }
"""

RULES_SECOND_SHEET = rb"""p { text-indent: 3em; text-align: left !important }
.first { text-indent: 2em; float: right }
h2 + p { line-height: 1.2 }
div.note p { margin-left: 3em !important }
* { break-inside: avoid }
"""

# A document's own rules, as the last sheet: names before and after the
# others in order, more selectors under old names, new nodes.
RULES_OWN_SHEET = rb"""p { float: right } a.b > p.a, zz + p.first { width: 2px } * { height: 1px }
i { font-family: A Face } div p + q, aa + aa + p { float: none } [k*=c i] > [k] + .first { width: 3px }
"""

# Attribute conditions that do not hold, in each form of condition; an id
# required of an enclosing element; something imported and something
# skipped; and an !important declaration written before one that is not.
RULES_ASKING_SHEET = rb"""@import "more.css";
[title~='v w'] p, [title~=''] p, [title~=zz] i, [lang|=en-GB] i, [title*=zzz] p, [k^=''] p { width: 4px }
#start > i, #nope p, p#nope.first, div#nope > p { height: 4px }
[type] p, [TYPE=note] > p, li[type~=note] { text-indent: 5px }
q, p.first { color: red; width: 1px !important; width: 2px; height: 1px; height: 2px !important }
"""

# A document, a line to each element that opens or closes.
RULES_DOCUMENT = b"""<html|xmlns:epub|http://www.idpf.org/2007/ops|lang|en-GB
<body|class|b i
<section|epub:type|frontmatter dedication
<p
>
<P|CLASS|first
>
>
<hgroup
<h2
>
<p
>
<p
>
<p
>
<p
>
>
<h2|title|Headings
>
<p|style|margin-top: 1em; text-indent: 4em; margin-left: 9em
>
<p|class|first  drop\tI|id|start
<i|class|i
>
<a|href|#end|hidden|
>
>
<div|class|note|title|NOTES|k|abc
<p|k|
>
<p|class|first
>
<ol
<li
<p
>
>
<li|epub:type|note
<p
>
>
>
<div
<div
<p
>
>
>
>
<blockquote
<p
>
>
<blockquote|o:type|note
<p|class|first
>
>
<table
<tr
<td
>
<td
>
>
<tr
<td
>
<td
>
>
>
<a
<b
<x
<b
<c
<y
<c
<d
>
>
>
>
>
>
>
>
<p|class|first|id|end|style|float: none !important; text-align: justify
>
<p|class|FIRST|id|END|O:TYPE|note
>
>
>
"""


# ---- document_sheets: byte 0 (how much memory, and how a file is read),
# ---- byte 1 (which file fails, and where), byte 2 (where the target
# ---- abandons the first document), then the book's files, a byte of zero
# ---- between them: a path, a line end, and the file's contents.

def sheets_page(head: str, body: str = "<p>Text.</p>") -> str:
    return (f"<?xml version='1.0' encoding='utf-8'?>\n<html xmlns='http://www.w3.org/1999/xhtml'><head>"
            f"<title>A page</title>{head}</head><body>{body}</body></html>")


def sheets_link(href: str, more: str = "") -> str:
    return f"<link rel='stylesheet' type='text/css' href='{href}' {more}/>"


def document_sheets_seeds() -> None:
    rule = "p { text-indent: 1em; margin: 0 } h1 + p, p.first { text-indent: 0 }\n"

    def seed(name: str, files: dict[str, str], choices: int = 0, failing: int = 7, given_up: int = 0) -> None:
        book = b"\0".join(path.encode() + b"\n" + contents.encode() for path, contents in files.items())
        write("document_sheets", name, bytes([choices, failing, given_up]) + book)

    two = {
        "text/one.xhtml": sheets_page(sheets_link("../css/a.css") + "<style>p { text-indent: 2em }</style>"),
        "text/two.xhtml": sheets_page(sheets_link("../css/b.css") + sheets_link("../css/a.css")),
        "css/a.css": "@import 'b.css'; " + rule, "css/b.css": rule,
    }
    seed("a-book-of-two-documents", two)
    seed("a-document-whose-path-is-too-long", {**two, "long/" + "x" * 600 + ".xhtml": two["text/one.xhtml"]})
    seed("a-book-read-a-byte-at-a-time", two, choices=3 << 6)
    seed("a-book-read-seven-bytes-at-a-time", two, choices=2 << 6)
    seed("a-document-given-up-part-way", two, given_up=5)
    seed("a-document-given-up-in-a-sheet", two, given_up=3, choices=2 << 6)
    seed("a-sheet-that-fails", two, failing=2 | (3 << 3))
    seed("a-document-that-fails", two, failing=0 | (20 << 3))
    seed("little-room-for-names", two, choices=2)
    seed("no-room-for-names", two, choices=3)
    seed("little-room-for-a-style", two, choices=2 << 2)
    seed("no-room-for-a-style", two, choices=3 << 2)
    seed("a-table-with-room-for-little", two, choices=2 << 4)
    seed("a-table-with-room-for-next-to-nothing", two, choices=3 << 4)
    seed("links-that-count-and-links-that-do-not", {
        "page.xhtml": sheets_page(
            "<link rel='StyleSheet' href='caps.css'/><link rel='alternate stylesheet' href='n.css'/>"
            "<link rel='stylesheet\talternate' href='n.css'/><link rel='icon' href='i.css'/><link href='norel.css'/>"
            "<link rel='stylesheet'/><link rel='stylesheet' type=' TEXT/CSS ' href='typed.css'/>"
            "<link rel='stylesheet' type='application/vnd.adobe-page-template+xml' href='t.xpgt'/>"
            "<link rel=' author  stylesheet ' href='words.css'/>"
            "<x:link xmlns:x='http://www.w3.org/1999/xhtml' rel='stylesheet' href='prefixed.css'/>"),
        "caps.css": rule, "n.css": rule, "typed.css": rule, "words.css": rule, "prefixed.css": rule,
    })
    seed("links-and-styles-for-other-media", {
        "page.xhtml": sheets_page(
            sheets_link("kindle.css", "media='amzn-mobi'") + sheets_link("all.css", "media='all'") +
            sheets_link("others.css", "media='not amzn-mobi'") + sheets_link("newer.css", "media='(min-device-width: 0px)'") +
            "<style media='print'>p { margin: 0 }</style><style media='screen'>p { margin: 1em }</style>"),
        "kindle.css": rule, "all.css": rule, "others.css": rule, "newer.css": rule,
    })
    seed("links-to-no-file-of-the-book", {
        "a/page.xhtml": sheets_page(sheets_link("https://example.org/a.css") + sheets_link("gone.css") + sheets_link("") +
                                    sheets_link("../../up.css") + sheets_link("/top.css#x") + sheets_link("a%20b.css?q")),
        "up.css": rule, "top.css": rule, "a/a b.css": rule,
    })
    seed("more-links-than-are-followed", {
        "page.xhtml": sheets_page("".join(sheets_link(f"s{i % 6}.css") for i in range(11))),
        **{f"s{i}.css": rule for i in range(6)},
    })
    seed("imports-too-deep-and-round-in-a-ring", {
        "page.xhtml": sheets_page(sheets_link("s0.css") + sheets_link("ring.css")),
        "deep.xhtml": sheets_page(sheets_link("s3.css")),
        **{f"s{i}.css": f"@import 's{i + 1}.css'; " + rule for i in range(5)},
        "ring.css": "@import 'ring.css'; @import url(s5.css); @import 'print.css' print; @import 'http://x.org/y.css'; " + rule,
    })
    seed("a-sheet-named-twice", {
        "links.xhtml": sheets_page(sheets_link("a.css") + sheets_link("b.css") + sheets_link("a.css")),
        "imports.xhtml": sheets_page(sheets_link("c.css") + sheets_link("d.css")),
        "a.css": rule, "b.css": rule, "shared.css": "p { text-indent: 3em }",
        "c.css": "@import 'shared.css'; p { text-indent: 1em }", "d.css": "@import 'shared.css'; h1 { margin: 0 }",
    })
    # One sheet that two links and an import name in three cases, one that
    # imports itself in another case, and two sheets whose names differ only
    # in a byte that is no ASCII letter, as a capital differs from its small
    # letter.
    seed("a-sheet-named-in-other-cases", {
        "one.xhtml": sheets_page(sheets_link("Css/Main.css") + sheets_link("css/other.css")),
        "two.xhtml": sheets_page(sheets_link("css/MAIN.css") + sheets_link("css/x{1}.css") + sheets_link("css/x[1].css")),
        "css/main.css": rule, "css/other.css": "@import 'main.CSS'; @import 'Other.css'; " + rule,
        "css/x[1].css": rule, "css/x{1}.css": rule,
    })
    seed("styles-of-every-kind", {
        "page.xhtml": sheets_page(
            "<style>p { text-indent: 1em</style><style>h1 { font-weight: bold }</style>"
            "<style type='text/x-other'>p { margin: 9em }</style><style></style>"
            "<style>@import 'a.css'; p { text-indent: 1em }</style><style><b>p { margin: 0 }</b> h2 { margin: 0 }</style>"
            "<!--[if gte mso 9]><style>p { text-indent: 1em }</style><![endif]-->" + sheets_link("a.css")),
        "long.xhtml": sheets_page("<style>h1 { margin: 0 }</style><style>p.long { margin: 0 } " + " " * 80 +
                                  "</style><style>h2 { margin: 0 }</style>"),
        "a.css": rule,
    }, choices=1 << 2)
    seed("a-style-of-another-type-and-no-other", {
        "page.xhtml": sheets_page("<style type='text/x-other'>p { margin: 9em }</style>"),
        "typed.xhtml": sheets_page("<style type=' Text/CSS '>p { margin: 9em }</style>"),
    })
    # The room is 64 bytes: a style of 63 bytes fits with its terminating byte, and one of 64 does not.
    fits = "p { margin: 0 }".ljust(63)
    seed("a-style-that-just-fits-and-one-a-byte-longer", {
        "fits.xhtml": sheets_page(f"<style>{fits}</style>"),
        "long.xhtml": sheets_page(f"<style>{fits} </style>"),
        "two.xhtml": sheets_page(f"<style>{fits[:31]}</style><style>{fits[:31]}</style>"),
        "three.xhtml": sheets_page(f"<style>{fits[:31]}</style><style>{fits[:32]}</style><style>p{{}}</style>"),
    }, choices=1 << 2)
    seed("styles-that-would-read-otherwise-run-together", {
        "page.xhtml": sheets_page("<style>p { text-indent: 1em } h1 { margin: 0</style><style>} h2 { margin: 0 } "
                                  "h3 { margin: 0 }</style><style>h4 { margin: 0 }</style>"),
        "after.xhtml": sheets_page("<style>h5 { margin: 0 }</style>"),
    })
    seed("a-head-cut-short-inside-a-style", {
        "cut.xhtml": "<html><head><style>p { margin: 0 }</style><style>h1 { margin: 0 } h2 { margin: 0 }",
        "only.xhtml": "<html><head><style>p { margin: 0 } h1 { margin: 0 }",
    })
    # The target first looks up a document of this name, expecting none.
    seed("a-file-with-the-name-of-the-document-that-is-not-there", {
        "no such document": sheets_page(sheets_link("a.css") + sheets_link("gone.css")),
        "page.xhtml": sheets_page(sheets_link("a.css")),
        "a.css": rule,
    })
    seed("more-imports-than-are-remembered", {
        "page.xhtml": sheets_page(sheets_link("a.css")),
        "a.css": "".join(f"@import 'i{i % 5}.css';" for i in range(70)) + rule,
        **{f"i{i}.css": rule for i in range(5)},
    })
    seed("an-entity-in-the-head", {
        "page.xhtml": "<!DOCTYPE html PUBLIC '-//W3C//DTD XHTML 1.1//EN' 'http://www.w3.org/TR/xhtml11/DTD/xhtml11.dtd'>"
                      "<html><head><title>A&nbsp;page</title>" + sheets_link("a.css") +
                      "<style>p { text-indent:&nbsp;1em } h1 { margin: 0 }</style></head><body/></html>",
        "a.css": rule,
    })
    seed("the-head-and-no-more", {
        "body.xhtml": sheets_page(sheets_link("a.css"), sheets_link("late.css") + "<style>p { margin: 0 }</style>" + "x" * 3000),
        "drawing.xhtml": "<svg xmlns='http://www.w3.org/2000/svg'><link rel='stylesheet' href='a.css'/></svg>",
        "broken.xhtml": "<html><head>" + sheets_link("a.css") + "<meta charset='utf-8'><style>p { margin: 0 }</style></head><body/></html>",
        "cut.xhtml": "<html><head>" + sheets_link("a.css") + "<style media='print'>p { margin: 0 }",
        "nothing.xhtml": "", "text.xhtml": "Not XML at all.", "a.css": rule, "late.css": rule,
    })


# Computed element styles: a sheet with every way of converting a value
# into an amount, and a document with every kind of element, the
# attributes that describe how something looks or what it is, and an
# element that is not displayed with something inside it.
STYLES_SHEET = rb"""html { font-size: 110%; margin: 1em } body { margin: 0 5% 2em; padding: 1px; line-height: 1.4 }
h1 { font-size: 2.5rem; margin: 2em 0 1em; text-align: center; page-break-before: always; page-break-after: auto }
p { text-indent: 1.5em; margin: 0; text-align: justify; line-height: 120% } .first::first-letter { float: left;
  font-size: 3em; font-weight: bold; font-family: Georgia } .small { font-size: small } .big { font-size: 18px }
.rem { font-size: 1.2rem; margin-left: 2rem; line-height: 1.5rem } .px { line-height: 20px; margin: 10px 2.5% -1em 1in }
.sans { font-family: "Trade Gothic", sans-serif } .unset { font-family: initial; font-weight: initial;
  text-align: initial; line-height: normal; text-indent: initial; list-style: initial }
.b6 { font-weight: 600 } .b5 { font-weight: 500 } .er { font-weight: bolder } .u { text-decoration: underline }
.s { text-decoration: line-through } .nou { text-decoration: none } .up { vertical-align: super }
.down { vertical-align: -0.2em } .base { vertical-align: baseline } .caps { font-variant: small-caps }
.same { font-weight: inherit; font-style: inherit; font-size: inherit; text-align: inherit; text-indent: inherit;
  line-height: inherit; list-style-type: inherit; vertical-align: inherit; font-family: inherit; font-variant: inherit }
.own { margin: inherit; padding: inherit; width: inherit; height: inherit; float: inherit; display: inherit;
  break-before: inherit; break-after: inherit; break-inside: inherit }
.block { display: block } .inline { display: inline } .item { display: list-item } .gone { display: none }
.auto { margin: 0 auto; width: 75% } .left { float: left; height: 2em } .keep { break-after: avoid;
  break-inside: avoid; break-before: avoid } .none { list-style-type: none } .roman { list-style: upper-roman }
.huge { font-size: 99999em; margin: 99999em -99999px; line-height: 99999; text-indent: -99999% }
"""

STYLES_DOCUMENT = b"""<html|xml:lang|en-GB|lang|fr
<head
<title
>
>
<body
<h1|class|keep
<small
>
<big|class|same
>
>
<h2
>
<h3
>
<h4
>
<h5|class|rem
>
<h6|align|RIGHT
>
<p|class|first small
<i
<b
<sup
<em|class|base
>
>
>
>
<span|class|big up
<span|class|down
>
>
>
<div|class|px sans
<p|class|rem unset
<code|class|same
>
<kbd
>
>
<pre
<span
>
>
>
<p|class|b6 u
<span|class|b5
<span|class|er
<s
<u|class|nou
<ins
>
>
>
>
>
<sub|class|up block
>
>
<blockquote|align|center
<address
>
>
<ul
<li
<ul
<li
<ul|type|Square
<li|type|a
>
>
>
>
>
<li|class|none same
>
>
<ol|type|A|class|roman
<li
>
<li|type|x|class|unset
>
>
<menu
<li
>
>
<dl
<dt
>
<dd
>
>
<figure
>
<hr|align|center
>
<table|align|center
<caption|align|left
>
<tr|align|right
<th
>
<td|align|justify|class|auto
>
>
>
<center
<p|class|own
>
>
<div|class|gone
<p|class|block
<b
>
>
>
<p|hidden|
<i
>
>
<span|class|left item
>
<div|class|inline|dir|rtl
<p|dir|LTR
<span|dir|up
>
>
>
<p|lang|de
<span|xml:lang|de-CH|lang|it
>
<span|lang|
>
<span|lang|DE
>
<span|lang|a-tag-that-is-longer-than-a-tag-may-be
>
>
<p|class|huge
<p|class|huge
<p|class|huge
>
>
>
<math
<mi
>
>
<ruby
<rt
>
>
<unknown|style|font-size: 2em; margin: 1em; display: block; list-style: square
>
>
>
"""

# Every value that the style stack reads, each on a list item with an
# element inside it that sets the same value again, so that a value
# inherited from the enclosing element has something to inherit; all of it
# inside text that is raised, slanted and underlined. In three parts, each
# short enough for the engine to keep whole.
STYLES_WORDS = [
    (b"font-size", b"xx-small x-small small medium large x-large xx-large smaller larger initial inherit 0 12px 2rem"),
    (b"font-weight", b"normal bold bolder lighter 100 600 900 initial inherit"),
    (b"font-style", b"normal italic oblique initial inherit"),
    (b"font-variant", b"normal small-caps initial inherit"),
    (b"font-variant-numeric", b"normal oldstyle-nums tabular-nums initial inherit"),
    (b"text-decoration", b"none underline line-through overline initial inherit"),
    (b"vertical-align", b"baseline sub super top text-top middle bottom text-bottom 2px -2px 50% initial inherit"),
    (b"font-family", b"serif sans-serif monospace cursive Georgia initial inherit"),
    (b"text-align", b"left right center justify start end initial inherit"),
    (b"text-indent", b"0 1.5em -1em 5% 10px 1rem initial inherit"),
    (b"line-height", b"normal 1.2 1.2em 120% 20px 1.5rem 0 initial inherit"),
    (b"list-style-type", b"none disc circle square decimal decimal-leading-zero lower-alpha upper-alpha lower-roman "
     b"upper-roman lower-latin upper-latin initial inherit"),
    (b"display", b"block inline inline-block list-item none initial inherit"),
    (b"margin-left", b"0 auto 1em -1em 5% 10px 1rem initial inherit"),
    (b"padding-top", b"0 1em 5% 10px 1rem initial inherit"),
    (b"width", b"auto 0 10em 50% 100px initial inherit"),
    (b"height", b"auto 0 10em 50% 100px initial inherit"),
    (b"float", b"left right none initial inherit"),
    (b"break-before", b"auto always avoid left right page initial inherit"),
    (b"break-after", b"auto always avoid page initial inherit"),
    (b"break-inside", b"auto avoid initial inherit"),
    (b"white-space", b"normal nowrap pre pre-wrap pre-line break-spaces initial inherit"),
    (b"position", b"static relative absolute fixed sticky initial inherit"),
    (b"top", b"auto 0 -0.5em 2px 50% initial inherit"),
    (b"bottom", b"auto 0 -0.25em -2px 10% initial inherit"),
    (b"text-transform", b"none uppercase lowercase capitalize full-width initial inherit"),
    (b"letter-spacing", b"normal 0 0.12em -0.05em 2px 0.1rem 99em initial inherit"),
]


def styles_words(part: int) -> tuple[bytes, bytes]:
    """The sheet and the document for a third of those properties."""
    words = [(name, n, word) for name, all_words in STYLES_WORDS[part::3] for n, word in enumerate(all_words.split(b" "))]
    sheet = b"".join(b".%s-%d { %s: %s }\n" % (name, n, name, word) for name, n, word in words)
    document = (b"<html|lang|en\n<body\n<ol|type|a\n<sup\n<i\n<u|dir|rtl\n" +
                b"".join(b"<li|class|%s-%d\n<b|class|%s-%d\n>\n>\n" % (name, n, name, n) for name, n, _ in words) +
                b">\n" * 6)
    return sheet, document


# Elements nested deeper than a stack keeps, each naming its own language,
# with one far down that is not displayed and has something inside it.
STYLES_DEEP_DOCUMENT = (b"".join(b"<div|lang|l%d|class|%s\n" % (n, b"gone" if n == 36 else b"big") for n in range(40)) +
                        b"<p\n>\n" + b">\n" * 40)


# The positions of a document's cells in its tables: spans, rows inside a
# group and outside any group, a span that is not a number, a cell inside a
# cell, a table in a cell, tables nested deeper than the code follows, and
# a rowspan beyond the columns that exist.
TABLES_DOCUMENT = (
    b"<body\n<table\n<td\n\"outside a row\n>\n<thead\n<tr\n<th|colspan|2\n\"two wide\n>\n"
    b"<th|rowspan|3\n\"three high\n>\n>\n>\n<tbody\n<tr\n<td|rowspan|2\n\"two high\n>\n<td\n\"beside\n>\n>\n"
    b"<tr\n<td|rowspan|x|colspan|300\n\"no number\n<td\n\"in a cell\n>\n>\n>\n>\n"
    b"<tr\n<td\n<table\n<tr\n<td\n\"inner\n>\n>\n>\n\"after the inner\n>\n>\n>\n" +
    b"<table\n<tr\n<td\n\"deep\n" * 6 + b">\n>\n>\n" * 6 +
    b"<table\n<tr\n<td|colspan|64\n\"wide\n>\n<td|rowspan|2\n\"past\n>\n>\n<tr\n<td\n\"below\n>\n>\n>\n>\n")


# A document's blocks: text directly inside an element and beside blocks,
# white space alone, line breaks, rules and pictures, headings, lists with
# their numbers, a table's cells, quotations, adjoining margins and what
# keeps them apart, page breaks, a first letter's style, and text that
# begins with a float.
BLOCKS_SHEET = rb"""body { margin: 0 5%; line-height: 1.4 } h1 { margin: 2em 0 1em; page-break-before: always }
h2 { page-break-after: avoid } h3 { break-after: always } p { margin: 0; text-indent: 1.5em }
p.first { text-indent: 0; margin-top: 1em } p.first::first-letter { float: left; font-size: 3em; font-weight: bold }
div.first::first-letter { font-variant: small-caps } .drop { float: left; font-size: 3em }
.verse span { display: block; margin-left: 2em } .note { margin: 1em 2em; padding: 0.5em 1em 7px; font-size: 0.9em }
.spacer { height: 2em; margin: 1em 0 } .pull { margin: -0.5em 0 1em -2em } .centre { width: 60%; margin: 2em auto }
.side { float: right; width: 30% } .keep { break-inside: avoid } .gone { display: none } .inl { display: inline }
blockquote { margin: 1em 40px 20px } ol.roman { list-style-type: upper-roman } .item { display: list-item }
td, th { padding: 2px 4px } hr { margin: 1em 25%; height: 1px } .mixed { margin: 4% 0 19px } br.b { display: block }
"""

BLOCKS_DOCUMENT = b"""<html|xml:lang|en
<body
"\r\x0c\t 
<h1
"The first
<i
"heading
>
>
<p|class|first
"It began,
<b
" slowly
>
"\t
<br
>
"a line of its own.
>
<p
<span|class|drop
"T
>
"he letter is dropped.
<span|class|drop
"Not this.
>
>
<p
<b
<span|class|drop
<span|class|drop
#
>
"A
>
>
"picture and a letter.
>
<div
"Text straight in a division.
<p
"Then a paragraph.
>
"And text after it.
<div
>
"And more.
>
<div|class|verse
<p
<span
"A line of verse,
>
"
<span
"and another.
>
>
>
<div|class|note
<p
"A note.
>
<p|class|pull
"Pulled.
>
>
<div|class|spacer
>
<div|class|spacer
<span
"
>
>
<div|class|spacer
<div|style|height: 3px
>
>
<p|class|centre
"Centred.
>
<div|class|side
<p|class|mixed
"To the side.
>
>
<h2
"Kept with what follows
>
<p|class|keep
"Together.
>
<h3
"A page ends
>
<blockquote
<p
"Quoted.
>
<blockquote
"In a quotation.
>
"And after.
>
<ul
<li
"One
>
<li
<p
"Two
>
<p
"Two again
>
>
<li
<ul
<li
"Inside
>
>
"Three
>
<li
<h3
"A heading in an item
>
>
<li
<hr
>
"After a rule.
>
<li|class|gone
"Gone
>
>
<ol|start|5|class|roman
<li
"Five
>
<li|value|9
"Nine
>
<li|value|x
"Ten
>
<ol|start|-2
<li
"Minus two
>
>
>
<ol|start|999999999
<li
>
<li|value|+12
"Twelve
>
>
<p|class|item|value|4
"An item by its display
>
<li
"An item in no list
>
<table
<caption
"A table
>
<tr
<th
"Head
>
<td
"Cell
<p
"and a paragraph
>
>
<td|class|inl
"In line
>
<td
>
>
>
<hr
>
<hr|class|gone
>
<pre
"  kept
"    as written
>
<p
<br
>
"After an empty line.
<br|class|gone
>
<br|class|b
>
<BR
>
>
<p
#
"A picture in a line.
>
<div|class|gone
"Nothing
<p
#
<br
>
>
>
<div|class|first
<div|class|first
>
"The inner one closed.
>
<div|class|first
<hr
>
"After a rule.
>
<i
"Text in no block of its own.
>
<H5
"Capitals
>
<h6|class|inl
"In line
>
>
>
"After everything.
"""

# The same constructs nested deeper than a few open elements, so that
# blocks open and close in elements too deep for the style stack to keep.
BLOCKS_DEEP_DOCUMENT = (b"".join(b"<div|class|%s\n\"at %d\n" % (b"note" if n % 3 else b"spacer", n) for n in range(8)) +
                        b"<p|class|first\n\"text\n<br\n>\n>\n<hr\n>\n<ol\n<li\n\"item\n>\n>\n" + b">\n\"after\n" * 8)


def css_rules_seeds() -> None:

    def seed(name: str, choices: int, *parts: bytes) -> None:
        write("css_rules", name, bytes([choices]) + b"\0".join(parts))

    # The two low bits select the table's memory, the next two the
    # cascade's, and the two after those how the target orders the sheets.
    seed("two-sheets-and-a-document", 0, RULES_SHEET, RULES_SECOND_SHEET, RULES_DOCUMENT)
    seed("the-sheets-the-other-way", 1 << 4, RULES_SHEET, RULES_SECOND_SHEET, RULES_DOCUMENT)
    seed("a-sheet-given-twice", 2 << 4, RULES_SHEET, RULES_SECOND_SHEET, RULES_DOCUMENT)
    seed("a-sheet-left-out", 3 << 4, RULES_SHEET, RULES_SECOND_SHEET, RULES_DOCUMENT)
    seed("a-documents-own-rules-last", 0, RULES_SHEET, RULES_SECOND_SHEET, RULES_OWN_SHEET, RULES_DOCUMENT)
    seed("a-table-with-room-for-part", 1, RULES_SHEET, RULES_SECOND_SHEET, RULES_OWN_SHEET, RULES_DOCUMENT)
    seed("a-table-with-room-for-little", 2, RULES_SECOND_SHEET, RULES_OWN_SHEET, RULES_DOCUMENT)
    seed("a-table-with-room-for-next-to-nothing", 3, RULES_SECOND_SHEET, RULES_DOCUMENT)
    seed("room-for-a-few-open-elements", 1 << 2, RULES_SHEET, RULES_SECOND_SHEET, RULES_DOCUMENT)
    seed("room-for-one-open-element", 2 << 2, RULES_SHEET, RULES_OWN_SHEET, RULES_DOCUMENT)
    seed("room-for-no-open-element", 3 << 2, RULES_SHEET, RULES_OWN_SHEET, RULES_DOCUMENT)
    seed("more-nodes-than-a-table-takes", 0,
         b"".join(b"a%d p { margin-top: %dpx }\n" % (n, n) for n in range(256)) + b"one-more p, q { float: left }\n",
         b"a7 i, a8 > i { width: 1px }", b"<a254\n<a8\n<p\n>\n<i\n>\n<q\n>\n>\n>\n")
    seed("more-classes-than-are-looked-at", 0, b".c0 { float: left } .c15 { width: 1px } .late { height: 1px }",
         b"<p|class|" + b" ".join(b"c%d" % n for n in range(16)) + b" late\n>\n<p|class|late c0 c0\n")
    seed("what-is-asked-and-is-not-so", 0, RULES_SHEET, RULES_ASKING_SHEET, RULES_DOCUMENT)
    # Items nested directly in items, more deeply than a block keeps the
    # markers of, and from right to left; empty items, one of them a rule's
    # and one whose marker is none; and places where a line may end, and the
    # options of a `select`.
    seed("nested-and-empty-items", 0, b"ul { padding-left: 2em } li { margin-left: 3px } .n { list-style-type: none }",
         b"<ol\n<li\n<ul\n<li\n<ol\n<li\n<ul\n<li\n<ol\n<li\n\"five deep\n>\n>\n>\n>\n>\n>\n>\n>\n>\n>\n"
         b"<div|dir|rtl\n<ul\n<li\n<ol\n<li\n\"right to left\n>\n>\n>\n>\n>\n"
         b"<ul\n<li\n>\n<li\n\" \n<span\n>\n>\n<li\n<hr\n>\n>\n<hr|style|display: list-item\n>\n<li|class|n\n>\n"
         b"<li\n<ul\n<li\n>\n>\n>\n>\n"
         b"<p\n\"a long\n<wbr\n>\n\"word\n<select\n<option\n\"one\n>\n<optgroup\n<option\n\"two\n>\n>\n>\n>\n")
    # A selector part of a higher kind outranks any number of a lower kind:
    # a class outranks eight element names, and an id outranks every class
    # that a selector can have.
    seed("one-of-a-higher-kind-over-many-of-a-lower", 0,
         b".a { float: left } a a a a a a a p { float: right } #x { width: 1px } "
         b"p.a.a.a.a.a.a.a.a.a.a.a.a[b][b][b][b][b][b][b]:link:link:link { width: 2px; height: 2px }",
         b"<a\n" * 7 + b"<p|class|a|id|x|b||href|\n")
    # A table of 40 bytes, and what does not fit in it: a name, a list of
    # families, a rule's declarations, and the later selectors of a rule.
    small = b"<p|class|first\n<q\n>\n>\n"
    seed("no-room-for-a-name", 3, b"p { float: left } a-name-that-is-too-long-for-the-table { float: right }", small)
    seed("no-room-for-an-id", 3, b"p { float: left } #an-id-that-is-too-long-for-the-table { float: right }", small)
    # A table of 300 bytes that these rules fill to the last byte, so that
    # there is no room even to begin the one after them.
    seed("no-room-to-begin-a-rule", 2, b"p{float:left}" * 9 + b"p{width:1px}" * 6 + b"p{height:1px}q{float:left}", small)
    seed("no-room-for-a-list-of-families", 3,
         b"p { font-family: A Family With A Long Name, Another Of Them, serif } q { float: left }", small)
    seed("no-room-for-what-a-rule-sets", 3,
         b"p { margin: 1px 2px 3px 4px; padding: 1px 2px 3px 4px; width: 99999px; height: 99999px } q { float: left }",
         small)
    seed("no-room-for-the-later-selectors-of-a-rule", 3, b"p, q, r, s, t, u, v, w { float: left } q { width: 1px }",
         b"q { float: right }", small)
    # The style stack: the two high bits select how many open elements it
    # keeps.
    seed("what-each-element-comes-to", 0, STYLES_SHEET, STYLES_DOCUMENT)
    seed("what-each-element-comes-to-with-three-kept", 1 << 6, STYLES_SHEET, STYLES_DOCUMENT)
    seed("what-each-element-comes-to-with-one-kept", 2 << 6, STYLES_SHEET, STYLES_DOCUMENT)
    seed("what-each-element-comes-to-with-none-kept", 3 << 6, STYLES_SHEET, STYLES_DOCUMENT)
    seed("what-each-element-comes-to-with-no-sheet", 0, STYLES_DOCUMENT)
    seed("elements-deeper-than-are-kept-and-more-languages", 0, STYLES_SHEET, STYLES_DEEP_DOCUMENT)
    seed("elements-deeper-than-three-kept", 1 << 6, STYLES_SHEET, STYLES_DEEP_DOCUMENT)
    for part, kept in enumerate((0, 0, 2 << 6)):
        seed(f"the-words-the-stack-of-styles-reads-{part + 1}-of-3", kept, *styles_words(part))
    # Text that `position: relative` moves up and down, as normalize.css
    # moves `sup` and `sub`, inside text moved the other way, and a block.
    seed("text-moved-up-and-down", 0,
         b"sub, sup { vertical-align: baseline; position: relative } sup { top: -0.5em } sub { bottom: -0.25em }\n"
         b".u { position: relative; top: -2px } .d { position: relative; bottom: -10%; top: 0.2em }\n"
         b".i { position: inherit; top: inherit }",
         b"<p\n<sup\n\"2\n>\n<sub\n\"2\n>\n<span|class|u\n<span|class|d\n<i|class|d\n\"down\n>\n>\n>\n"
         b"<sub|class|u\n>\n<sup|class|d i\n>\n>\n<p|class|u\n<span|class|u\n>\n>\n")
    # The blocks of a document, which the target finds while keeping as
    # many open elements as the style stack keeps.
    seed("the-blocks-of-a-document", 0, BLOCKS_SHEET, BLOCKS_DOCUMENT)
    seed("the-blocks-of-a-document-with-three-kept", 1 << 6, BLOCKS_SHEET, BLOCKS_DOCUMENT)
    seed("the-blocks-of-a-document-with-none-kept", 3 << 6, BLOCKS_SHEET, BLOCKS_DOCUMENT)
    seed("the-blocks-of-a-document-with-no-sheet", 0, BLOCKS_DOCUMENT)
    seed("blocks-deeper-than-three-kept", 1 << 6, BLOCKS_SHEET, BLOCKS_DEEP_DOCUMENT)
    seed("blocks-deeper-than-one-kept", 2 << 6, BLOCKS_SHEET, BLOCKS_DEEP_DOCUMENT)
    seed("the-cells-of-tables", 0, BLOCKS_SHEET, TABLES_DOCUMENT)
    seed("the-cells-of-tables-with-three-kept", 1 << 6, BLOCKS_SHEET, TABLES_DOCUMENT)
    # Quotations, and what the rules for elements' `::before` and `::after`
    # generate, in a document nested deeper than the stack keeps with one
    # open element.
    quoting = (b"q::before { content: no-open-quote } .o::before { content: open-quote } .c::after { content: close-quote }"
               b"\n.n { quotes: none } .a { quotes: auto } .e q::before, .e q::after { content: none } "
               b".both, .both::after { content: close-quote; float: left }\n")
    quotations = (b"<p\n<q\n\"a\n<q|class|o\n<span|class|n\n<q\n\"b\n>\n<i|class|a\n<q\n>\n>\n>\n>\n>\n>\n"
                  b"<p|class|e\n<q\n>\n<q|class|c|hidden|\n>\n>\n<div|class|both\n<q|class|o c\n#\n>\n>\n"
                  b"<q\n<b|hidden|\n<q\n>\n>\n>\n")
    seed("quotations", 0, quoting, quotations)
    seed("quotations-with-one-kept", 2 << 6, quoting, quotations)
    # Reversed lists, whose items DocumentBlocks numbers in a second walk:
    # with and without a start, with an item's own value, with a list nested
    # in an item and a hidden item, and more of them than it counts.
    reversed_lists = (b"<body\n<ol|reversed|\n<li\n\"Three\n>\n<li|value|7\n\"Seven\n>\n<li\n\"Six\n<ol\n<li\n\"Own\n>\n"
                      b">\n>\n<li|style|display: none\n>\n>\n<ol|start|2|reversed|reversed\n<li\n\"Two\n>\n<li\n\"One\n>\n"
                      b">\n" + b"<ol|reversed|\n<li\n\"Two\n>\n<li\n\"One\n>\n>\n" * 16 + b">\n")
    seed("reversed-lists", 0, BLOCKS_SHEET, reversed_lists)
    seed("reversed-lists-with-three-kept", 1 << 6, BLOCKS_SHEET, reversed_lists)
    # Drawings, of which only the pictures are shown: one with text and a
    # picture in a paragraph, one with shapes alone, one with a line end and a
    # rule, a hidden one, and a cover's wrapper with a drawing inside it.
    drawings = (b"<body\n<p\n\"one \n<svg\n<desc\n\"What it shows\n>\n<text\n\"A \n<tspan\n\"label\n>\n>\n<g\n<image\n#\n"
                b">\n>\n>\n\" two\n>\n<div\n<svg:svg\n<svg:path|d|M 0 0\n>\n>\n>\n<p\n\"three \n<SVG\n\"with\n<br\n>\n"
                b"<hr\n>\n>\n\" four\n>\n<svg|style|display: none\n<text\n\"Hidden\n>\n>\n<svg\n\" \n<svg\n<image\n#\n"
                b">\n>\n\" \n>\n>\n")
    seed("drawings", 0, BLOCKS_SHEET, drawings)
    seed("drawings-with-three-kept", 1 << 6, BLOCKS_SHEET, drawings)
    # Notes: a footnote with a rule, endnotes in a list of notes, a note by each
    # of its roles, one that begins with a line's end, a `br` that is a note, a
    # `type` with another prefix, an inline note in a paragraph, and attributes
    # that mark no note. With three elements kept, the endnote is deeper than
    # DocumentBlocks keeps.
    notes = (b"<body\n<p\n\"A reference\n<a|epub:type|noteref|href|#n1\n\"1\n>\n>\n<aside|epub:type|footnote|id|n1\n"
             b"<p\n\"One\n>\n<p\n\"Two\n>\n<hr\n>\n>\n<section|epub:type|endnotes\n<h2\n\"Notes\n>\n<ol\n"
             b"<li|epub:type|endnote footnote\n<p\n\"Three\n>\n>\n>\n>\n<div|role|doc-footnote\n<br\n>\n\"Four\n>\n"
             b"<div|role|doc-endnote\n\"By the other role\n>\n<div\n<br|epub:type|footnote\n>\n\"After a note's br\n>\n"
             b"<div|x:type| rearnote\t\n\"Five\n>\n<p\n\"Text \n<span|epub:type|note\n\"inside\n>\n>\n"
             b"<div|epub:type|Footnote noteref|role|note doc-endnotes\n\"Not a note\n>\n<ol|type|note\n<li\n"
             b"\"Nor this\n>\n>\n>\n")
    seed("notes", 0, BLOCKS_SHEET, notes)
    seed("notes-with-three-kept", 1 << 6, BLOCKS_SHEET, notes)
    seed("a-document-and-no-sheet", 0, RULES_DOCUMENT)
    seed("a-sheet-and-no-document", 0, RULES_SHEET, b"")
    seed("nothing", 0)


# ---- svg_tags: byte 0 (how the file is split and returned), then a file ----

DRAWING = b"""<?xml version="1.0" encoding="UTF-8"?>
<!-- A drawing with something of everything the renderer draws. -->
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 80 48" width="160" height="96">
  <title>Shapes</title>
  <rect width="100%" height="100%" fill="#eee"/>
  <g transform="translate(4 4)" fill="#444">
    <rect x="0" y="0" width="24" height="16" rx="3"/>
    <circle cx="40" cy="8" r="8" fill="black"/>
    <ellipse cx="60" cy="8" rx="10" ry="5" style="fill: rgb(50%, 50%, 50%); fill-opacity: .5"/>
    <g transform="rotate(15 16 30)">
      <polygon points="4,24 28,24 28,44 16,36 4,44" fill="#888" fill-rule="evenodd"/>
      <polyline points="8 28 24 28 16 34" fill="white"/>
    </g>
  </g>
  <path fill-rule="evenodd" d="M44 28h28v16h-28z M50 32v8h16v-8z" opacity="0.8"/>
  <path d="M46 30c2-4 5 4 8 0s4 5 1 6z" transform="translate(1)" fill="#222"/>
  <svg x="48" y="33" width="20" height="6" viewBox="0 0 100 100" preserveAspectRatio="none">
    <circle cx="50" cy="50" r="50" fill="&#35;222"/>
  </svg>
  <g display="none"><rect width="80" height="48"/></g>
</svg>
"""

# What the renderer leaves out, each of which it has to report.
LEFT_OUT = b"""<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" width="40" height="24">
<defs><linearGradient id="g"><stop offset="0" stop-color="#000"/></linearGradient>
<clipPath id="c"><rect width="9" height="9"/></clipPath><path id="p" d="M0 0h5v5z"/></defs>
<style>rect { fill: #333 } .a { stroke: red }</style>
<use xlink:href="#p" x="3" y="3"/><image href="picture.png" width="9" height="9"/>
<text x="2" y="20">Words <tspan>and more</tspan></text>
<rect width="8" height="8" stroke="#000" stroke-width="2" fill="url(#g) #666" clip-path="url(#c)"/>
<line x1="0" y1="0" x2="40" y2="24" stroke="black"/>
<g opacity=".5" mask="url(#m)" filter="url(#f)"><path d="M10 10h8v8z" marker-end="url(#k)"/></g>
<switch><foreignObject width="9" height="9"><p>Words</p></foreignObject><rect x="20" width="4" height="4"/></switch>
<rect x="30" width="4" height="4"><animate attributeName="x" to="9"/></rect><blink/><rect width="four" height="4"/>
</svg>
"""

DEFINED_BODY = (b"<defs><path id='MJMAIN-31' d='M6 2l3-1v10h3v1H5v-1h3V3L6 4z'/>"
                b"<path id=\"MJMATHI-78\" d='M2 6c1-2 3-2 4 0l1 2 2-2c1-1 2 0 1 1l-3 2 1 3c1 2 2 1 3 0l1 1c-2 2-4 2-5 0l-1-2"
                b"-2 2c-1 1-2 0-1-1l3-2-1-3c-1-1-2-1-3 0z'/>\n"
                b"<g id='frac' fill='#333'><use xlink:href='#MJMAIN-31' x='4'/><rect y='13' width='20' height='1'/>"
                b"<use xlink:href='#MJMATHI-78' x='3' y='13' fill='#777'/></g></defs>\n"
                b"<g transform='translate(1 0)'><use xlink:href='#frac'/></g>\n"
                b"<use href='#frac' transform='translate(22 2) scale(.75)' fill='#999' fill-opacity='.8'/>"
                b"<use href='#MJMATHI-78' x='26' y='12' style='fill:#222'></use>")
DEFINED = (b"<svg xmlns='http://www.w3.org/2000/svg' xmlns:xlink='http://www.w3.org/1999/xlink' width='40' height='24'>"
           + DEFINED_BODY + b"</svg>")

LONG_DATA = b"M2 20" + b"l.3-.1 .05.2" * 120 + b"L38 22 2 22z"


def svg_tags_seeds() -> None:

    def seed(name: str, piece: int, taken: int, file: bytes) -> None:
        write("svg_tags", name, bytes([piece | (taken << 3)]) + file)

    seed("a-drawing", 0, 0, DRAWING)
    seed("a-drawing-a-byte-at-a-time", 1, 0, DRAWING)
    seed("a-drawing-with-its-values-handed-back", 5, 1, DRAWING)
    seed("a-long-value-handed-back-three-bytes-at-a-time", 6, 2, b"<path d='" + LONG_DATA + b"' fill='#000'/>")
    seed("entities-and-characters-by-number", 3, 0,
         b"<a b='&lt;&gt;&amp;&quot;&apos;&#65;&#x20AC;&#x1F600;&ns_svg;&#0;&#xD800;'>x &amp; y &; R&D &amp z</a>")
    seed("comments-instructions-and-a-document-type", 2, 0,
         b"<?xml version='1.0'?><!DOCTYPE svg PUBLIC '-//W3C//DTD SVG 1.1//EN' \"svg11.dtd\" [\n"
         b"  <!ENTITY ns_svg \"http://www.w3.org/2000/svg\">\n  <!ENTITY more '>>'>\n]>\n"
         b"<!-- a comment -- with > and <tags/> in it ---><?php echo '?'; ?><svg/>")
    seed("text-marked-as-text", 4, 3, b"<style><![CDATA[ .a > .b { fill: red } ]] ]]]></style><a><![CDATA[x]y]]z]]]]></a>")
    seed("a-name-too-long", 0, 0, b"<" + b"n" * 60 + b" " + b"a" * 60 + b"='1'></" + b"n" * 60 + b">")
    seed("either-quote-and-space-anywhere", 4, 0, b"<a\n  b = \"it's\"\tc\r\n=\n'say \"x > y\"' d e=''  >\n</a  >")
    seed("not-closed", 0, 0, b"<svg><g><rect/>")
    seed("closed-twice", 0, 0, b"<svg></svg></svg>")
    seed("cut-short-inside-a-value", 7, 0, DRAWING[: DRAWING.index(b"rotate(15") + 6])
    seed("not-tags", 0, 0, b"<a>< b/><1/></><!-x-->")
    seed("nothing", 0, 0, b"")


# ---- svg_sheet: byte 0 (how the sheet is split), then a style sheet ----

INKSCAPE_SHEET = (b"\n\t.st0{fill:#1D1D1B;}\n\t.st1{fill:none;stroke:#1D1D1B;stroke-width:0.5;stroke-miterlimit:10;}\n"
                  b"\t.st2{font-family:'MyriadPro-Regular';}\n\t.st3{font-size:12px;letter-spacing:1;}\n"
                  b"\tpath , rect{fill-opacity:.5}\n")


def svg_sheet_seeds() -> None:

    def seed(name: str, piece: int, sheet: bytes) -> None:
        write("svg_sheet", name, bytes([piece]) + sheet)

    seed("a-sheet", 7, INKSCAPE_SHEET)
    seed("a-sheet-a-byte-at-a-time", 0, INKSCAPE_SHEET)
    seed("comments-and-marks", 2, b"<!-- /* a { fill: red } */ .a /**/ { fill : /* x */ blue } --> /")
    seed("strings-and-brackets", 3, b".a{font-family:\"x;}\\\"y\";fill:url(a;b);stroke:'}'}.b{fill:url(#g) #000}")
    seed("selectors-it-does-not-read", 4, b"g path{fill:red}#i{fill:red}.a.b,.c{fill:red}*{fill:red}[x]{}.d:hover{}.e{fill:blue}")
    seed("at-rules", 5, b"@import url(x.css);@media print { .a { fill: red } @page {} } .b{fill:blue}@font-face{src:'}'}")
    seed("blocks-and-mistakes-inside-a-rule", 1, b".a{fill;stroke:{x};:red;fill:blue;{q:1}opacity:1;;}}.b{FILL:RED}")
    seed("too-long", 6, b"." + b"n" * 130 + b"{fill:red}.a{fill:" + b"v" * 90 + b";stroke:red;" + b"p" * 40 + b":1}")
    seed("cut-short", 2, b".a{fill:red}.b{stroke:'none")
    seed("nothing", 0, b"")


# ---- svg_values: byte 0 (what the text is read as), eight bytes of a box and a space, then the text ----


def svg_values_seeds() -> None:
    # A box of 100 by 50 units beginning at (75, -37.5), into a space of 600 by 300 pixels beginning at (6, 9).
    numbers = struct.pack("<bbBBbbBB", 2, -1, 99, 49, 2, 3, 199, 99)

    # A box of a different shape from its space, so that its placement shows: 40 steps by 120 into 200 by 50.
    tall = struct.pack("<bbBBbbBB", -3, 4, 39, 119, -2, 1, 199, 49)

    def seed(name: str, reading: int, text: str, box: bytes = numbers) -> None:
        write("svg_values", name, bytes([reading]) + box + text.encode())

    for index, text in enumerate(["12", "1.5px", "50%", "2em", "1e2pt", "-4.25mm", "3PC", "9999999in"]):
        seed(f"a-length-{index}", 0, text)
    for index, text in enumerate(["5, 3", "1 2 3 4 5 6 7 8", "4 -2,1e2% 3mm", "1,,2", "1 2 3 4 5 6 7 8 9"]):
        seed(f"a-list-of-lengths-{index}", 0, text)
    for index, text in enumerate(["#abc", "#A1b2C3", "#ff000080", "rgb(255, 0, 0)", "rgba(10% 20% 30% / 50%)", "Black",
                                  "transparent", "rgb(300,-5,1e1)"]):
        seed(f"a-colour-{index}", 1, text)
    for index, text in enumerate(["none", "currentColor", "inherit", "url(#gradient) #fff", "url(#gradient)",
                                  "url( '#a' ) none", " grey ", "url(#gradient) bogus", "url(#gradient"]):
        seed(f"a-paint-{index}", 2, text)
    for index, text in enumerate(["0.5", "50%", "2", "-1"]):
        seed(f"an-opacity-{index}", 3, text)
    for index, text in enumerate(["0 0 100 50", "-1.5,2 , 3.25\n4e1", "0 0 10-5"]):
        seed(f"a-view-box-{index}", 4, text)
    for index, text in enumerate(["xMidYMid meet", "xMinYMax slice", "none", "defer xMaxYMin", "xMaxYMid"]):
        seed(f"a-fitting-{index}", 5, text)
        seed(f"a-fitting-of-a-tall-box-{index}", 5, text, tall)
    seed("a-fitting-of-a-tall-box-to-cover-its-space", 5, "xMidYMid slice", tall)
    for index, text in enumerate(["translate(10 20) scale(2) rotate(30 5 5)", "skewX(10),skewY(-5) matrix(1 0 0 1 3 4)",
                                  "scale(2047) translate(9e9)", "", "rotate(bad)"]):
        seed(f"a-transform-{index}", 6, text)
    for index, text in enumerate(["12", "none", "#fff", "xMidYMid", "0 0 1 1", "scale(2)", " "]):
        seed(f"read-every-way-{index}", 7, text)


# ---- svg_path: bytes 0 and 1 (how the data and the picture are split, and how the path is drawn), then path data ----


def svg_path_seeds() -> None:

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


# ---- svg: bytes 0 and 1 (how the file and the picture are split, and how much room there is for what the
# file defines), then a file ----


def svg_seeds() -> None:

    def seed(name: str, file: bytes, piece: int = 0, rows: int = 0, size: int = 0, tolerance: int = 0,
             room: int = 0, turn: int = 0, thinnest: int = 0) -> None:
        write("svg", name, bytes([piece | (rows << 3) | (size << 6),
                                  tolerance | (room << 2) | (turn << 5) | (thinnest << 7)]) + file)

    def drawing(body: bytes, attributes: bytes = b"width='40' height='24'") -> bytes:
        return b"<svg xmlns='http://www.w3.org/2000/svg' " + attributes + b">" + body + b"</svg>"

    seed("a-drawing", DRAWING)
    seed("a-drawing-a-byte-at-a-time-in-strips-of-one-row", DRAWING, piece=1, rows=1)
    seed("a-drawing-in-a-tall-picture", DRAWING, piece=4, rows=4, size=1, tolerance=1)
    seed("a-drawing-in-a-picture-of-seven-by-five", DRAWING, piece=5, rows=2, size=2, tolerance=2)
    seed("a-drawing-in-a-large-picture", DRAWING, piece=6, rows=6, size=3, tolerance=3)
    seed("what-is-left-out", LEFT_OUT, piece=3, rows=3)
    seed("long-path-data", drawing(b"<path fill='#333' d='" + LONG_DATA + b"'/>"), piece=5, rows=2)
    seed("long-path-data-with-its-transform-after-it",
         drawing(b"<path d='" + LONG_DATA + b"' transform='translate(2 -3)'/><rect width='4' height='4'/>"), piece=6, rows=5)
    seed("short-path-data-with-its-transform-after-it",
         drawing(b"<path d='M0 0h8v8h-8z' fill='#555' transform='translate(12 6) rotate(20)'/>"), piece=2, rows=1)
    seed("long-points", drawing(b"<polygon points='" + b"1,1 30,2 16,20 " * 60 + b"' fill-rule='evenodd'/>"), piece=4, rows=7)
    seed("groups-nested-too-deep", drawing(b"<g>" * 40 + b"<rect width='9' height='9'/>" + b"</g>" * 40 + b"<circle r='6'/>"), rows=4)
    seed("an-svg-inside-another",
         drawing(b"<svg x='4' y='3' width='30' height='16' viewBox='-5 0 20 10' preserveAspectRatio='xMaxYMin slice'>"
                 b"<rect width='50%' height='100%'/><svg width='5' height='5'><circle cx='50%' cy='50%' r='40%'/></svg></svg>"),
         piece=3, rows=2)
    seed("lengths-in-every-unit",
         drawing(b"<rect x='1mm' y='.1cm' width='.25in' height='9pt' rx='1pc' ry='.2em'/><circle cx='50%' cy='3ex' r='10%'/>",
                 b"width='1in' height='48pt' viewBox='0 0 96 64' preserveAspectRatio='xMinYMax meet'"), piece=4, size=3)
    seed("paint-every-way",
         drawing(b"<g fill='#888' color='#333' fill-opacity='.5' style='fill-rule:evenodd;opacity:.8'>"
                 b"<path d='M2 2h20v20h-20zM6 6h12v12h-12z' fill='currentColor'/>"
                 b"<rect x='20' width='16' height='16' style=' fill : rgba(0,0,0,.5) !important ; fill-opacity: 75% ;'/>"
                 b"<circle cx='30' cy='12' r='8' fill='inherit' visibility='hidden'/></g>"), piece=2, rows=5)
    seed("no-view-box-and-no-size", drawing(b"<rect width='150' height='75'/>", b""), rows=3)
    seed("a-view-box-of-no-size", drawing(b"<rect width='9' height='9'/>", b"viewBox='0 0 0 10'"))
    seed("numbers-too-large", drawing(b"<path d='M0 0h99999999v9e9H-9e9z' transform='scale(2047)'/>"
                                      b"<rect x='-9e9' y='9e9' width='9e9' height='9e9' rx='9e9'/><circle r='9e9'/>",
                                      b"viewBox='-9e9 9e9 9e9 9e9'"), piece=4, rows=1)
    seed("not-a-drawing", b"<html><body><svg><rect width='9' height='9'/></svg></body></html>")
    seed("cut-short-inside-an-outline", DRAWING[: DRAWING.index(b"h28v16") + 3], piece=3, rows=3)
    # Cut short while the renderer is in the middle of something: path data
    # too long to hold, which has reached the filler by then, and elements
    # that the renderer is skipping.
    seed("cut-short-inside-long-path-data",
         drawing(b"<rect width='4' height='4'/><path fill='#333' d='" + LONG_DATA)[:900], piece=5, rows=2)
    seed("cut-short-inside-what-is-passed-over",
         drawing(b"<rect width='9' height='9'/><defs><g><symbol><path d='M0 0h9v9z'/>")[:-6], piece=2, rows=2)
    seed("tags-that-go-wrong", drawing(b"<rect width='9' height='9'/><<<"), piece=1)
    seed("more-after-the-drawing", drawing(b"<rect width='9' height='9'/>") + b"<rect width='40' height='24'/><svg/>")

    # What a file defines in one place and uses in another, and what a nested svg clips.
    seed("things-defined-and-used", DEFINED)
    seed("things-defined-and-used-a-byte-at-a-time-in-strips-of-one-row", DEFINED, piece=1, rows=1)
    seed("things-defined-and-used-in-a-large-picture", DEFINED, piece=4, rows=5, size=3, tolerance=1)
    # With no memory to keep them in, and with room for none of them, for the first, and for all but the last.
    for room, name in ((1, "no"), (2, "24-bytes-of"), (3, "96-bytes-of"), (4, "300-bytes-of"), (5, "1024-bytes-of")):
        seed(f"things-defined-and-used-with-{name}-room", DEFINED, piece=3 + room % 3, rows=room, room=room)
    # With 24 bytes: the first definition occupies 22 of them, which leaves fewer than the eight that record its place.
    seed("room-for-something-and-not-for-where-it-is",
         drawing(b"<defs><path id='first-one'/><rect id='b' width='4' height='4'/></defs><use href='#first-one'/><use href='#b'/>"),
         piece=2, rows=2, room=2)
    seed("long-path-data-defined-and-used-twice",
         drawing(b"<defs><path id='long' d='" + LONG_DATA + b"'/></defs><use href='#long' fill='#555'/>"
                 b"<use href='#long' transform='translate(40 24) rotate(180)' fill-opacity='.5'/>"), piece=6, rows=3)
    seed("something-that-uses-itself",
         drawing(b"<defs><g id='a'><rect width='3' height='3'/><use href='#a' x='4' y='2'/></g></defs><use href='#a'/>"),
         piece=2, rows=4)
    seed("things-that-use-things-that-use-things",
         drawing(b"<defs><rect id='u0' width='2' height='1'/>"
                 + b"".join(b"<g id='u%d'>" % level + b"".join(b"<use href='#u%d' x='%d' y='%d'/>" % (level - 1, 3 * step, step)
                                                               for step in range(6)) + b"</g>" for level in range(1, 6))
                 + b"</defs><use href='#u5'/><use href='#u3' y='12'/>"), piece=5, rows=6)
    seed("a-symbol-and-an-svg-used",
         drawing(b"<defs><symbol id='s' viewBox='0 0 10 10'><circle cx='5' cy='5' r='7'/></symbol>"
                 b"<svg id='v' width='6' height='6' viewBox='0 0 2 2'><rect width='3' height='1'/></svg></defs>"
                 b"<use href='#s' x='2' y='2' width='12' height='8'/><use href='#s' x='20'/>"
                 b"<use href='#v' x='18' y='14'/><use href='#v' y='14' width='16' height='9'/><symbol><rect width='40' height='24'/></symbol>"),
         piece=4, rows=2)
    seed("an-svg-that-cuts-off-what-is-in-it",
         drawing(b"<svg x='4.5' y='3.25' width='20' height='10'><circle cx='10' cy='5' r='11' fill='#444'/>"
                 b"<svg x='12' y='-3' width='20' height='9' overflow='hidden'><rect x='-9' y='-9' width='99' height='99' fill='#999'/></svg>"
                 b"<svg x='2' y='6' width='5' height='9' overflow='visible'><rect x='-1' width='9' height='9'/></svg></svg>"
                 b"<g transform='translate(30 14) rotate(30)'><svg width='6' height='6'><rect x='-3' y='-3' width='12' height='12'/></svg></g>"
                 b"<g transform='translate(40 0) scale(-1 1)'><svg x='1' y='18' width='7' height='5' style='overflow: auto'>"
                 b"<circle r='9'/></svg></g>"), piece=3, rows=3)
    seed("uses-that-find-nothing",
         drawing(b"<use href='#later'/><defs><rect id='later' width='4' height='4'/><rect id='&#97;' width='4' height='4'/>"
                 b"<rect id=\"a'b\" width='4' height='4'/><rect id='' width='4' height='4'/><rect id='aa' id='b' width='4' height='4'/>"
                 b"</defs><rect id='out' width='4' height='4'/><use/><use href=''/><use href='#'/><use href='later'/>"
                 b"<use href='#a'/><use href='#b'/><use href='#out'/><use href='" + b"#" + b"n" * 80 + b"'/>"
                 b"<use href='#later' x='10'><rect width='40' height='24'/><use href='#later' y='10'/></use>"
                 b"<use href='#aa' x='20' display='none'/><use href='#aa' x='20' y='10' opacity='.5' visibility='hidden'/>"),
         piece=2, rows=5)
    seed("cut-short-inside-what-is-defined",
         drawing(b"<rect width='9' height='9'/><defs><g id='a'><path id='b' d='M0 0h9v9z'/><rect id='c' width='5'")[:-6],
         piece=3, rows=2)
    seed("cut-short-as-something-is-used",
         drawing(b"<defs><g id='a'><path d='M0 0h9v9z'/><rect y='10' width='5' height='5'/></g></defs><use href='#a'/>")[:-6],
         piece=1, rows=3)
    seed("tags-that-go-wrong-inside-what-is-defined",
         drawing(b"<defs><rect id='a' width='9' height='9'/><g id='b'><<</g></defs><use href='#a'/>"), piece=4, rows=1)

    # Constructs that the engine would take a long time to reach by mutating bytes, since each needs several
    # tags that agree with one another.
    dot = b"<defs><rect id='dot' width='3' height='2'/></defs>"
    seed("groups-inside-what-is-used",
         drawing(b"<defs><g id='a'><g fill='#555'><g><rect width='3' height='3'/></g><circle cx='8' cy='4' r='3'/></g>"
                 b"<g><title>Nothing</title></g><a><rect y='6' width='5' height='2'/></a></g></defs>"
                 b"<use href='#a'/><use href='#a' x='14' y='9' fill='#999'/>"), piece=2, rows=3)
    seed("a-use-that-names-a-use",
         drawing(b"<defs><rect id='dot' width='3' height='2'/><use id='right' href='#dot' x='10'/>"
                 b"<use id='down' href='#right' y='8'><desc>Down</desc></use></defs>"
                 b"<use href='#right'/><use href='#down' fill='#666'/><use href='#down' x='20' y='4'/>"), piece=3, rows=2)
    seed("something-used-at-every-depth-of-groups",
         drawing(dot + b"".join(b"<g><use href='#dot' x='%d' y='%d'/>" % (depth, depth % 20) for depth in range(36))
                 + b"</g>" * 36 + b"<use href='#dot' x='36' y='20'/>"), piece=4, rows=4)
    seed("names-inside-names-deeper-than-are-kept",
         drawing(b"<defs>" + b"".join(b"<g id='n%d'>" % depth for depth in range(11)) + b"<rect width='4' height='3'/>"
                 + b"</g>" * 11 + b"</defs><use href='#n0'/><use href='#n7' x='10'/><use href='#n10' x='20'/>"), piece=5, rows=1)
    seed("definitions-inside-what-is-used",
         drawing(b"<defs><g id='a'><defs><rect id='b' x='10' width='2' height='2'/></defs><rect width='4' height='4'/></g>"
                 b"</defs><use href='#a'/><use href='#b' y='6'/><use href='#a' y='12'/><use href='#b' x='20'/>"),
         piece=1, rows=2, room=4)
    seed("inherit-and-none-for-everything",
         drawing(b"<g fill='#777' fill-rule='evenodd' fill-opacity='.5' color='#333' stroke='#000' stroke-width='0' opacity='.9'>"
                 b"<path d='M2 2h20v20h-20zM6 6h12v12h-12z' fill='inherit' fill-rule='inherit' fill-opacity='inherit'"
                 b" color='inherit' visibility='inherit' stroke='inherit' stroke-width='inherit' opacity='inherit'/>"
                 b"<rect x='24' width='9' height='9' style='fill:inherit;fill-rule:inherit;fill-opacity:inherit;color:inherit;"
                 b"visibility:inherit;stroke:inherit;stroke-width:inherit;opacity:inherit;display:inherit;overflow:inherit'/>"
                 b"<g visibility='collapse'><rect y='12' width='9' height='9' visibility='inherit'/></g>"
                 b"<rect x='12' y='12' width='9' height='9' clip-path='none' mask='none' filter='none' marker-start='none'"
                 b" marker-mid='none' marker-end='none' stroke='none' display='inline'/>"
                 b"<rect x='24' y='12' width='9' height='9' style='clip-path:none;mask:none;filter:none;marker:none'/></g>"),
         piece=2, rows=5)
    seed("long-path-data-in-something-that-cannot-be-read",
         drawing(b"<path transform='rotate(' d='" + LONG_DATA + b"'/><path d='" + LONG_DATA + b"' transform='scale('/>"
                 b"<rect width='4' height='4'/>"), piece=6, rows=2)
    seed("an-svg-in-a-group-that-is-slanted",
         drawing(b"<g transform='skewX(30)'><svg x='4' y='4' width='8' height='8'><rect x='-4' y='-4' width='16' height='16'/>"
                 b"</svg></g><g transform='translate(24 0) skewY(20)'><svg width='8' height='8'><circle r='9'/></svg></g>"),
         piece=3, rows=3)
    # A style sheet, and gradients.
    gradients = (b"<defs><linearGradient id='base' x2='0' y2='1'><stop offset='0' stop-color='#000'/>"
                 b"<stop offset='.4' style='stop-color:#888;stop-opacity:.5'/><stop offset='1' stop-color='#fff'/>"
                 b"</linearGradient><linearGradient id='g' xlink:href='#base' x2='1' spreadMethod='reflect'"
                 b" gradientTransform='rotate(20 .5 .5)'/></defs>"
                 b"<linearGradient id='u' gradientUnits='userSpaceOnUse' x1='5' y1='2' x2='30%' y2='20'>"
                 b"<stop offset='0'/><stop offset='1' stop-color='#ccc' stop-opacity='0'/></linearGradient>")
    seed("a-style-sheet", drawing(b"<style><![CDATA[.st0{fill:#444}rect{fill:#999;fill-opacity:.5}.st1,.st2{display:none}]]>"
                                  b"</style><rect width='9' height='9'/><rect x='10' width='9' height='9' class='st0'/>"
                                  b"<g class='st1'><circle cx='30' cy='5' r='5'/></g>"
                                  b"<path class='x st0' d='M2 12h20v10z' style='fill:#000'/>"), piece=3, rows=3)
    seed("a-style-sheet-a-byte-at-a-time", drawing(b"<style>.a{fill:#888}path{fill-opacity:.5}</style>"
                                                    b"<path class='a' d='M2 2h30v20z'/>"), piece=1, rows=1)
    seed("a-style-sheet-after-what-it-styles", drawing(b"<rect class='a' width='9' height='9'/><style>.a{fill:#888}</style>"
                                                        b"<rect class='a' x='10' width='9' height='9'/>"), piece=2)
    seed("a-style-sheet-with-too-little-room", drawing(b"<style>.a{fill:#888}.b{fill:#444}.c{fill:url(#g)}</style>"
                                                        b"<rect class='a' width='9' height='9'/><rect class='b c' x='10' width='9' height='9'/>"),
         piece=4, rows=2, room=2)
    seed("gradients", drawing(gradients + b"<rect x='2' y='2' width='30' height='10' fill='url(#g)'/>"
                              b"<circle cx='20' cy='16' r='7' fill='url(#u)' fill-opacity='.8'/>"
                              b"<path d='M1 23c10-9 20 9 38 0' fill='url(#base)'/>"), piece=5, rows=3)
    seed("gradients-a-byte-at-a-time-in-strips-of-one-row",
         drawing(gradients + b"<g fill='url(#g)'><rect width='40' height='24'/></g>"), piece=1, rows=1)
    seed("gradients-in-a-large-picture", drawing(gradients + b"<style>.g{fill:url(#u)}</style>"
                                                 b"<g transform='skewX(20) scale(1.5 .7)'><rect class='g' width='30' height='30'/></g>"),
         piece=4, rows=5, size=3)
    seed("gradients-that-come-to-nothing",
         drawing(b"<rect width='9' height='9' fill='url(#later)'/><defs><linearGradient id='later'/>"
                 b"<linearGradient id='flat' x2='0'><stop stop-color='#888'/></linearGradient>"
                 b"<linearGradient id='squashed' gradientTransform='scale(0)'><stop/><stop offset='1'/></linearGradient>"
                 b"<radialGradient id='round'><stop/></radialGradient></defs>"
                 b"<rect x='10' width='9' height='9' fill='url(#flat)'/><rect x='20' width='9' height='9' fill='url(#squashed)'/>"
                 b"<rect x='30' width='9' height='9' fill='url(#round) #444'/><rect y='10' width='9' height='0' fill='url(#flat)'/>"
                 b"<path d='M0 20h40' fill='url(#flat)'/>"), piece=3, rows=2)
    seed("sheets-and-gradients-at-their-limits",
         drawing(b"<style>.a{fill:#888" + b";fill-opacity:0.99999999" * 25 + b"}" + b",".join(b".c%d" % n for n in range(40))
                 + b"{fill:#444}</style><linearGradient id='many' spreadMethod='pad' x2='9e9' gradientTransform='scale(2047)'>"
                 + b"".join(b"<stop offset='%d%%' stop-color='currentColor' stop-opacity='lots'/>" % (n * 10) for n in range(10))
                 + b"</linearGradient><rect class='a c3' width='30' height='20' fill='url(#many)'/>"), piece=3, rows=2)
    # Strokes: every join and cap, dashes, shapes both stroked and filled, and long path data stroked as it arrives.
    strokes = (b"<g fill='none' stroke='#000' stroke-width='2'>"
               b"<path d='M2 2l8 6 8-6' stroke-linejoin='miter' stroke-miterlimit='2'/>"
               b"<path d='M2 10l8 6 8-6' stroke-linejoin='round' stroke-linecap='round'/>"
               b"<path d='M2 18l8 4 8-4' stroke-linejoin='bevel' stroke-linecap='square'/>"
               b"<polyline points='22,2 38,2 22,6 38,6' style='stroke-dasharray:3 1 0 1;stroke-dashoffset:-2'/>"
               b"<line x1='22' y1='10' x2='38' y2='22' stroke-dasharray='1' stroke-linecap='round' stroke-opacity='.5'/>"
               b"<circle cx='30' cy='16' r='4' stroke='#888' stroke-width='10%' fill='#ccc'/>"
               b"<path d='M30 9Z M33 9h0' stroke-linecap='round'/></g>")
    seed("strokes", drawing(strokes), piece=3, rows=3)
    seed("strokes-a-byte-at-a-time-in-strips-of-one-row", drawing(strokes), piece=1, rows=1)
    seed("strokes-stretched-and-turned",
         drawing(b"<g transform='scale(4 1) rotate(10)' stroke='#000' stroke-dasharray='2 1'>" + strokes + b"</g>"),
         piece=4, rows=2, turn=1)
    seed("long-path-data-stroked",
         drawing(b"<path fill='none' stroke='#000' stroke-width='3' stroke-linejoin='round' d='" + LONG_DATA + b"'/>"
                 b"<path stroke='#444' d='" + LONG_DATA + b"'/>"
                 b"<path fill='none' stroke='#000' d='" + LONG_DATA + b"' stroke-width='4'/>"), piece=5, rows=2)
    seed("long-path-data-stroked-by-a-style-sheet",
         drawing(b"<style>.st0{fill:none;stroke:#000;stroke-width:2}path{stroke-linejoin:round}</style>"
                 b"<path class='st0' d='" + LONG_DATA + b"'/><path d='" + LONG_DATA + b"' class='st0'/>"
                 b"<path class='st0' d='" + LONG_DATA + b"' style='stroke-width:3'/>"), piece=5, rows=2)
    seed("hairlines-a-pixel-wide",
         drawing(b"<g stroke='#000' fill='none' stroke-width='.05'><path d='M2 2h36l-30 18'/>"
                 b"<g transform='scale(6 .5)'><line x1='1' y1='40' x2='5' y2='44'/></g>"
                 b"<circle cx='30' cy='14' r='6' stroke-width='3'/></g>"), piece=3, rows=2, thinnest=1)
    seed("hairlines-a-pixel-wide-turned", drawing(strokes), piece=2, rows=3, turn=2, thinnest=1)
    seed("dashes-more-than-an-outline-may-have",
         drawing(b"<path d='M0 12c10-20 30 20 40 0' fill='none' stroke='#000' stroke-dasharray='.001 .002'/>"),
         piece=4, rows=3)
    seed("a-gradient-in-an-svg-that-cuts-off-what-is-in-it",
         drawing(b"<linearGradient id='g' gradientUnits='userSpaceOnUse' x2='30'><stop/><stop offset='1' stop-color='#ccc'/>"
                 b"</linearGradient><svg x='6.5' y='3.25' width='20' height='10'>"
                 b"<rect x='-9' y='-9' width='99' height='99' fill=\"url( '#g' )\"/></svg>"), piece=3, rows=2)
    # Rotated into the strips' rows, as a page is for a panel that is mounted rotated in its device: each rotation.
    seed("a-drawing-turned-a-quarter-clockwise", DRAWING, piece=3, rows=2, turn=1)
    seed("things-defined-and-used-turned-a-quarter-anticlockwise", DEFINED, piece=4, rows=3, size=1, turn=2)
    seed("an-svg-that-cuts-off-what-is-in-it-turned-a-half",
         drawing(b"<svg x='4.5' y='3.25' width='20' height='10'><circle cx='10' cy='5' r='11' fill='#444'/></svg>"
                 b"<linearGradient id='g' x2='0' y2='1'><stop/><stop offset='1' stop-color='#ccc'/></linearGradient>"
                 b"<rect x='22' y='2' width='15' height='20' fill='url(#g)'/>"), piece=2, rows=1, turn=3)
    seed("brackets-in-style-deeper-than-are-counted",
         drawing(b"<rect width='9' height='9' style='-x:" + b"(" * 256 + b";fill:#fff" + b")" * 256 + b";fill-opacity:0.5'/>"),
         piece=4)
    seed("nothing", b"")


# ---- paragraph: bytes 0 and 1 (the lines, the memory, the measure), then text ----


def paragraph_seeds() -> None:
    text = TEXT.encode()

    def seed(
        name: str,
        width: int,
        written: bytes,
        *,
        first: bool = False,
        at_a_time: int = 0,
        least: bool = False,
        hyphenator: bool = True,
        cost: int = 2,
        face: int = 1,
    ) -> None:
        """`width` selects one of the target's eight line widths; `at_a_time`, one of its four ways of
        passing text; `cost`, one of its four costs for a hyphen; `face`, the measure."""
        choices = width | (0x08 if first else 0) | (at_a_time << 4) | (0x40 if least else 0)
        choices |= 0x80 if hyphenator else 0
        write("paragraph", name, bytes([choices, cost | (face << 2)]) + written)

    seed("a-paragraph", 5, text)
    seed("narrow-lines", 3, text, cost=0)
    seed("no-hyphenator", 4, text, hyphenator=False)
    seed("first-lines-narrower", 4, text, first=True)
    seed("a-byte-at-a-time", 4, text[:300], at_a_time=1)
    seed("seven-bytes-at-a-time-and-little-memory", 3, text, at_a_time=2, least=True)
    seed("every-character-as-wide", 3, text[:300], face=0)
    # Lines that hold a letter or two, and lines that hold none.
    seed("lines-narrower-than-a-word", 2, text[:300])
    seed("lines-narrower-than-a-letter", 1, text[:200], least=True)
    seed("lines-of-no-width-to-speak-of", 0, text[:120], face=0, first=True)
    # A byte with no width, and then, in another style, a character wider
    # than the line: the two share one line, which is too wide because of
    # that one character.
    seed("a-byte-of-no-width-beside-a-character-too-wide", 0, b"\xb3\x06\xc3", face=0, first=True, cost=3)

    # A byte from 1 to 7 switches what follows to that style, and a byte of
    # 0 requests a line end: here in the middle of words as well as between
    # them.
    seed(
        "styles",
        4,
        b"The \x01lamp\x02 was l\x03i\x01t bef\x02ore any\x03one had \x04asked\x01 for it, \x05and \x06the "
        b"\x07harbour\x01 went on with its evening.",
        face=2,
    )
    seed("a-word-in-many-styles", 3, b"".join(bytes([1 + n % 7]) + b"ab" for n in range(60)) + b" and on", face=2)
    # A word joiner or U+FEFF after a dash, where no line may end: after a
    # dash between words, on either side of the dash between two years,
    # between two dashes, in a different style from the dash, and beside a
    # space.
    seed(
        "a-joiner-after-a-dash",
        3,
        "The lamp was lit—⁠before anyone asked, in 1914⁠–⁠1918, and so—﻿—it went "
        "on-﻿and on, the harbour—\x02⁠with\x01 its evening—⁠ and its lamp ⁠lit.".encode(),
        face=0,
    )
    seed(
        "a-joiner-after-a-dash-on-narrow-lines",
        7,
        "lit—⁠before 1914⁠–⁠1918 so—﻿—it on-﻿and".encode(),
        at_a_time=1,
    )
    # Punctuation that no line may begin with, after a dash: a question
    # mark, the quotation mark that closes interrupted speech, a bracket
    # that closes after a hyphen, the mark in a different style from the
    # dash, and an address, where a line may still end before a question
    # mark.
    seed(
        "closing-punctuation-after-a-dash",
        3,
        "“But what if—?” asked the keeper. “I was only going to—” and the lamp (half-) went—, "
        "and so—! it went, the harbour—\x02”\x01 lit, at http://example.com/lamp—?on=1 and on.".encode(),
        face=0,
    )
    seed(
        "closing-punctuation-after-a-dash-on-narrow-lines",
        7,
        "if—? to—” (half-) went—, so—! lit—\x02”\x01".encode(),
        at_a_time=1,
    )
    # A line end requested among a joiner's bytes, after a dash at the end
    # of a line of twenty characters: the word ends there, so there is no
    # joiner, and the line ends after the dash.
    seed(
        "a-line-end-asked-for-inside-a-joiner",
        3,
        "aaaaaaaaaa bbbbbbbb—".encode() + b"\xe2\x81\x00\xa0cccc dddd, and on\xe2\x80\x93\xef\x00\xbb\xbf it goes",
        face=0,
    )
    # Characters whose bytes are split across two styles, a soft hyphen
    # among them: each takes the style of its first byte. The second seed
    # has a word in which the second byte of a soft hyphen would be in a
    # ninth style.
    seed(
        "characters-in-two-styles",
        3,
        b"a caf\xc3\x03\xa9 r\x01\xc3\x04\xa9sum\xc3\x02\xa9, the lamp\xc2\x05\xadlighter\xe2\x06\x80\x8b "
        b"na\xc3\x07\xafve",
        face=2,
    )
    seed(
        "a-soft-hyphen-in-a-words-eighth-style-and-a-ninth",
        4,
        b"a\x01b\x02a\x03b\x04a\x05b\x06a\x07\xc2\x01\xad\x03ab\x04ab and on",
        face=2,
    )
    seed("line-ends", 4, b"The lamp was lit\nbefore anyone  \n  had asked\n\nfor it,\x00and the har\x00bour went\n", cost=1)

    # Places where a line may end that the text marks itself: hyphens and
    # dashes (and hyphens and dashes that are not such places), soft
    # hyphens, zero width spaces.
    seed(
        "hyphens-and-dashes",
        3,
        "a well-known lamp—lit by ten-twelve– not -ish nor 10-12, a--b, non‑breaking, self-\n".encode(),
    )
    seed(
        "soft-hyphens-and-zero-width-spaces",
        3,
        "the lamp­lighter of the har­bour​side, ­ and ​ un­happy­ one​­two".encode(),
    )
    seed("words-the-hyphenator-breaks", 3, b"hyphenation unhappy lamp cabbage abba Unhappy HYPHENATION abab " * 3)
    # Web and e-mail addresses, which show no hyphen and may end a line
    # where the Chicago Manual of Style allows, with punctuation around
    # them; words that are nearly addresses; and an address longer than the
    # longest word that the setter accepts whole.
    addresses = (
        "Write to keeper@harbour.test, or mailto:the_keeper@harbour.test, or see "
        "http://www.harbour-lights.test/lamps/lighter.html?lamp=lit&quay=dark#evening "
        "(and HTTPS://Lamp.Test/evening//late/~keeper/). The quay is at “www.quay.test”; harbour.test/lamplighter "
        "is not far, nor e.g. this, and/or that, 1.5/2 of it, U.S.lamps, or the lamplighter’s www."
    ).encode()
    seed("addresses", 4, addresses)
    seed("addresses-on-narrow-lines", 3, addresses, at_a_time=2)
    seed("an-address-too-long-for-a-word", 4, b"see http://lamp.test/" + b"harbour/" * 50 + b"evening and on")

    # Runs of bytes with no space in them: one longer than the setter accepts
    # as a word, one of multibyte characters, and one with combining marks
    # over letters.
    seed("a-word-too-long", 4, b"see " + b"harbour" * 100 + b" and on")
    seed("a-long-word-of-wide-characters", 3, "é\U00010428中".encode() * 90, at_a_time=3)
    seed("marks-over-letters", 2, "éàố ".encode() * 20)
    seed(
        "not-utf-8",
        3,
        b"lamp\xc0\xaflight ev\x80ening harb\xed\xa0\x80our \xff\xfe \xc2 \xe2\x80 half\xe2\x80\xc2\xad a\xcc b\xcd\xff",
    )

    # Spaces: in runs, of several kinds, and at either end.
    seed("spaces", 3, b"   The  lamp\t was \r\n lit   before \t\t anyone" + b" " * 300 + b"had asked.   ")
    # A run of spaces longer than the bytes that one call may examine.
    seed("a-long-run-of-spaces", 4, b"lamp" + b" " * 2500 + b"lit" + b"\t" * 900)
    seed("nothing-has-any-width", 3, text, face=3, least=True)
    seed("no-words", 4, b"  \t \n \x00 \xc2\xad \xe2\x80\x8b ")
    write("paragraph", "nothing", b"")


# ---- face_measure: byte 0 (the style, the fallback face), then text with a byte of 0 at each cut ----


def face_measure_seeds() -> None:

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


# ---- line_placer: byte 0 (a hyphen, the fallback face, the spread), then a line's text ----
# In the text a byte of 1, 2 or 3 is a change of style, a byte of 4, 5 or 6 letter spacing for that style, and a byte of
# 0 a cut between pieces.


# ---- list_marker: the marker, the item's number, a shape, its box, and how much room it is given ----


def list_marker_seeds() -> None:

    def seed(name: str, marker: int, number: int, shape: int = 0, width: int = 0, height: int = 0,
             more: int = 0) -> None:
        write("list_marker", name, bytes([marker]) + struct.pack("<I", number) +
              bytes([shape, width, height]) + struct.pack("<b", more))

    seed("a-disc", 1, 1, 0, 9, 9)
    seed("a-circle", 2, 3, 1, 10, 10)
    seed("a-square", 3, 7, 2, 7, 7)
    seed("figures", 4, 1250, 0, 6, 6)
    seed("the-largest-number", 4, 0xFFFFFFFF)
    seed("a-leading-zero", 5, 7, 1, 3, 3)
    seed("letters-past-z", 6, 703, 1, 1, 1)
    seed("letters-of-the-largest-number", 7, 0xFFFFFFFF)
    seed("no-letter-for-nothing", 6, 0)
    seed("the-longest-roman-numerals", 8, 3888, 1, 255, 255)
    seed("past-roman-numerals", 9, 4000, 0, 255, 1)
    seed("no-roman-numeral-for-nothing", 9, 0, 1, 4, 9)
    seed("none", 0, 5, 0, 0, 5)
    seed("no-such-marker", 200, 5, 2, 5, 0)
    seed("a-byte-short-of-room", 1, 1, 0, 9, 9, -1)
    seed("room-to-spare", 2, 1, 1, 9, 9, 100)
    write("list_marker", "nothing", b"")


def line_placer_seeds() -> None:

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
    seed("from-the-fallback", "αγ α\0γ f\x02α\x01γ".encode())
    seed("without-the-fallback", "αγ a".encode(), fallback=False)
    seed("not-drawn", "q\u00adu f\u200bi k\u2060z of\u00ad".encode(), hyphen=True)
    seed("only-what-is-not-drawn", "\u00ad\u200b \u2060".encode(), hyphen=True, spread=3)
    seed("not-utf-8", b"f\xff i\xc3 \xa9 \xe2\x80 of\xf0 fice\xed\xa0\x80", hyphen=True)
    seed("a-long-stretch", b"b" * 251 + b"quiz" + b"k" * 300, hyphen=True)
    seed("a-long-stretch-that-ends-inside-a-character", b"b" * 251 + "éééé".encode() + b"q" * 260 + "é".encode())
    seed("a-long-stretch-of-two-styles", b"k" * 200 + b"\x02" + b"z" * 300 + b"\x01k")
    seed("a-cut-after-every-byte", b"\0".join(bytes([byte]) for byte in b"quo office kz fi of f i"), spread=6)
    seed("only-cuts-and-styles", b"\0\x02\0\x01\x03\0")
    write("line_placer", "nothing", b"")


# ---- face_setting: six bytes of choices (the reader's, the image, the page), then requests ----


def face_setting_seeds() -> None:

    def head(*, sans: bool = False, body: int = 1, image: int = 0, at_a_time: bool = False, size: int = 20,
             width: int = 400, height: int = 75, room: int = 255, beside: int = 0) -> bytes:
        """`body` is 0 for an unknown body class, 1 for serif and 2 for sans; `height` is an eighth of the
        page's height, `room` is in units of 256 bytes, and `beside` selects the room beside the page's text: 0
        for as much as any marker needs, 1 for none, 2 for 8 pixels and 3 for 24."""
        choices = (1 if sans else 0) | (body << 1) | (image << 3) | (0x20 if at_a_time else 0) | (beside << 6)
        return bytes([choices, size]) + struct.pack("<H", width) + bytes([height, room])

    def length(em: int = 0, px: int = 0, percent: int = 0) -> bytes:
        """Each amount is a signed byte, and stands for 257 times its value."""
        return struct.pack("<bbb", em, px, percent)

    def block(size: int = 1000, *, multiple: int | None = None, line: bytes | None = None, indent: bytes = b"",
              left: bytes = b"", right: bytes = b"", before: bytes = b"", after: bytes = b"",
              heading: bool = False, marker: int | None = None, number: int = 1, from_right: bool = False,
              outer: tuple = ()) -> bytes:
        """`marker` is the marker as a record stores it, or None for no marker. `outer` holds the markers of the
        items around the block's own, nearest first, each as its marker, its number and its length."""
        form = ((1 if multiple is not None or line is not None else 0) | (2 if multiple is not None else 0)
                | (4 if heading else 0) | ((marker + 1) << 3 if marker is not None else 0)
                | (0x80 if from_right else 0))
        written = bytes([0]) + struct.pack("<H", size) + bytes([form])
        written += struct.pack("<H", multiple) if multiple is not None else b""
        for one in (line or b"", indent, left, right, before, after):
            written += one or length()
        if marker is not None:
            written += struct.pack("<I", number) + bytes([len(outer)])
            for kind, outer_number, offset in outer:
                written += bytes([kind]) + struct.pack("<H", outer_number) + offset
        return written

    def run(bits: int = 0, family: int = 0, size: int = 1000, spacing: int = 0) -> bytes:
        """`spacing`, from -16 to 15, stands for eight times its cube, in thousandths of the reader's size."""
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
    # More faces in a block than the measure has numbers for; and the block
    # after it, which has all the numbers available again.
    many = b"".join(run(bits, family, size) for size in (1000, 1200, 1500) for family in (0, 2, 3)
                    for bits in (0, 1, 2, 3))
    write("face_setting", "more-faces-than-numbers", head() + block() + many + many + block(1200) + many)
    write("face_setting", "more-faces-than-numbers-before-any-block", head(sans=True) + many + many)
    # Text raised, lowered, and both, in two sizes, in a block, in a larger one and in one whose step is not a
    # whole number of thirds or fifths; and at the smallest step, where raised text uses the face of the text
    # around it.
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
    # List items with every kind of marker, and some with none, one with a
    # margin for the marker to stand in, one with no margin, and one read
    # from right to left.
    write("face_setting", "markers",
          head(size=30) + b"".join(block(left=length(0, 40), marker=marker, number=number) + run(0)
                                   for marker, number in ((1, 1), (2, 2), (3, 3), (4, 12), (5, 7), (6, 28), (7, 0),
                                                          (8, 1994), (9, 4000), (0, 5), (14, 5)))
          + block(marker=4, number=0xFFFFFFFF) + block(left=length(0, 40), marker=8, number=3888, from_right=True))
    # Items whose markers would extend further beyond the page's text than the room beside it allows: with no
    # margin, with some margin, with a hanging indent, read from right to left, and too narrow to move in as far
    # as the marker would require.
    for beside, name in ((1, "none"), (2, "8-pixels"), (3, "24-pixels")):
        write("face_setting", f"markers-with-room-beside-the-page-for-{name}",
              head(size=30, beside=beside)
              + b"".join(block(left=left, indent=indent, marker=marker, number=number) + run(0)
                         for left, indent, marker, number in ((b"", b"", 4, 12), (length(0, 3), b"", 8, 3888),
                                                              (length(0, 40), length(0, -40), 4, 7),
                                                              (b"", b"", 1, 1), (b"", b"", 2, 1)))
              + block(marker=8, number=1994, from_right=True) + run(0)
              + block(right=length(0, 0, 95), marker=8, number=3888) + run(0))
    # The first blocks of nested items, with the markers of the items around them: an outer item whose start side
    # is further out than the marker inside it, and one whose start side is not; three outer items; outer markers
    # that are none or unknown; lengths in em and percent, and one that is negative; and the same read from right
    # to left. With as much room beside the page as any marker needs, and with 8 pixels.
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
    # A Q, whose tail reaches below the baseline: beside lines far apart, lines
    # close together and lines a pixel apart, and after a quotation mark.
    write("face_setting", "capitals-with-tails",
          head(size=30) + block() + capital(b"Q") + capital(b"Q", 5000) + capital(quote + b"Q") + capital(b"TQ")
          + block(multiple=3000) + capital(b"Q") + block(multiple=800) + capital(b"Q") + capital(b"Q", 5000)
          + block(line=length(0, 1)) + capital(b"Q") + block(1500, multiple=1000) + capital(b"Q", 3000, 2))
    write("face_setting", "capitals-not-dropped",
          head() + block() + capital(b"A") + capital(b"TA") + capital(b"") + capital(quote[:2])
          + capital(b"\xff") + block(left=length(0, 0, 40), right=length(0, 0, 40)) + capital(b"W", 5000)
          + block(line=length(6)) + capital(b"W", 5000))
    write("face_setting", "capitals-in-the-sans-and-read-a-face-at-a-time",
          head(sans=True, at_a_time=True, room=40) + block() + capital(b"T") + capital(b"W", 9000, 2)
          + bytes([7]) + capital(b"T") + capital(quote + b"T", 3000, 0, 1))
    write("face_setting", "capitals-in-images-with-no-outlines",
          head(image=2, size=40) + block() + capital(b"T") + capital(b"W", 5000))

    # A picture that may be a drop cap, which the target asks of every picture: its declared width and height, its
    # own size, and whether the chapter records that size. Pictures that stand beside three lines and two, by their
    # own size and by a declared one; pictures too small, too wide and of no size; a block too narrow for the lines
    # beside one; and a block of larger text.
    def initial(wide: int, high: int, of: int = 3, width: bytes = b"", height: bytes = b"") -> bytes:
        return bytes([2]) + (width or length()) + (height or length()) + struct.pack("<HH", wide, high) + bytes([of])

    initials = (initial(71, 75) + initial(40, 40) + initial(71, 75, height=length(0, 1))
                + initial(71, 75, width=length(0, 1)) + initial(20, 28) + initial(161, 75) + initial(40, 40, 1)
                + initial(40, 40, 2) + initial(0, 40) + block(left=length(0, 0, 40), right=length(0, 0, 40))
                + initial(71, 75) + block(1500, multiple=2000) + initial(100, 300))
    write("face_setting", "pictures-dropped", head(size=30) + block() + initials)
    write("face_setting", "pictures-dropped-in-an-image-with-no-outlines", head(image=2, size=40) + block() + initials)
    def told(tables: tuple[bytes, bytes], fallback: bytes, book: bytes, chapter: list[bytes]) -> bytes:
        """A request that reports a chapter's languages: the tags of the two hyphenators' tables, the reader's
        default language, the book's language, and the chapter's languages."""
        tags = [*tables, fallback, book] + chapter
        return bytes([0x13, len(chapter)]) + b"".join(bytes([len(tag)]) + tag for tag in tags)

    def run_in(language: int, bits: int = 0) -> bytes:
        """A run in the chapter's language with this number, 0 for the book's own."""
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


# ---- png: bytes 0 and 1 (how the file is supplied and how its data is split), then a PNG file ----

PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"


def png_chunk(name: bytes, body: bytes) -> bytes:
    return struct.pack(">I", len(body)) + name + body + struct.pack(">I", zlib.crc32(name + body))


def png_rows(width: int, height: int, colour: int, depth: int, filters: list[int], seed: int) -> bytes:
    """Rows of random samples, each preceded by a filter byte. The samples
    are not filtered: with the data given uncompressed, that makes no
    difference to the work the PNG reader does."""
    rng = random.Random(seed)
    samples = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[colour]
    stride = (width * samples * depth + 7) // 8
    return b"".join(bytes([filters[y % len(filters)]]) + rng.randbytes(stride) for y in range(height))


def png_seeds() -> None:

    def seed(name: str, file: bytes, *, piece: int = 6, room: int = 0, as_is: bool = False, plain: bool = True,
             data_piece: int = 7, empty: int = 0, level: int = 3) -> None:
        first = piece | (room << 3) | (int(as_is) << 5) | (int(plain) << 6)
        second = data_piece | (empty << 3) | (level << 5)
        write("png", name, bytes([first, second]) + file)

    def header(width: int, height: int, depth: int, colour: int, interlace: int = 0) -> bytes:
        return png_chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, depth, colour, 0, 0, interlace))

    end = png_chunk(b"IEND", b"")
    every_filter = [0, 1, 2, 3, 4]
    kinds = [(0, 1), (0, 2), (0, 4), (0, 8), (0, 16), (2, 8), (2, 16), (3, 1), (3, 2), (3, 4), (3, 8), (4, 8), (4, 16),
             (6, 8), (6, 16)]
    for number, (colour, depth) in enumerate(kinds):
        extra = b""
        if colour == 3:
            entries = 1 << depth
            extra = png_chunk(b"PLTE", bytes((i * 37) & 255 for i in range(3 * entries)))
            # Alphas for the first half of the entries, from none to nearly solid.
            extra += png_chunk(b"tRNS", bytes(i * 255 // entries for i in range(max(1, entries // 2))))
        elif colour == 0:
            extra = png_chunk(b"tRNS", struct.pack(">H", 1))
        elif colour == 2:
            extra = png_chunk(b"tRNS", struct.pack(">3H", 1, 2, 3))
        data = png_chunk(b"IDAT", png_rows(13, 7, colour, depth, every_filter, number))
        seed(f"kind-{colour}-depth-{depth}", PNG_SIGNATURE + header(13, 7, depth, colour) + extra + data + end)

    # A file as an encoder writes it, used as it is: compressed, with chunks
    # to skip before the data and after.
    rows = png_rows(40, 30, 2, 8, [1, 4, 2], 100)
    stream = deflate(rows, window=15)
    sound = (PNG_SIGNATURE + header(40, 30, 8, 2) + png_chunk(b"gAMA", struct.pack(">I", 45455)) +
             png_chunk(b"tEXt", b"Comment\x00the harbour") + png_chunk(b"IDAT", stream[:200]) +
             png_chunk(b"IDAT", stream[200:]) + png_chunk(b"tIME", bytes(7)) + end)
    seed("a-file-as-it-is", sound, as_is=True, plain=False)
    seed("a-file-as-it-is-a-byte-at-a-time", sound, piece=0, as_is=True, plain=False)
    seed("a-file-as-it-is-cut-short", sound[: len(sound) // 2], as_is=True, plain=False)
    seed("a-file-with-a-wrong-checksum", sound[:60] + bytes([sound[60] ^ 1]) + sound[61:], as_is=True, plain=False)
    # A data chunk after the first whose length is more than a chunk may hold.
    cut = sound.index(b"IDAT", sound.index(b"IDAT") + 4) - 4
    seed("a-later-chunk-of-data-too-long", sound[:cut] + b"\x80\x00\x00\x00IDAT" + sound[cut + 8:], as_is=True,
         plain=False)

    # The data in chunks of one byte, with empty chunks between them: as many
    # as the PNG reader skips, and one more.
    long_rows = png_rows(300, 4, 2, 8, [0], 101)
    seed("data-a-byte-to-a-chunk", PNG_SIGNATURE + header(300, 4, 8, 2) + png_chunk(b"IDAT", long_rows) + end,
         data_piece=0, empty=2, level=0)
    seed("too-many-empty-chunks", PNG_SIGNATURE + header(300, 4, 8, 2) + png_chunk(b"IDAT", long_rows) + end,
         data_piece=2, empty=3)
    # Room: a byte less than the picture needs, and 64 bytes.
    seed("a-byte-less-room", PNG_SIGNATURE + header(20, 3, 8, 6) + png_chunk(b"IDAT", png_rows(20, 3, 6, 8, [4], 102)),
         room=1)
    seed("little-room", PNG_SIGNATURE + header(5, 3, 1, 0) + png_chunk(b"IDAT", png_rows(5, 3, 0, 1, [1], 103)), room=2)
    # What the PNG reader rejects.
    seed("interlaced", PNG_SIGNATURE + header(8, 8, 8, 0, 1) + png_chunk(b"IDAT", png_rows(8, 8, 0, 8, [0], 104)) + end)
    seed("a-filter-there-is-not", PNG_SIGNATURE + header(8, 4, 8, 0) + png_chunk(b"IDAT", png_rows(8, 4, 0, 8, [0, 5], 105)))
    seed("a-palette-picture-without-a-palette",
         PNG_SIGNATURE + header(8, 4, 8, 3) + png_chunk(b"IDAT", png_rows(8, 4, 3, 8, [0], 106)))
    seed("a-chunk-it-must-know-and-does-not",
         PNG_SIGNATURE + header(8, 4, 8, 0) + png_chunk(b"ABCD", b"x") + png_chunk(b"IDAT", png_rows(8, 4, 0, 8, [0], 107)))
    seed("a-palette-of-the-wrong-length",
         PNG_SIGNATURE + header(8, 4, 8, 3) + png_chunk(b"PLTE", bytes(5)) + png_chunk(b"IDAT", png_rows(8, 4, 3, 8, [0], 108)))
    seed("two-headers", PNG_SIGNATURE + header(8, 4, 8, 0) + header(8, 4, 8, 0))
    seed("a-header-of-a-kind-there-is-not", PNG_SIGNATURE + header(8, 4, 3, 2))
    seed("a-wide-picture", PNG_SIGNATURE + header(0x7FFFFFFF, 1, 1, 0) + png_chunk(b"IDAT", b"\x00" * 64))
    seed("not-a-png", b"GIF89a" + bytes(20), as_is=True, plain=False)
    seed("nothing", b"")


# ---- gif: byte 0 (how many bytes the source returns per call, the room for rows, whether the target uses the
# file as it is), byte 1 (when the target compresses the data: how long its blocks are, and where its clear codes
# and end code go), then a GIF file ----


def gif_lzw(indices: bytes, size: int) -> bytes:
    """GIF's LZW in its simplest form: a clear code first, the table cleared when full, and the end code last."""
    clear, end = 1 << size, (1 << size) + 1
    width, next_code, table = size + 1, clear + 2, {}
    bits, count, out = 0, 0, bytearray()

    def put(code: int) -> None:
        nonlocal bits, count
        bits |= code << count
        count += width
        while count >= 8:
            out.append(bits & 0xFF)
            bits >>= 8
            count -= 8

    put(clear)
    current = indices[0]
    for pixel in indices[1:]:
        if (current, pixel) in table:
            current = table[(current, pixel)]
            continue
        put(current)
        if next_code < 4096:
            table[(current, pixel)] = next_code
            next_code += 1
            if next_code > (1 << width) and width < 12:
                width += 1
        else:
            put(clear)
            table, next_code, width = {}, clear + 2, size + 1
        current = pixel
    put(current)
    put(end)
    if count:
        out.append(bits & 0xFF)
    return bytes(out)


def gif_blocks(data: bytes, most: int = 255) -> bytes:
    return b"".join(bytes([len(data[at:at + most])]) + data[at:at + most] for at in range(0, len(data), most)) + b"\0"


def gif_table(entries: int, seed: int) -> bytes:
    return random.Random(seed).randbytes(3 * entries)


def gif_screen(width: int, height: int, entries: int = 0, seed: int = 0, version: bytes = b"89a") -> bytes:
    packed = 0 if entries == 0 else 0xF0 | (entries.bit_length() - 2)
    return b"GIF" + version + struct.pack("<HHBBB", width, height, packed, 0, 0) + (gif_table(entries, seed) if
                                                                                    entries else b"")


def gif_image(left: int, top: int, width: int, height: int, *, entries: int = 0, interlaced: bool = False,
              seed: int = 0) -> bytes:
    packed = (0x40 if interlaced else 0) | (0 if entries == 0 else 0x80 | (entries.bit_length() - 2))
    return b"\x2c" + struct.pack("<HHHHB", left, top, width, height, packed) + (gif_table(entries, seed) if entries
                                                                                   else b"")


def gif_control(transparent: bool, index: int) -> bytes:
    return b"\x21\xf9\x04" + bytes([1 if transparent else 0, 0, 0, index, 0])


def gif_indices(count: int, colours: int, seed: int) -> bytes:
    """Indices in runs, as a picture's are."""
    rng = random.Random(seed)
    out, index = bytearray(), 0
    for _ in range(count):
        if rng.randrange(4) == 0:
            index = rng.randrange(colours)
        out.append(index)
    return bytes(out)


def gif_seeds() -> None:

    def seed(name: str, file: bytes, *, piece: int = 6, room: int = 0, as_is: bool = False, blocks: int = 7,
             full: bool = False, clears: int = 0, no_end: bool = False, no_first: bool = False) -> None:
        first = piece | (room << 3) | (int(as_is) << 5)
        second = blocks | (int(full) << 3) | (clears << 4) | (int(no_end) << 6) | (int(no_first) << 7)
        write("gif", name, bytes([first, second]) + file)

    # Every code size, with the indices uncompressed for the target to compress.
    for size in range(2, 9):
        entries = 1 << size
        indices = gif_indices(19 * 11, entries, size)
        seed(f"code-size-{size}", gif_screen(19, 11, entries, size) + gif_image(0, 0, 19, 11) + bytes([size]) +
             gif_blocks(indices) + b"\x3b")
    plain = gif_indices(30 * 20, 16, 50)
    image = gif_image(0, 0, 30, 20) + b"\x04" + gif_blocks(plain)
    seed("transparent", gif_screen(30, 20, 16, 51) + gif_control(True, 3) + image + b"\x3b")
    seed("extensions", gif_screen(30, 20, 16, 52) + b"\x21\xfe\x05hello\x00" +
         b"\x21\xff\x0bNETSCAPE2.0\x03\x01\x00\x00\x00" + gif_control(True, 5) + image + b"\x3b")
    seed("text-takes-the-control", gif_screen(30, 20, 16, 53) + gif_control(True, 3) +
         b"\x21\x01\x0c" + bytes(12) + b"\x02hi\x00" + image + b"\x3b")
    seed("its-own-table", gif_screen(30, 20, 4, 54) + gif_image(0, 0, 30, 20, entries=8, seed=55) + b"\x04" +
         gif_blocks(plain) + b"\x3b")
    seed("no-table", gif_screen(30, 20) + image + b"\x3b")
    seed("smaller-than-the-screen", gif_screen(50, 40, 16, 56) + gif_image(7, 9, 30, 20) + b"\x04" +
         gif_blocks(plain) + b"\x3b")
    seed("past-the-screen", gif_screen(25, 15, 16, 57) + gif_image(10, 5, 30, 20) + b"\x04" + gif_blocks(plain) +
         b"\x3b")
    seed("of-no-size", gif_screen(25, 15, 16, 58) + gif_image(10, 5, 0, 20) + b"\x04" + gif_blocks(b"") + b"\x3b")
    # The table filled: cleared, or kept in use while full; and frequent clear codes.
    many = random.Random(59).randbytes(64 * 64)
    filled = gif_screen(64, 64, 256, 60) + gif_image(0, 0, 64, 64) + b"\x08" + gif_blocks(many) + b"\x3b"
    seed("the-table-filled", filled, blocks=7)
    seed("the-table-going-on-full", filled, full=True, blocks=6)
    seed("clear-after-every-code", gif_screen(30, 20, 16, 61) + image + b"\x3b", clears=1, blocks=0)
    seed("no-end-code-no-first-clear", gif_screen(30, 20, 16, 62) + image + b"\x3b", no_end=True, no_first=True)
    # Files as an encoder writes them, used as they are.
    sound = gif_screen(40, 30, 32, 63) + gif_control(True, 1) + gif_image(0, 0, 40, 30) + b"\x05" + \
        gif_blocks(gif_lzw(gif_indices(1200, 32, 64), 5)) + b"\x3b"
    seed("a-file-as-it-is", sound, as_is=True)
    seed("a-file-as-it-is-a-byte-at-a-time", sound, piece=0, as_is=True)
    seed("a-file-as-it-is-cut-short", sound[: len(sound) // 2], as_is=True)
    seed("a-file-of-version-87a", gif_screen(40, 30, 32, 63, b"87a") + sound[13 + 96:], as_is=True)
    seed("a-byte-less-room", sound, room=1, as_is=True)
    seed("little-room", sound, room=2, as_is=True)
    # What the GIF reader rejects.
    seed("interlaced", gif_screen(8, 8, 4, 65) + gif_image(0, 0, 8, 8, interlaced=True) + b"\x02" +
         gif_blocks(gif_indices(64, 4, 66)) + b"\x3b")
    seed("no-image", gif_screen(8, 8, 4, 67) + b"\x21\xfe\x01a\x00\x3b", as_is=True)
    seed("a-block-there-is-not", gif_screen(8, 8, 4, 68) + b"\x2d", as_is=True)
    seed("a-code-size-there-is-not", gif_screen(8, 8, 4, 69) + gif_image(0, 0, 8, 8) + b"\x0c\x01\x00\x00",
         as_is=True)
    seed("a-screen-of-no-size", gif_screen(0, 8, 4, 70) + b"\x3b", as_is=True)
    seed("codes-that-cannot-come", gif_screen(8, 8, 4, 71) + gif_image(0, 0, 8, 8) + b"\x02\x02\x9c\xff\x00",
         as_is=True)
    seed("a-wide-screen", gif_screen(65535, 65535) + gif_image(0, 0, 1, 1) + b"\x02" + gif_blocks(b"\x00"))
    # Three of the image's rows lie on the screen, and the GIF reader decodes all 2,000 pixels of each.
    seed("an-image-far-wider-than-its-screen", gif_screen(3, 5, 4, 72) + gif_image(1, 2, 2000, 9) + b"\x02" +
         gif_blocks(gif_indices(2000 * 3, 4, 73)) + b"\x3b")
    seed("not-a-gif", b"\x89PNG\r\n\x1a\n" + bytes(20), as_is=True)
    seed("nothing", b"", as_is=True)


# ---- jpeg: byte 0 (how many bytes the source returns per call), byte 1 (the reduction requested, whether the
# target reads only the header, whether the room for rows is a byte short), then a JPEG file ----


def picture_size_seeds() -> None:
    """Pictures of each kind whose size the target reads: the PNG and JPEG seeds' own files (written just before
    this), GIFs of both versions, and SVGs that state their size in every way; each read as its own kind, as
    another kind, and in pieces."""
    kinds = {"other": 0, "jpeg": 1, "png": 2, "gif": 3, "svg": 4}

    def seed(name: str, file: bytes, kind: str, piece: int = 0) -> None:
        write("picture_size", name, bytes([kinds[kind] | (piece << 3)]) + file)

    for target, kind in (("png", "png"), ("jpeg", "jpeg")):
        for name, data in made_for(target)[:6]:
            seed(f"{target}-{name}", data[2:], kind, piece=(5 + len(name)) % 8)
    png = made_for("png")[0][1][2:]
    seed("png-read-as-jpeg", png, "jpeg")
    seed("png-read-as-nothing", png, "other")
    seed("png-cut-in-its-header", png[:20], "png", piece=0)
    for version in (b"GIF87a", b"GIF89a"):
        seed(f"gif-{version[3:5].decode()}a", version + struct.pack("<HH", 300, 2) + b"\x80\x00\x00", "gif", piece=0)
    seed("gif-of-no-width", b"GIF89a" + struct.pack("<HH", 0, 2) + b"\x80\x00\x00", "gif")
    seed("gif-of-another-version", b"GIF88a" + struct.pack("<HH", 4, 2), "gif")
    seed("gif-cut-short", b"GIF89a\x03", "gif")
    drawings = {
        "svg-width-and-height": "<?xml version='1.0'?><svg xmlns='http://www.w3.org/2000/svg' width='600' height='800'>"
                                "<rect width='10' height='10'/></svg>",
        "svg-view-box": "<svg viewBox='0 0 120 90'/>",
        "svg-width-and-box": "<svg width='240' viewBox='0 0 120 90'/>",
        "svg-nothing-said": "<svg/>",
        "svg-percentages": "<svg width='100%' height='50%' viewBox='0 0 7 3'/>",
        "svg-units": "<svg width='3in' height='2cm'/>",
        "svg-fractions": "<svg width='10.4' height='0.2'/>",
        "svg-of-nothing": "<svg width='0' height='5'/>",
        "svg-cut-in-its-tag": "<svg width='5",
        "svg-long-before-its-tag": "<!-- " + "a comment " * 200 + "--><svg width='5' height='6'/>",
    }
    for number, (name, text) in enumerate(drawings.items()):
        seed(name, text.encode(), "svg", piece=number % 8)
    write("picture_size", "nothing", b"")


def jpeg_seeds() -> None:
    """Pictures made by the encoder in tests/e2e/jpeg_tool.py, which the end-to-end test also uses to make its
    pictures: small ones of every kind that the JPEG reader reads, ones of the kinds it does not read, and
    corrupted ones."""
    sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "e2e"))
    sys.dont_write_bytecode = True  # Otherwise Python writes a compiled copy of jpeg_tool beside it.
    import jpeg_tool  # noqa: E402  (found through the path set just above)

    reductions = {1: 0, 2: 1, 4: 2, 8: 3}

    def seed(name: str, file: bytes, *, piece: int = 0, reduction: int = 1, header: bool = False,
             short: bool = False) -> None:
        choices = reductions[reduction] | (int(header) << 2) | (int(short) << 3)
        write("jpeg", name, bytes([piece, choices]) + file)

    def plane(width: int, height: int, number: int) -> list[bytes]:
        """A gradient with a dark bar across it: some blocks of one gray, some not."""
        rows = []
        for y in range(height):
            row = bytearray((x * 7 + y * 3 + number * 40) & 255 for x in range(width))
            if height // 3 <= y < height // 2:
                row[width // 4:width // 2] = bytes(width // 2 - width // 4)
            rows.append(bytes(row))
        return rows

    def picture(width: int, height: int, marker: int, sampling: tuple[int, int] | None, *, restart: int = 0,
                made: bool = False, wide: bool = False, low: int = 0, together: bool = True, colour_first: bool = False,
                fill: int = 0, quality: int = 75, end: bool = True) -> bytes:
        """A picture: gray if `sampling` is None, and otherwise YCbCr with Y sampled at that rate; in one scan
        with every component (`together`) or one scan for each, the color's first if `colour_first`."""
        rng = random.Random(width * 1000 + height)
        scale = 5000 // quality if quality < 50 else 200 - 2 * quality
        most = 2000 if wide else 255
        steps = {which: tuple(min(most, max(1, (base * scale + 50) // 100)) for base in jpeg_tool.STANDARD_STEPS[which])
                 for which in (0, 1)}
        if sampling is None:
            components = [(1, 1, 1, 0)]
            planes = [plane(width, height, 0)]
        else:
            across, down = sampling
            components = [(1, across, down, 0), (2, 1, 1, 1), (3, 1, 1, 1)]
            planes = [plane(width, height, 0)] + [plane((width + across - 1) // across, (height + down - 1) // down,
                                                        number) for number in (1, 2)]
        every = list(range(len(components)))
        if marker == 0xC2:
            scans = [(every, 0, 0, 0, low)] if together else [([index], 0, 0, 0, low) for index in every]
            if colour_first and not together:
                scans = [scans[1], scans[0]] + scans[2:]
            scans += [([0], 1, 5, 0, 0)] + [([index], 1, 63, 0, 0) for index in every[1:]] + [([0], 6, 63, 0, 0)]
            if low:
                scans.append((every, 0, 0, 1, 0))
        elif together:
            scans = [(every, 0, 63, 0, 0)]
        else:
            order = every[1:] + every[:1] if colour_first else every
            scans = [([index], 0, 63, 0, 0) for index in order]
        plan = jpeg_tool.Plan(width, height, marker, components, planes, {k: steps[k] for k in range(len(components[:2]))},
                              wide_steps=wide, made_tables=made, restart=restart, scans=scans,
                              fill_before_restarts=fill, end=end)
        return jpeg_tool.encode(plan, rng, extras=False)

    def segment(marker: int, body: bytes) -> bytes:
        return bytes((0xFF, marker)) + struct.pack(">H", len(body) + 2) + body

    def ahead(file: bytes, more: bytes) -> bytes:
        """`file` with `more` inserted just after the start of the picture."""
        return file[:2] + more + file[2:]

    # Every kind that the JPEG reader reads, a few blocks of each.
    seed("gray", picture(24, 17, 0xC0, None))
    for across, down in ((1, 1), (2, 1), (2, 2), (1, 2), (4, 1)):
        seed(f"ycbcr-{across}x{down}", picture(35, 18, 0xC0, (across, down)), reduction=2)
    seed("extended-with-wide-steps", picture(20, 20, 0xC1, (2, 2), wide=True, quality=10), reduction=4)
    seed("tables-made-for-it", picture(30, 12, 0xC0, (2, 1), made=True))
    seed("a-scan-for-each-the-colour-first", picture(33, 16, 0xC0, (2, 2), together=False, colour_first=True))
    seed("restarts", picture(40, 24, 0xC0, (2, 2), restart=2), piece=7)
    seed("restarts-with-fill-bytes", picture(40, 8, 0xC0, None, restart=1, fill=16), reduction=8)
    seed("progressive", picture(40, 24, 0xC2, (2, 2)), reduction=8)
    seed("progressive-averages-a-bit-short", picture(40, 24, 0xC2, (2, 1), low=1, made=True), reduction=1)
    seed("progressive-the-colour-first", picture(32, 16, 0xC2, (1, 1), together=False, colour_first=True),
         reduction=8)
    seed("progressive-a-byte-at-a-time", picture(16, 16, 0xC2, None, restart=3), piece=1)
    seed("no-end", picture(17, 9, 0xC0, None, end=False), reduction=8)
    sound = picture(48, 32, 0xC0, (2, 2))
    seed("header-only", sound, header=True)
    seed("a-byte-short-of-room", sound, short=True)
    # What lies around the segments: segments to skip, bytes that are not
    # markers, and fill bytes.
    seed("segments-to-pass-over", ahead(sound, segment(0xE0, b"JFIF\x00\x01\x01\x00\x00\x01\x00\x01\x00\x00") +
                                        segment(0xFE, b"the harbour") + segment(0xE1, b"Exif\x00\x00" + bytes(30)) +
                                        segment(0xEE, b"Adobe\x00\x64\x00\x00\x00\x00\x01") + b"\xff\x01"))
    seed("bytes-that-are-not-markers", ahead(sound, b"\x00\x7f\xff\x00\x01" + b"\xff" * 20))
    # The kinds that the JPEG reader does not read.
    places = jpeg_tool.segments_of(sound)
    at, marker, length = next(place for place in places if place[1] == 0xC0)
    frame = bytearray(sound[at + 4:at + 2 + length])
    before, after = sound[:at], sound[at + 2 + length:]

    def frame_seed(name: str, marker: int, body: bytes, more: bytes = b"") -> None:
        seed(name, before[:2] + more + before[2:] + segment(marker, body) + after)

    frame_seed("adobe-rgb", 0xC0, bytes(frame), segment(0xEE, b"Adobe\x00\x64\x00\x00\x00\x00\x00"))
    named = bytearray(frame)
    named[6], named[9], named[12] = ord("R"), ord("G"), ord("B")
    frame_seed("named-rgb", 0xC0, bytes(named))
    cmyk = bytearray(frame)
    cmyk[5] = 4
    frame_seed("cmyk", 0xC0, bytes(cmyk + bytes((4, 0x11, 1))))
    twelve = bytearray(frame)
    twelve[0] = 12
    frame_seed("twelve-bits", 0xC1, bytes(twelve))
    frame_seed("arithmetic", 0xC9, bytes(frame))
    frame_seed("lossless", 0xC3, bytes(frame))
    later = bytearray(frame)
    later[1:3] = b"\x00\x00"
    frame_seed("height-given-later", 0xC0, bytes(later))
    less = bytearray(frame)
    less[7], less[10] = 0x11, 0x22
    frame_seed("gray-sampled-less", 0xC0, bytes(less))
    # Corrupted.
    data_at = next(place[0] + 2 + place[2] for place in places if place[1] == 0xDA)
    seed("cut-short-in-its-data", sound[:data_at + (len(sound) - data_at) // 2])
    # As many fill bytes as the JPEG reader allows between each data byte 0xFF and the 0 after it.
    filled = sound[:data_at] + sound[data_at:].replace(b"\xff\x00", b"\xff" * 17 + b"\x00")
    assert len(filled) > len(sound) and jpeg_tool.read_jpeg(filled).status == "ok"
    seed("with-fill-bytes-inside-its-data", filled)
    seed("cut-short-in-its-header", sound[:at + 6])
    restarted = picture(40, 24, 0xC0, (2, 2), restart=2)
    first = restarted.index(b"\xff\xd0")
    seed("a-wrong-restart-marker", restarted[:first + 1] + b"\xd3" + restarted[first + 2:])
    seed("a-restart-marker-left-out", restarted[:first] + restarted[first + 2:])
    huffman = next(place for place in places if place[1] == 0xC4)
    seed("a-table-left-out", sound[:huffman[0]] + sound[huffman[0] + 2 + huffman[2]:])
    seed("a-code-of-all-ones", ahead(sound, segment(0xC4, b"\x00" + bytes([2]) + bytes(15) + b"\x00\x01")))
    # The first byte, from the middle of the data onward, whose inversion
    # leaves codes that no table holds after some rows.
    for offset in range((data_at + len(sound)) // 2, len(sound)):
        bad_data = bytearray(sound)
        bad_data[offset] ^= 0xFF
        reading = jpeg_tool.read_jpeg(bytes(bad_data))
        if reading.status == "bad-data" and reading.rows:
            break
    seed("a-byte-of-data-changed", bytes(bad_data))
    seed("two-frames", before + segment(0xC0, bytes(frame)) + segment(0xC0, bytes(frame)) + after)
    seed("a-scan-before-its-frame", ahead(sound, segment(0xDA, b"\x01\x01\x00\x00\x3f\x00")))
    seed("not-a-jpeg", b"GIF89a" + bytes(20))
    seed("nothing", b"")


# ---- scale: the old and new sizes, two bytes of choices, then the old picture's pixels ----


def scale_seeds() -> None:

    def seed(name: str, old: tuple[int, int], new: tuple[int, int], pixels: bytes, *, out_of_turn: int | None = None,
             one_gray: bool = False) -> None:
        choices = (1 if out_of_turn is not None else 0) | (2 if one_gray else 0)
        header = struct.pack("<4H", *old, *new) + bytes([choices, out_of_turn or 0])
        write("scale", name, header + pixels)

    rng = random.Random(7)
    picture = bytes(rng.randrange(256) for _ in range(900))
    # Sizes are written as the target reads them: the target adds one to 2
    # to 299, reads 0 and 1 as they are, 65534 as the largest side and
    # 65535 as one past it.
    seed("the-same-size", (29, 30), (29, 30), picture)
    seed("halved", (59, 39), (29, 19), picture)
    seed("made-larger", (9, 7), (63, 41), picture)
    seed("narrower-and-taller", (89, 9), (12, 79), picture)
    seed("three-into-two", (2, 2), (1, 1), bytes([0, 255, 30, 90, 200, 10, 0, 0, 0]))
    seed("a-page", (299, 199), (159, 239), picture)
    seed("one-gray", (40, 30), (17, 61), bytes([173]), one_gray=True)
    seed("black-and-white", (99, 59), (29, 17), bytes([0, 255, 255, 0, 255]))
    seed("the-widest-made-one-pixel", (65534, 1), (1, 1), bytes([255]))
    seed("the-tallest-made-one-pixel", (1, 65534), (1, 1), bytes([255]))
    seed("one-pixel-made-the-widest", (1, 1), (65534, 1), bytes([200]))
    seed("a-side-of-nothing", (0, 9), (9, 9), picture)
    seed("a-side-too-long", (9, 9), (65535, 9), picture)
    seed("a-row-out-of-turn-made-larger", (9, 7), (63, 41), picture, out_of_turn=3)
    seed("a-row-out-of-turn-made-smaller", (59, 39), (29, 19), picture, out_of_turn=1)
    seed("no-pixels", (19, 19), (7, 7), b"")


# ---- picture_maker: byte 0 (JPEG or PNG, the levels, the piece), the size
# to make, byte 5 (the room for rows, and GIF), then the file ----


def picture_maker_gifs() -> list[tuple[str, bytes]]:
    """GIF files as an encoder writes them, for the picture maker: the gif target's seeds hold indices for that
    target to compress, which are not GIF files as they are."""

    def image(indices: bytes, size: int, block: int = 255) -> bytes:
        return bytes([size]) + gif_blocks(gif_lzw(indices, size), block) + b"\x3b"

    gifs = [(f"code-size-{size}", gif_screen(19, 11, 1 << size, 80 + size) + gif_image(0, 0, 19, 11) +
             image(gif_indices(19 * 11, 1 << size, 90 + size), size)) for size in range(2, 9)]
    plain = gif_indices(30 * 20, 16, 100)
    gifs += [
        ("transparent", gif_screen(30, 20, 16, 101) + gif_control(True, 3) + gif_image(0, 0, 30, 20) + image(plain, 4)),
        ("extensions", gif_screen(30, 20, 16, 102) + b"\x21\xfe\x05hello\x00" + gif_control(True, 5) +
         gif_image(0, 0, 30, 20) + image(plain, 4)),
        ("its-own-table", gif_screen(30, 20, 4, 103) + gif_image(0, 0, 30, 20, entries=16, seed=104) + image(plain, 4)),
        ("no-table", gif_screen(30, 20) + gif_image(0, 0, 30, 20) + image(plain, 4)),
        ("smaller-than-the-screen", gif_screen(50, 40, 16, 105) + gif_image(7, 9, 30, 20) + image(plain, 4)),
        ("past-the-screen", gif_screen(25, 15, 16, 106) + gif_image(10, 5, 30, 20) + image(plain, 4)),
        ("version-87a", gif_screen(30, 20, 16, 107, b"87a") + gif_image(0, 0, 30, 20) + image(plain, 4)),
        ("blocks-of-a-byte", gif_screen(30, 20, 16, 108) + gif_image(0, 0, 30, 20) + image(plain, 4, 1)),
        ("the-table-filled", gif_screen(64, 64, 256, 109) + gif_image(0, 0, 64, 64) +
         image(random.Random(110).randbytes(64 * 64), 8)),
        ("interlaced", gif_screen(8, 8, 4, 111) + gif_image(0, 0, 8, 8, interlaced=True) +
         image(gif_indices(64, 4, 112), 2)),
        ("a-wide-screen", gif_screen(65535, 65535) + gif_image(0, 0, 1, 1) + image(b"\x00", 2)),
    ]
    # Cut short in its data, which, in blocks of one byte, yields some rows first.
    whole = dict(gifs)["blocks-of-a-byte"]
    gifs.append(("cut-short", whole[: len(whole) // 2]))
    # Images far wider than their screens. The GIF reader decodes every pixel of the rows that lie on the screen:
    # 262,140 of the first image, and 19,660,500 of the second, which is more than the maker's limit.
    gifs.append(("an-image-far-wider-than-its-screen", gif_screen(2, 4, 4, 113) + gif_image(0, 0, 65535, 4) +
                 image(bytes(65535 * 4), 2)))
    gifs.append(("an-image-of-more-pixels-than-the-limit", gif_screen(2, 300, 4, 114) + gif_image(0, 0, 65535, 300) +
                 image(b"\x00", 2)))
    return gifs


def picture_maker_seeds() -> None:
    """The PNG, JPEG and GIF targets' seeds, each made at a size of its own:
    larger and smaller, in levels from two to all of them, through pieces of
    one byte and of everything, and with too little room for their rows."""
    levels = {2: 0, 3: 1, 4: 2, 5: 3, 8: 4, 16: 5, 255: 6, 256: 7}
    rooms = {16384: 0, 4096: 1, 512: 2, 0: 3}

    def seed(name: str, file: bytes, *, jpeg: bool, width: int, height: int, level: int = 4, piece: int = 15,
             room: int = 16384, gif: bool = False) -> None:
        # Sizes as the target reads them: the target adds one to 1 to 96,
        # and reads 0 as it is.
        first = int(jpeg) | (levels[level] << 1) | (piece << 4)
        header = bytes([first]) + struct.pack("<2H", width, height) + bytes([rooms[room] | (4 if gif else 0)])
        write("picture_maker", name, header + file)

    pngs = made_for("png")
    jpegs = made_for("jpeg")
    gifs = picture_maker_gifs()
    shapes = [(29, 19, 4), (95, 63, 2), (5, 80, 16), (0, 9, 4), (63, 0, 256), (40, 30, 3), (95, 95, 255), (11, 11, 5),
              (1, 1, 8)]
    for number, (name, data) in enumerate(pngs[:24]):
        width, height, level = shapes[number % len(shapes)]
        seed(f"png-{name}", data[2:], jpeg=False, width=width, height=height, level=level,
             piece=(0 if number % 5 == 0 else 15))
    for number, (name, data) in enumerate(jpegs[:24]):
        width, height, level = shapes[(number + 3) % len(shapes)]
        seed(f"jpeg-{name}", data[2:], jpeg=True, width=width, height=height, level=level,
             piece=(0 if number % 5 == 0 else 15))
    for number, (name, file) in enumerate(gifs):
        width, height, level = shapes[(number + 6) % len(shapes)]
        seed(f"gif-{name}", file, jpeg=False, width=width, height=height, level=level,
             piece=(0 if number % 5 == 0 else 15), gif=True)
    png = pngs[0][1][2:]
    seed("png-too-little-room", png, jpeg=False, width=29, height=29, room=0)
    seed("png-a-little-room", png, jpeg=False, width=29, height=29, room=512)
    seed("png-read-as-jpeg", png, jpeg=True, width=29, height=29)
    seed("png-read-as-gif", png, jpeg=False, width=29, height=29, gif=True)
    seed("gif-too-little-room", gifs[0][1], jpeg=False, width=29, height=29, room=0, gif=True)
    seed("nothing", b"", jpeg=False, width=29, height=29)


# ---- picture_cache: byte 0 (which checksums the target corrects, how many
# rows per call, how much memory, whether reads resume), then a file of the
# cache ----


def picture_cache_file(width: int, height: int, levels: int, turn: int, rows: bytes) -> bytes:
    """A file as the cache writes it: the header's sector, then the rows."""
    header = bytearray(512)
    header[0:4] = b"BNPC"
    struct.pack_into("<HHHHB", header, 4, 3, levels, width, height, turn)
    struct.pack_into("<QIIII", header, 16, 0x0123456789ABCDEF, 4096, 77, zlib.crc32(rows), 5)
    struct.pack_into("<I", header, 40, zlib.crc32(bytes(header[:40])))
    return bytes(header) + rows


def picture_cache_seeds() -> None:
    random.seed(64)
    for name, width, height, levels in (("two-levels", 20, 10, 2), ("four-levels", 13, 7, 4),
                                        ("sixteen-levels", 9, 4, 16), ("gray", 5, 3, 256), ("one-row", 300, 1, 2)):
        bits = 1 if levels <= 2 else 2 if levels <= 4 else 4 if levels <= 16 else 8
        row_bytes = (width * bits + 7) // 8
        rows = bytes(random.randrange(256) for _ in range(row_bytes * height))
        file = picture_cache_file(width, height, levels, 1, rows)
        write("picture_cache", name, bytes([0b00011]) + file)
        write("picture_cache", name + "-unmended", bytes([0b10100]) + file)
    rows = bytes(range(60))
    write("picture_cache", "cut-short", bytes([0b00111]) + picture_cache_file(20, 10, 2, 0, rows)[:512 + 26])
    write("picture_cache", "cut-short-in-the-header", bytes([0b00101]) + picture_cache_file(20, 10, 2, 0, rows)[:90])
    # Rows that fill the cache's memory several times over: 3,000 bytes of
    # them, gathered a sector at a time and three sectors at a time.
    rows = bytes(random.randrange(256) for _ in range(50 * 60))
    file = picture_cache_file(200, 60, 4, 0, rows)
    write("picture_cache", "many-sectors-one-at-a-time", bytes([0b0001111]) + file)
    write("picture_cache", "many-sectors-three-at-a-time", bytes([0b1011011]) + file)
    # The same rows read two at a time, resuming the read after each call,
    # once with the rows' checksum corrected and once without.
    write("picture_cache", "many-sectors-resumed", bytes([0b10000111]) + file)
    write("picture_cache", "many-sectors-resumed-unmended", bytes([0b10000101]) + file)
    write("picture_cache", "not-a-picture", bytes([0b00001]) + b"<svg/>" * 20)
    # A file of an odd length, so that the picture that the target stores
    # beside it has rows of 13 bytes, and of a length that gives that
    # picture 348 rows: written a row at a time to a cache with one sector of
    # memory, the rows end one byte short of a sector's end.
    write("picture_cache", "rows-that-end-a-byte-short-of-a-sector",
          bytes([0b0000011]) + picture_cache_file(20, 23, 2, 0, bytes((7 * n) % 256 for n in range(69))))
    write("picture_cache", "rows-that-end-a-byte-short-of-a-sector-resumed",
          bytes([0b10000011]) + picture_cache_file(20, 23, 2, 0, bytes((7 * n) % 256 for n in range(69))))


# ---- book_bundle: byte 0 (how the target builds the book), then the
# package file, the NCX and the nav of a book whose other files the target
# supplies ----

BUNDLE_PACKAGE = b"""<?xml version="1.0" encoding="UTF-8"?>
<package xmlns="http://www.idpf.org/2007/opf" version="2.0" unique-identifier="uuid">
<metadata xmlns:dc="http://purl.org/dc/elements/1.1/">
<dc:title>A Book to Bundle</dc:title><dc:creator>Ren\xc3\xa9e Writer</dc:creator><dc:language>en-GB</dc:language>
<dc:identifier id="isbn">9780000000002</dc:identifier><dc:identifier id="uuid">urn:uuid:0aa1</dc:identifier>
<meta name="cover" content="cover-image"/>
</metadata>
<manifest>
<item id="ncx" href="toc.ncx" media-type="application/x-dtbncx+xml"/>
<item id="ch1" href="ch1.xhtml" media-type="application/xhtml+xml"/>
<item id="plate" href="img/plate.png" media-type="image/png"/>
<item id="ch2" href="text/ch2.xhtml" media-type="application/xhtml+xml"/>
<item id="cover-image" href="img/cover.jpg" media-type="image/jpeg"/>
<item id="ch3" href="ch%203.xhtml" media-type="application/xhtml+xml"/>
<item id="gone" href="img/gone.jpg" media-type="image/jpeg"/>
<item id="gif" href="img/a%20b.gif" media-type="image/gif"/>
<item id="again" href="img/plate.png" media-type="image/png"/>
<item id="svg" href="img/d.svg" media-type="image/svg+xml"/>
<item id="lost" href="lost.xhtml" media-type="application/xhtml+xml"/>
<item id="notes" href="notes.xhtml" media-type="application/xhtml+xml"/>
<item id="css" href="style.css" media-type="text/css"/>
</manifest>
<spine toc="ncx">
<itemref idref="ch1"/><itemref idref="ch2"/><itemref idref="lost"/><itemref idref="ch3"/>
<itemref idref="svg"/><itemref idref="notes" linear="no"/>
</spine>
</package>
"""

BUNDLE_NCX = b"""<?xml version="1.0"?>
<ncx xmlns="http://www.daisy.org/z3986/2005/ncx/"><navMap>
<navPoint><navLabel><text>One</text></navLabel><content src="ch1.xhtml"/>
<navPoint><navLabel><text>A  part
 of it</text></navLabel><content src="ch1.xhtml#part-2"/></navPoint></navPoint>
<navPoint><navLabel><text>A heading</text></navLabel></navPoint>
<navPoint><navLabel><text>Two &amp; three</text></navLabel><content src="text/ch2.xhtml#a%20place"/></navPoint>
<navPoint><navLabel><text>Elsewhere</text></navLabel><content src="https://example.com/"/></navPoint>
</navMap></ncx>
"""


def book_bundle_seeds() -> None:

    def made(name: str, choices: int, package: bytes, ncx: bytes, nav: bytes = b"") -> None:
        write("book_bundle", name, bytes([choices]) + struct.pack("<H", len(package)) + package
              + struct.pack("<H", len(ncx)) + ncx + nav)

    made("a-book-with-pictures-and-an-ncx", 0x00, BUNDLE_PACKAGE, BUNDLE_NCX)
    made("compressed-last-first-with-a-comment", 0x1C, BUNDLE_PACKAGE, BUNDLE_NCX)
    made("little-room-for-the-parser", 0x06, BUNDLE_PACKAGE, BUNDLE_NCX)
    # As in EPUB 3: a nav, which is the table of contents that the code
    # reads, and a cover named by a property.
    package = BUNDLE_PACKAGE.replace(b'<item id="ncx"', b'<item id="nav" href="nav.xhtml" properties="nav" '
                                     b'media-type="application/xhtml+xml"/>\n<item id="ncx"') \
        .replace(b'<item id="plate" href="img/plate.png"', b'<item id="plate" properties="cover-image" href="img/plate.png"')
    made("a-nav-and-an-ncx", 0x04, package, BUNDLE_NCX, NAV)
    made("a-nav-that-is-no-table", 0x00, package, BUNDLE_NCX, b"<html><body><p>No list here.</p></body></html>")
    # Tables of contents that are missing, that are not tables, and that go
    # wrong partway through.
    made("no-table-of-contents", 0x00, BUNDLE_PACKAGE.replace(b'<item id="ncx" href="toc.ncx" '
                                                               b'media-type="application/x-dtbncx+xml"/>\n', b"")
         .replace(b' toc="ncx"', b""), b"")
    made("a-table-that-is-not-xml", 0x00, BUNDLE_PACKAGE, b"this is no table of contents")
    made("a-table-cut-short", 0x00, BUNDLE_PACKAGE, BUNDLE_NCX[:BUNDLE_NCX.index(b"<navPoint><navLabel><text>Two")] + b"<<<")
    made("a-table-of-nothing", 0x00, BUNDLE_PACKAGE, b"")
    made("a-package-cut-short", 0x00, BUNDLE_PACKAGE.replace(b"</package>", b"<guide><<<"), BUNDLE_NCX)
    made("no-identifier-and-no-author", 0x00,
         BUNDLE_PACKAGE.replace(b'<dc:identifier id="isbn">9780000000002</dc:identifier>', b"")
         .replace(b'<dc:identifier id="uuid">urn:uuid:0aa1</dc:identifier>', b"")
         .replace(b"<dc:creator>Ren\xc3\xa9e Writer</dc:creator>", b""), BUNDLE_NCX)
    made("an-identifier-that-is-not-the-one-named", 0x00, BUNDLE_PACKAGE.replace(b'id="uuid">', b'id="other">'), BUNDLE_NCX)
    # More pictures than a page of records holds, so the code walks the
    # directory twice. Four of them have files.
    many = b"".join(b'<item id="q%d" href="img/q%d.png" media-type="image/png"/>\n' % (number, number)
                    for number in range(180))
    made("more-pictures-than-a-pass", 0x08, BUNDLE_PACKAGE.replace(b"</manifest>", many + b"</manifest>"), BUNDLE_NCX)
    made("no-pictures", 0x00, BUNDLE_PACKAGE.replace(b"image/", b"text/x-"), BUNDLE_NCX)
    # A long table of contents: entries enough to fill pages of the bundle.
    entries = b"".join(b'<navPoint><navLabel><text>Entry number %d of a long table</text></navLabel>'
                       b'<content src="ch1.xhtml#at-%d"/></navPoint>\n' % (number, number) for number in range(120))
    made("a-long-table", 0x04, BUNDLE_PACKAGE, b'<ncx><navMap>' + entries + b"</navMap></ncx>")
    made("not-a-package", 0x00, b"<html/>", BUNDLE_NCX)
    made("nothing", 0x00, b"", b"")

    # The same kind of book, given as the bytes of a whole ZIP file.
    book = Zip()
    book.add("mimetype", b"application/epub+zip")
    book.add("META-INF/container.xml", CONTAINER % b"OEBPS/content.opf", deflated=True)
    book.add("OEBPS/img/plate.png", b"a plate")
    book.add("OEBPS/content.opf", BUNDLE_PACKAGE, deflated=True)
    book.add("OEBPS/toc.ncx", BUNDLE_NCX, deflated=True)
    book.add("OEBPS/img/cover.jpg", b"a cover")
    book.add("OEBPS/ch1.xhtml", b"<html/>", deflated=True)
    book.add("OEBPS/text/ch2.xhtml", b"<html/>")
    write("book_bundle", "a-whole-zip-file", bytes([0x01]) + book.finish())

    # And one whose directory has a picture's name twice, an entry too
    # large to read, and a name longer than any that the package could have
    # stored.
    book = Zip()
    book.add("mimetype", b"application/epub+zip")
    book.add("META-INF/container.xml", CONTAINER % b"OEBPS/content.opf", deflated=True)
    book.add("OEBPS/img/plate.png", b"a plate")
    book.add("OEBPS/img/a b.gif", b"too large to be read", size=0xFFFFFFFF)
    book.add("OEBPS/content.opf", BUNDLE_PACKAGE, deflated=True)
    book.add("OEBPS/img/plate.png", b"a plate of the same name")
    book.add("OEBPS/" + "long/" * 110 + "d.svg", b"<svg/>")
    book.add("OEBPS/toc.ncx", BUNDLE_NCX, deflated=True)
    book.add("OEBPS/img/cover.jpg", b"a cover")
    book.add("OEBPS/ch1.xhtml", b"<html/>", deflated=True)
    write("book_bundle", "a-zip-file-with-a-name-twice-and-entries-not-to-be-read", bytes([0x01]) + book.finish())


# ---- segment: byte 0 (a segment that the target writes, or the input's
# bytes, and what the target repairs or changes), then things to pass to the
# writer, or a segment ----

def segment_seeds() -> None:
    # The end-to-end test's own writer writes the segments that are given as
    # bytes. That writer follows the format's description and shares none of
    # the code under test.
    sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "e2e"))
    sys.dont_write_bytecode = True
    import segment_tool

    # Things passed to the writer: a byte whose low four bits select the
    # kind, followed by what that kind needs.
    def begin(kind: int = 1, mask: int = 0, step: int = 10) -> bytes:
        return bytes([(kind - 1) << 4]) + struct.pack("<HB", mask, step)

    def said(data: bytes) -> bytes:
        return bytes([2, len(data)]) + data

    def made(length: int) -> bytes:
        return bytes([3]) + struct.pack("<H", length)

    def style(bits: int, family: int, language: int) -> bytes:
        return bytes([4 | (family << 4)]) + struct.pack("<HB", bits, language)

    def link(kind: int, chapter: int, fragment: bytes) -> bytes:
        return bytes([5 | (kind << 4)]) + struct.pack("<HB", chapter, len(fragment)) + fragment

    def picture(number: int, bits: int, alt: bytes) -> bytes:
        return bytes([7 | (bits << 4)]) + struct.pack("<HB", number, len(alt)) + alt

    def anchor(name: bytes) -> bytes:
        return bytes([8, len(name)]) + name

    def run(count: int) -> bytes:
        return bytes([11]) + struct.pack("<H", count)

    end_link, end = bytes([6]), bytes([10])

    def written(name: str, things: bytes, languages: int = 0, change: int | None = None) -> None:
        choices = (languages << 2) | (0 if change is None else 2)
        write("segment", name, bytes([choices]) + struct.pack("<H", change or 0) + things)

    every = (anchor(b"top") + begin(2, 0x0201, 40) + said(b"A heading") + end
             + begin(1, 0x7FFF, 0) + said("Text, caf\u00e9 and \u6f22\u5b57. ".encode()) + style(0x02, 2, 1)
             + link(1, 7, b"note-1") + said(b"a note") + anchor(b"mid") + end_link
             + picture(9, 1, b"a picture in the line") + style(0, 0, 0) + said(b" and on.") + end
             + anchor(b"between") + anchor(b"mid")
             + begin(3, 0x0C00, 5) + said(b"An item of a list") + end
             + begin(4, 0x6000, 5) + picture(0xFFFF, 0, b"") + picture(3, 0, b"alt") + end
             + begin(5) + end
             + begin(6, 0x1000, 9) + link(2, 0, b"") + said(b"a cell") + end
             + anchor(b"after"))
    written("every-kind-of-thing", every, languages=1)
    written("long-text-in-pieces", begin() + made(4088) + made(4088) + said(b"then a few words ") + made(1019)
            + style(1, 1, 0) + made(1021) + anchor(b"deep") + made(3000) + end + begin() + made(1) + end)
    written("several-index-pages", run(600) + begin(2, 0x0200, 3) + said(b"after them") + end + run(120))
    written("ids-enough-for-several-pages", begin() + b"".join(said(b"word ") + anchor(b"%03d" % number + b"n" * 200)
                                                               for number in range(30)) + end
            + b"".join(anchor(b"between-%03d" % number + b"m" * 180) for number in range(30)) + begin() + end)
    written("more-languages-than-are-kept", begin() + b"".join(style(number, number % 8, number) + said(b"x")
                                                                 for number in range(16)) + end, languages=7)
    written("pictures-by-their-numbers", begin() + b"".join(picture(number, number % 2, b"p")
                                                              for number in (900, 3, 512, 3, 0xFFFF, 77, 0, 0xFFFE)) + end)
    # More pictures than a chapter's directory has room for, which is also
    # a directory of more than a page.
    written("more-pictures-than-are-kept", begin() + b"".join(picture(3 * number, 0, b"") for number in range(520)) + end)
    written("nothing-at-all", b"")
    written("a-block-of-nothing", begin() + end)
    written("things-out-of-turn", said(b"no block") + end_link + end + begin() + end_link + link(0, 1, b"a")
            + link(0, 2, b"b") + begin(2) + said(b"a link left open") + link(0, 3, b"c"))
    # The same chapter with one byte changed: in a block, in a page, in the
    # directory.
    for number, change in enumerate((8 * 5, 8 * 60 + 3, 8 * 150 + 1, 8 * 260, 8 * 330 + 7, 8 * 400, 8 * 480 + 2,
                                     8 * 580 + 5, 8 * 650)):
        written(f"one-byte-changed-{number}", every, languages=1, change=change)
    written("a-byte-of-an-index-page-changed", run(300), change=8 * 6000 + 4)

    # Segments as bytes. Byte 0: 1; 2 copies the directory's checksum and
    # its counts into the chapter's record; 4 corrects the checksums of the
    # pages in the directory.
    def given(name: str, choices: int, segment: bytes, directory: int, block: int = 1, place: int = 5,
              looked_for: bytes = b"id-0") -> None:
        write("segment", name, bytes([choices]) + struct.pack("<HHHB", directory, block, place, len(looked_for))
              + looked_for + segment)

    def changed(segment: bytes, at: int, value: bytes) -> bytes:
        return segment[:at] + value + segment[at + len(value):]

    small = segment_tool.make_chapter(7, 6, [b"fr"], False)
    segment, record = segment_tool.write_segment(small, 1)
    directory = record["directory_bytes"]
    given("a-chapter-as-it-is-written", 3, segment, directory)
    given("a-record-that-does-not-agree", 1, segment, directory)
    given("a-directory-of-another-length", 3, segment, directory + 12)
    given("text-with-a-byte-changed", 3, changed(segment, 40, b"\x7e"), directory)
    given("an-item-longer-than-may-be", 3, changed(segment, 2 + segment.index(b"\x01\x00", 4), b"\xff\x7f"), directory)
    at = record["directory_offset"]
    given("a-directory-with-a-page-more", 7, changed(segment, at, b"\x02\x00"), directory)
    given("a-directory-with-pictures-it-has-not", 3, changed(segment, at + 4, b"\x40\x00"), directory)
    given("blocks-that-end-early", 7, changed(segment, at + 8, struct.pack("<I", record["blocks"] + 1)), directory)
    given("nothing-but-a-directory", 3, struct.pack("<HHHHIIIHH", 0, 0, 0, 0, 0, 0, 0, 0, 0), 24)
    given("nothing", 3, b"", 0)

    # Tables, with a columns page for each of two columns or more.
    tables = segment_tool.with_tables(segment_tool.make_chapter(13, 30, [], False), 13)
    segment, record = segment_tool.write_segment(tables, 4)
    given("tables-and-their-columns", 3, segment, record["directory_bytes"], block=2)

    # A style in a language that the chapter does not name: the segment
    # reader returns the item before it checks the block's checksum.
    styled = {"state": "whole", "reason": 0, "source_bytes": 9, "languages": [b"fr"], "sizes": {},
              "things": [("block", 1, 0, 0, {}), ("style", 1, 1, 2, False, 1, 900, -20), ("text", b"x"), ("end",)]}
    segment, record = segment_tool.write_segment(styled, 3)
    given("a-style-of-a-language-the-chapter-has-not", 3, changed(segment, 13, b"\x09"), record["directory_bytes"])

    # Two index pages and two anchor pages, in few bytes.
    things: list[tuple] = []
    for number in range(270):
        if number % 7 == 0:
            things.append(("id", b"id-%d" % (number // 7) + b"q" * 120))
        things.append(("block", 1, 0, number * 10, {}))
        things.append(("text", b"%d" % number))
        things.append(("end",))
    pages = {"state": "whole", "reason": 0, "source_bytes": 3000, "languages": [], "sizes": {}, "things": things}
    segment, record = segment_tool.write_segment(pages, 2)
    directory = record["directory_bytes"]
    at = record["directory_offset"]
    given("two-index-pages-and-two-anchor-pages", 3, segment, directory, block=260, place=700, looked_for=b"id-38" + b"q" * 120)
    index_page = struct.unpack_from("<I", segment, at + 24)[0]
    anchor_page = struct.unpack_from("<I", segment, at + 24 + 24)[0]
    given("an-index-page-with-a-byte-changed", 3, changed(segment, index_page + 37, b"\x99"), directory, block=2)
    given("an-index-page-changed-and-its-checksum-put-right", 7, changed(segment, index_page + 32, b"\xff\xff\xff\x7f"),
          directory, block=2)
    given("an-anchor-page-with-a-byte-changed", 3, changed(segment, anchor_page + 9, b"Z"), directory)
    given("an-anchor-page-changed-and-its-checksum-put-right", 7, changed(segment, anchor_page, b"\x00"), directory)
    given("an-id-in-a-block-there-is-not", 7, changed(segment, anchor_page + 1 + segment[anchor_page],
                                                      struct.pack("<H", 999)), directory)
    given("a-page-of-another-length-among-the-blocks", 3, changed(segment, index_page - 2, b"\xf0\x0f"), directory)

    # A block with an item of a kind that does not exist: the segment reader skips it.
    block = struct.pack("<BBH", 1, 0, 0) + struct.pack("<BBH", 9, 5, 3) + b"???" + struct.pack("<BBH", 1, 0, 2) + b"ok"
    block += struct.pack("<BBHI", 6, 0, 8, 2)
    block += struct.pack("<I", zlib.crc32(block))
    index = struct.pack("<IIIBBH", 0, 0, 0, 1, 0, 0)
    body = block + struct.pack("<BBH", 0xF0, 0, 16) + index
    directory_bytes = struct.pack("<HHHHIIIHH", 1, 0, 0, 0, 1, 2, 9, 0, 0) + struct.pack("<III", len(block) + 4, 0, zlib.crc32(index))
    given("an-item-of-a-kind-there-is-none-of", 3, body + directory_bytes, len(directory_bytes), block=0, place=1)


# ---- bundle: byte 0 (what the target repairs, and the chapter that it
# commits afterwards), then a bundle, given as its length and its pieces
# that are not zeros ----


# ---- chapter_pager: byte 0 (a segment that the target writes, or the
# input's bytes, and how much memory the pager has), the page's height and
# width, two bytes from which the target computes the places whose pages it
# requests; then things to pass to the writer, or a segment ----

def chapter_pager_seeds() -> None:
    sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "e2e"))
    sys.dont_write_bytecode = True
    import segment_tool

    # Byte 0: which of four counts of records a page's lines have (8, 16,
    # 64, or one for every line a page could hold), whether the chooser has
    # the fewest entries, which of three counts of nodes (32, 64, 256), and
    # whether a line whose block specifies no height has a height of zero.
    def head(records: int = 2, few: bool = False, nodes: int = 2, flat: bool = False, height: int = 400,
             width: int = 1200, places: int = 0x1234, given: bool = False, mend: bool = False,
             record: bool = False) -> bytes:
        bits = (1 if given else 0) | (records << 1) | (8 if few else 0) | (nodes << 4)
        bits |= (0x40 if (mend if given else flat) else 0) | (0x80 if record else 0)
        return bytes([bits, (height - 1) // 3, (width - 200) // 8]) + struct.pack("<H", places)

    # Things passed to the writer: a byte whose low three bits select the
    # kind, followed by what that kind needs.
    # `dropped` is how many of the block's first characters form a drop
    # cap. By the target's rules, a drop cap stands beside as many lines as
    # the sum of its first byte and its style's bits, modulo 11 (D and O
    # beside 2, E beside 3, W beside 10, B beside none), and is five times
    # its last byte wide. `carries` means that the block continues the one
    # before it, whose end then records that.
    def begin(kind: int = 1, breaking: int = 0, line: int | None = None, before: int | None = None,
              after: int | None = None, indent: int | None = None, left: int | None = None,
              right: int | None = None, dropped: int = 0, carries: bool = False) -> bytes:
        lengths = [line, before, after, indent, left, right]
        has = sum(1 << bit for bit, length in enumerate(lengths) if length is not None) | (dropped << 6)
        return (bytes([0, (kind - 1) | (breaking << 3) | (0x40 if carries else 0), has])
                + bytes(length for length in lengths if length is not None))

    def said(data: bytes) -> bytes:
        return bytes([1, len(data)]) + data

    def made(sixteens: int) -> bytes:
        return bytes([2, sixteens])

    def style(bits: int) -> bytes:
        return bytes([3, bits])

    def picture(number: int, height: int = 0) -> bytes:
        return bytes([4, number, height])

    def run(count: int) -> bytes:
        return bytes([6, count])

    end, link = bytes([5]), bytes([7])
    page_before, keep_with_next, keep_together = 1, 2, 4

    def written(name: str, things: bytes, **choices) -> None:
        write("chapter_pager", name, head(**choices) + things)

    every = (begin(2, keep_with_next, before=30, after=8) + said(b"A heading") + end
             + begin(1, indent=40, after=6) + said("Text, caf\u00e9 and more of it. ".encode()) + style(1) + made(20)
             + link + said(b"a link") + link + picture(2) + style(2) + said(b" and on.") + end
             + begin(3, left=60, right=30) + made(12) + end
             + begin(4, before=10) + picture(3) + end + begin(4) + picture(4, 90) + end + begin(4) + picture(255) + end
             + begin(4) + said(b"A caption first: ") + picture(5) + end
             + begin(5, line=6, before=12, after=12) + end
             + begin(6, keep_together) + made(30) + end
             + begin(1, page_before, before=50) + said(b"After a break.") + end
             + begin(1) + said(b"   ") + end + begin(1) + made(60) + end)
    written("every-kind-of-thing", every)
    written("every-kind-of-thing-on-short-pages", every, height=91, width=600, places=0x0BAD)
    # The same, with one bit of the chapter changed after it has been laid out.
    for number, places in enumerate((0x8001, 0x9234, 0xA777, 0xC0DE, 0xFFFF)):
        written(f"one-bit-changed-{number}", every, places=places)
    written("a-few-paragraphs", begin() + said(b"One.") + end + begin(before=10) + said(b"Two.") + end
            + begin() + made(8) + end)
    written("a-block-over-several-pages", begin() + made(180) + end + begin() + made(40) + end, height=130)
    written("a-block-that-outgrows-the-breaker", begin() + made(170) + end + begin() + made(60) + end,
            nodes=0, height=200, width=2000)
    written("lines-kept-together-longer-than-a-page", begin(1, keep_together) + made(200) + end
            + begin(1, keep_with_next) + made(30) + end + begin(1, keep_together) + made(120) + end, height=160)
    written("headings-kept-with-what-follows", b"".join(begin(2, keep_with_next) + said(b"Heading %d" % number) + end
                                                         + begin() + made(18 + number) + end for number in range(9)),
            height=100, places=0x4411)
    written("a-page-for-every-block", b"".join(begin(1, page_before, before=number) + made(3) + end
                                                 for number in range(12)), height=250)
    written("a-run-of-small-blocks", run(200), height=97, places=0x0777)
    # A paragraph split into blocks that continue it, as the importer splits
    # one too long for a block: one whose last part is a single line, and one
    # kept together.
    carried = (begin(1, keep_with_next, indent=40, before=20, after=10) + made(60) + begin(carries=True, before=9)
               + made(60) + begin(carries=True) + said(b"the end.") + end + begin() + made(10) + end
               + begin(1, keep_together) + made(30) + begin(1, keep_together, carries=True) + made(30) + end)
    written("a-paragraph-carried-on-in-blocks", carried, places=0x0315)
    written("a-paragraph-carried-on-in-blocks-on-short-pages", carried, height=91, width=600, places=0x0513)
    # A drop cap, in each form that one takes.
    written("a-capital-dropped", begin(dropped=1, before=10) + style(4) + said(b"O") + style(0) + said(b"nce ")
            + made(40) + end + begin() + made(20) + end + begin(dropped=1) + said(b"Entered ") + made(30) + end,
            places=0x0102)
    # A drop cap that is a picture. By the target's rules, a picture with an odd number has a size, and stands
    # beside as many lines as its height modulo 11: picture 1 beside 4, picture 5 beside 3, and picture 3 beside 9
    # but wider than the page's text, so it is not dropped. Picture 2 has no size.
    written("pictures-dropped", begin(dropped=1, before=10) + picture(1) + said(b"lice ") + made(40) + end
            + begin(dropped=1) + picture(3) + made(20) + end + begin(dropped=1) + picture(2) + made(20) + end
            + begin(4, dropped=1) + picture(5) + said(b" a caption ") + made(10) + end
            + begin(4, dropped=1) + picture(3) + end + begin(dropped=2) + style(1) + picture(1, 30) + made(3) + end,
            places=0x0102)
    written("pictures-dropped-on-short-pages", b"".join(begin(dropped=1) + picture(1 + (number % 6)) + made(6 + number)
                                                        + end + begin() + made(4) + end for number in range(10)),
            height=58, places=0x2468)
    written("capitals-on-short-pages", b"".join(begin(dropped=1) + said(b"E") + style(number & 3) + made(6 + number)
                                                + end + begin() + made(4) + end for number in range(10)),
            height=58, places=0x2468)
    written("a-capital-beside-more-lines-than-its-block-has", begin() + made(4) + end + begin(dropped=1, after=7)
            + said(b"End.") + end + begin(dropped=1) + said(b"E") + end + begin() + made(9) + end
            + begin(dropped=2, line=9) + said("\u201cOne line and a little of another, to be sure.".encode()) + end
            + begin() + made(9) + end, height=120)
    written("a-capital-of-three-characters", begin(dropped=3) + style(1) + said("\u00ab\u00bfDice".encode()) + style(0)
            + made(30) + end + begin(dropped=3) + said(b"Oh") + end + begin(dropped=3) + said(b"O") + style(2)
            + said(b"h, and on. ") + made(20) + end)
    written("a-capital-and-a-picture", begin(dropped=1) + picture(2) + said(b"Once. ") + made(12) + end
            + begin(dropped=2) + said(b"O") + picture(3) + made(12) + end + begin(4, dropped=1) + picture(4, 60) + end
            + begin(4, dropped=1) + said(b"E") + picture(4, 60) + made(8) + end)
    # A capital beside no line is in its own, in the style it stands
    # under: one that a style item ends, set as the text before that item
    # is; and one under a style item of its own (an A in the second style
    # is beside none).
    written("a-capital-beside-no-line-and-beside-too-many", begin(dropped=1) + said(b"B") + style(1) + made(30) + end
            + begin(dropped=1) + said(b"W") + style(1) + made(120) + end + begin(dropped=1) + said(b"W") + made(8)
            + end + begin(dropped=2) + said(b"B") + style(1) + said(b"old, and on ") + made(20) + end
            + begin(dropped=1) + style(1) + said(b"A") + style(0) + said(b"nd so on ") + made(20) + end, height=150)
    # A P is 400 wide and stands beside three lines: in a block whose lines
    # are 400 wide, it is as wide as they are, and is not dropped.
    written("a-capital-as-wide-as-its-lines", begin(dropped=1, left=250, right=250) + said(b"O") + made(20) + end
            + begin(dropped=1, indent=250, left=200) + said(b"D") + made(20) + end
            + begin(dropped=1, indent=200) + said(b"E") + made(30) + end
            + begin(dropped=1, left=180, right=180) + said(b"P") + said(b"ast ") + made(20) + end
            + begin(dropped=1, left=180, right=179) + said(b"P") + said(b"ast ") + made(20) + end, width=760)
    written("a-capital-in-pieces", begin(dropped=1) + said(b"\xc3") + said(b"\x89tude, ") + made(20) + end
            + begin(dropped=2) + said(b"\xe2\x80") + style(1) + said(b"\x9cO") + made(20) + end
            + begin(dropped=1) + link + said(b"O") + link + said(b"ver ") + made(20) + end
            + begin(dropped=2) + said(b"O\x80\x80\x80\x80 ") + made(10) + end
            + begin(dropped=1) + said(b"\xc3Over ") + made(10) + end
            + begin(dropped=3) + said(b"\xf4\x8f\xbf\xbf\xf4\x8f\xbf\xbf\xf4\x8f\xbf\xbfO ") + made(10) + end)
    written("capitals-kept-together-and-with-the-next", begin(2, keep_with_next, dropped=1) + said(b"Entitled") + end
            + begin(1, keep_together, dropped=1) + said(b"O") + made(60) + end
            + begin(1, page_before, dropped=1, before=20) + said(b"D") + made(40) + end, height=110, records=0)
    written("blocks-enough-for-two-index-pages", run(255) + run(60) + begin() + made(40) + end, height=400)
    written("records-for-eight-lines", begin() + made(120) + end + begin(1, keep_together) + made(60) + end, records=0)
    written("records-for-sixteen-lines", run(40) + begin() + made(100) + end, records=1)
    written("a-record-for-every-line", begin(line=3) + made(200) + end + run(30), records=3, height=300)
    written("the-fewest-entries", begin() + made(160) + end + run(20) + begin() + made(50) + end, few=True)
    written("the-fewest-of-both", begin(line=5) + made(200) + end + run(30), few=True, records=0, height=200)
    written("lines-of-no-height", run(60) + begin() + made(40) + end + begin(line=9) + made(10) + end, flat=True,
            height=40, records=1)
    written("a-page-one-pixel-high", begin() + made(12) + end + run(5), height=1)
    written("lines-as-narrow-as-they-go", begin(left=250, right=250) + made(30)
            + said(b"immeasurablyandindivisiblylongwordswithnowheretobreak") + end, width=200)
    written("a-first-line-far-in", begin(indent=200) + made(40) + end + begin(indent=1) + made(40) + end)
    written("pictures-taller-than-the-page", begin(4) + picture(7) + end + begin(4) + picture(4, 255) + end
            + begin() + said(b"between") + end + begin(4) + picture(5) + end, height=100)
    written("pictures-among-words", begin() + b"".join(said(b"word ") + picture(number) for number in range(20)) + end
            + begin() + picture(1) + picture(2) + picture(3) + end)
    written("text-that-is-not-characters", begin() + said(b"\xff\xfe \xc3 \xe2\x82 caf\xc3") + said(b"\xa9 on \x00 and")
            + said(b"\tsoft\xc2\xadhy\xc2") + said(b"\xadphen\nline\r\nfeeds\n\n\nand \xe2\x80\x8b zero") + end)
    written("styles-in-the-middle-of-words", begin() + b"".join(said(b"ab") + style(number % 4) + said(b"cd ")
                                                                 for number in range(40)) + end, width=400)
    written("nothing-at-all", b"")
    written("a-block-of-nothing", begin() + end)
    written("blocks-of-nothing-but-space", begin() + said(b" ") + end + begin() + said(b"\n\n") + end + begin(5) + end
            + begin() + said(b"  \t ") + end)
    written("things-out-of-turn", said(b"no block") + style(1) + picture(1) + end + link + begin() + link + link + link
            + begin(2) + said(b"a link left open") + link)

    # Segments as bytes, written by the end-to-end test's own writer.
    def given(name: str, segment: bytes, directory: int, mend: bool = True, record: bool = True, **choices) -> None:
        write("chapter_pager", name,
              head(given=True, mend=mend, record=record, **choices) + struct.pack("<H", directory) + segment)

    def changed(segment: bytes, at: int, value: bytes) -> bytes:
        return segment[:at] + value + segment[at + len(value):]

    small = segment_tool.make_chapter(7, 6, [b"fr"], False)
    segment, record = segment_tool.write_segment(small, 1)
    directory = record["directory_bytes"]
    given("a-chapter-as-it-is-written", segment, directory)
    given("a-chapter-on-short-pages", segment, directory, height=61, width=520, records=0, few=True)
    given("a-record-that-does-not-agree", segment, directory, record=False)
    given("a-directory-of-another-length", segment, directory + 12)
    given("text-with-a-byte-changed", changed(segment, 40, b"\x7e"), directory)
    given("an-item-longer-than-may-be", changed(segment, 2 + segment.index(b"\x01\x00", 4), b"\xff\x7f"), directory)
    at = record["directory_offset"]
    given("a-directory-with-a-page-more", changed(segment, at, b"\x02\x00"), directory)
    given("blocks-that-end-early", changed(segment, at + 8, struct.pack("<I", record["blocks"] + 1)), directory)
    given("more-blocks-than-the-index-has", changed(segment, at + 8, struct.pack("<I", 70000)), directory)
    given("nothing-but-a-directory", struct.pack("<HHHHIIIHH", 0, 0, 0, 0, 0, 0, 0, 0, 0), 24)
    given("nothing", b"", 0)
    longer = segment_tool.make_chapter(11, 9, [], True)
    segment, record = segment_tool.write_segment(longer, 1)
    given("a-chapter-of-long-blocks", segment, record["directory_bytes"], height=301, places=0x2468)
    given("a-chapter-of-long-blocks-with-a-byte-changed", changed(segment, len(segment) // 3, b"\x00"),
          record["directory_bytes"], height=301, places=0x2468)

    # Rows of tables, which the pager lays out side by side: three columns, a
    # cell of two blocks, a cell spanning two columns, a row of one cell,
    # and blocks before and after; then a cell of a table inside a cell.
    def cell(text: bytes, table: int, row: int, column: int, span: int = 1, depth: int = 1) -> list[tuple]:
        style = {"table": ((table, row, column, 1, span, 0, depth), False)}
        return [("block", 1, 0, 0, style), ("text", text), ("end",)]

    def plain(text: bytes) -> list[tuple]:
        return [("block", 1, 0, 0, {}), ("text", text), ("end",)]

    words = b"the quick brown fox jumps over a well-known caf\xc3\xa9 "
    things = plain(words * 3)
    for row in range(5):
        things += cell(b"Row %d" % row, 0, row, 0) + cell(words * (1 + row), 0, row, 1)
        things += cell(b"and more", 0, row, 1) if row == 2 else []
        things += cell(words, 0, row, 2) if row != 3 else cell(b"wide " * 20, 0, row, 1, 2)
    things += cell(b"One cell alone", 1, 0, 0) + plain(words * 4)
    table = segment_tool.with_starts({"state": "whole", "reason": 0, "source_bytes": 500, "languages": [],
                                      "sizes": {}, "things": things})
    segment, record = segment_tool.write_segment(table, 1)
    given("rows-of-a-table", segment, record["directory_bytes"], height=400, places=0x0503)
    given("rows-of-a-table-on-short-pages", segment, record["directory_bytes"], height=61, width=520, places=0x1122)
    things = (cell(b"outer", 0, 0, 0) + cell(b"inner", 1, 0, 0, depth=2) + cell(b"outer again", 0, 0, 1)
              + cell(words, 0, 1, 0) + cell(words, 0, 1, 1))
    inside = segment_tool.with_starts({"state": "whole", "reason": 0, "source_bytes": 500, "languages": [],
                                       "sizes": {}, "things": things})
    segment, record = segment_tool.write_segment(inside, 1)
    given("a-table-inside-a-cell", segment, record["directory_bytes"], places=0x0201)


def bundle_input(choices: int, file: bytes) -> bytes:
    """The input that the target receives for a file: its length in units of
    four bytes, and then each run of it that is not zeros, as its position
    (in units of four bytes), its length, and its bytes."""
    assert len(file) % 4 == 0 and len(file) // 4 < 65536
    out = bytearray([choices]) + struct.pack("<H", len(file) // 4)
    at = 0
    while at < len(file):
        if not file[at:at + 4].strip(b"\0"):
            at += 4
            continue
        end = at + 4
        while end < len(file) and end - at < 2000 and file[end:end + 16].strip(b"\0"):
            end += 4
        out += struct.pack("<HH", at // 4, end - at) + file[at:end]
        at = end
    return bytes(out)


def bundle_file(documents: int, pictures: int, strings: bytes, contents: bytes,
                chapters: list[tuple[int, bytes | None]] = (), first_sequence: int = 2, entries: int = 7) -> bytes:
    """A bundle (epub/bundle.h) written in the simplest way: its header
    page, its four tables, its two slots and its segments. The header says
    that the contents table holds `entries` entries. The function
    commits `chapters` one after another, each a chapter's number and its
    segment, or None for a chapter that has no segment."""
    def file_record(number: int, kind: int) -> bytes:
        return struct.pack("<IIIIHHHBB", 1000 + number * 37, 300 + number, 900 + number, 0xC0000000 + number,
                           8 if number % 2 else 0, 0x0800, 20 + number % 30, kind, number % 3)

    tables = [strings, b"".join(file_record(number, 1) for number in range(documents)),
              b"".join(file_record(number, 4) for number in range(pictures)), contents]
    body = b"".join(tables)
    body += bytes(-len(body) % 4096)
    slot_offset = 4096 + len(body)
    used = 24 + 88 * documents
    slot_bytes = used + (-used % 4096)
    data_begin = slot_offset + 2 * slot_bytes

    header = bytearray(4096)
    header[0:4] = b"BNBK"
    struct.pack_into("<HHH", header, 4, BUNDLE_FORMAT, TEXT_RULES, IMPORT_VERSION)
    struct.pack_into("<IIII", header, 12, 123456, 0x5B7A1234, 0xD1EC7000, 0x9AC4A6E0)
    struct.pack_into("<HHH", header, 28, documents, pictures, entries)
    struct.pack_into("<III", header, 36, slot_offset, slot_bytes, data_begin)
    at = 4096
    for number, table in enumerate(tables):
        struct.pack_into("<III", header, 48 + 12 * number, at, len(table), zlib.crc32(table))
        at += len(table)
    header[96:101] = b"seeds"
    struct.pack_into("<I", header, 4092, zlib.crc32(bytes(header[:4092])))

    def slot(sequence: int, data_end: int, records: list[bytes]) -> bytes:
        out = bytearray(slot_bytes)
        out[0:4] = b"BNSL"
        struct.pack_into("<IIIHH", out, 4, sequence, used, data_end, documents, 88)
        for number, record in enumerate(records):
            out[20 + 88 * number:108 + 88 * number] = record
        struct.pack_into("<I", out, used - 4, zlib.crc32(bytes(out[:used - 4])))
        return bytes(out)

    records = [bytes(88)] * documents
    slots = [slot(first_sequence, data_begin, records), slot(first_sequence - 1, data_begin, records)]
    data = bytearray()
    sequence = first_sequence
    in_force = 0
    for number, (chapter, segment) in enumerate(chapters):
        if segment is None:
            record = struct.pack("<BBH", 3, 0, 0) + bytes(84)
        else:
            directory = min(8, len(segment))
            record = struct.pack("<BBHIIIIIII", 1 + number % 2, 0, number, data_begin + len(data), len(segment),
                                 len(segment) - directory, directory, zlib.crc32(segment[len(segment) - directory:]),
                                 3 + number, 1000 + 10 * number)
            record += struct.pack("<6I", *(100 * number + kind for kind in range(6))) + bytes(range(number, number + 32))
            data += segment + bytes(-len(segment) % 512)
        records[chapter] = record
        sequence += 1
        in_force = 1 - in_force
        slots[in_force] = slot(sequence, data_begin + len(data), records)
    return bytes(header) + body + slots[0] + slots[1] + bytes(data)


def bundle_seeds() -> None:
    random.seed(81)

    def some(count: int) -> bytes:
        return bytes(random.randrange(256) for _ in range(count))

    def changed(file: bytes, at: int, value: bytes) -> bytes:
        return file[:at] + value + file[at + len(value):]

    def seed(name: str, choices: int, file: bytes) -> None:
        write("bundle", name, bundle_input(choices, file))

    # Byte 0: 1 repairs the header page's checksum and 2 the slots'; 4, 8
    # and 12 commit a segment of 1, 512 and 700 bytes, and 0 in those bits
    # commits a chapter with no segment; the top four bits select the
    # chapter.
    new = bundle_file(1, 0, b"", b"")
    seed("a-new-bundle-of-one-document", 12, new)
    seed("a-bundle-of-no-documents", 4, bundle_file(0, 0, some(40), some(100)))
    small = bundle_file(5, 3, some(70), some(900), [(2, some(700)), (0, some(512)), (4, None), (2, some(100))])
    seed("five-documents-and-chapters-committed", 0x38, small)
    seed("a-chapter-with-no-segment-committed", 0x10, small)
    seed("a-chapter-committed-again", 0x24, small)
    # Slots of two pages, with a record that spans both pages and chapters
    # on either side of it.
    larger = bundle_file(60, 2, some(30), some(200), [(46, some(600)), (45, some(1)), (47, some(1100)), (59, None)])
    seed("slots-of-two-pages", 0xF8, larger)
    # Slots of four pages. The target commits chapter 0 and then chapter 46,
    # whose record spans the first two pages, so its second commit writes
    # the first, second and fourth pages and leaves the third as it was.
    # Its bytes come from no random draw, so the seeds after it stay as
    # they were.
    seed("slots-of-four-pages", 0x0C,
         bundle_file(150, 1, b"strings", b"contents", [(46, bytes(range(256)) * 2), (149, None)]))
    # Tables that begin partway through a page of the file and continue
    # over the next.
    seed("tables-over-several-pages", 0x1C, bundle_file(5, 100, some(70), some(3000), [(3, some(200))]))

    # Files that are not a bundle, or not a whole one.
    seed("nothing", 0, b"")
    seed("a-page-of-nothing", 0, bytes(4096))
    seed("a-header-page-and-no-more", 0, small[:4096])
    seed("cut-short-in-the-second-slot", 0, small[:14000])
    seed("another-version", 0x0C, changed(small, 4, struct.pack("<H", BUNDLE_FORMAT + 1)))
    seed("another-version-with-its-checksum-mended", 0x0D, changed(small, 4, struct.pack("<H", BUNDLE_FORMAT + 1)))
    seed("a-header-with-a-byte-changed", 0x0C, changed(small, 21, b"\x55"))
    seed("that-header-mended", 0x0D, changed(small, 21, b"\x55"))
    # The slot in force is the first again, after four commits.
    newer = 8192
    older = 12288
    seed("the-newer-slot-spoiled", 0x0C, changed(small, newer + 200, b"\x55"))
    seed("both-slots-spoiled", 0x0C, changed(changed(small, newer + 200, b"\x55"), older + 200, b"\x55"))

    # Headers and slots that pass their checksums once the target repairs
    # them, and state what none should.
    seed("more-documents-than-the-spine-has-records", 0x0F, changed(small, 28, b"\x06"))
    seed("a-table-that-does-not-follow-the-one-before", 0x0F, changed(small, 60, b"\x00\x20"))
    seed("slots-a-page-further-on", 0x0F, changed(small, 37, b"\x30"))
    record = newer + 20 + 2 * 88
    seed("a-chapter-in-a-state-there-is-none-of", 0x0F, changed(small, record, b"\x09"))
    seed("a-segment-among-the-slots", 0x0F, changed(small, record + 4, struct.pack("<I", 8192)))
    seed("a-segment-that-runs-out-of-the-file", 0x0F, changed(small, record + 8, struct.pack("<I", 900000)))
    seed("a-directory-out-of-its-segment", 0x0F, changed(small, record + 16, struct.pack("<I", 4000)))
    seed("segments-that-end-out-of-the-file", 0x0F, changed(small, newer + 12, struct.pack("<I", 0x7FFFFE00)))
    seed("a-slot-that-says-it-uses-more", 0x0F, changed(small, newer + 8, struct.pack("<I", 4000)))
    seed("sixty-five-thousand-documents-in-a-small-file", 0x0F, changed(small, 28, b"\xff\xff"))
    # A first slot of zeros, and the second with the sequence number that a
    # slot of zeros has: the second is the one in force.
    two = bundle_file(2, 1, some(8), some(20))
    seed("a-blank-first-slot-and-the-second-numbered-nothing", 0x0F,
         changed(changed(two, 8192, bytes(4096)), 12288 + 4, bytes(4)))
    # The largest sequence number: nothing more can be committed.
    seed("the-last-sequence-number", 0x0C,
         bundle_file(3, 0, some(10), some(10), [(1, some(300))], first_sequence=0xFFFFFFFE))
    seed("not-a-bundle", 0x0F, b"<html/>" * 700)

    # Contents whose entries are sound, more of them than the index of them
    # keeps the places of; contents whose last entry does not fit in their
    # table; and contents with fewer entries than the header says. Byte 0
    # makes the index find the entry of document 4 or 5.
    def entry(depth: int, document: int, place: bytes, label: bytes) -> bytes:
        return struct.pack("<BBHH", depth, len(place), document, len(label)) + place + label

    listed = b"".join(entry(number % 4, 0xFFFF if number % 50 == 49 else number // 30, b"p%d" % number * (number % 3),
                            b"%d " % number * (number % 5)) for number in range(300))
    seed("contents-of-three-hundred-entries", 0x40, bundle_file(10, 0, b"", listed, entries=300))
    few = entry(0, 0, b"", b"one") + entry(1, 3, b"two", b"two") + entry(0, 5, b"", b"a label that is cut off")
    seed("contents-whose-last-entry-is-cut-off", 0x40, bundle_file(6, 0, b"", few[:-4], entries=3))
    seed("contents-with-fewer-entries-than-the-header-says", 0x50, bundle_file(6, 0, b"", few, entries=0xFFFF))


# ---- place_file: byte 0 (which slots the target repairs, and what the
# search for the place's source finds), the chapter's blocks, the block
# found and where it began, then the file ----

def place_slot(sequence: int, chapter: int, block: int, into: int, source: int, rules: int = 3) -> bytes:
    """A slot of the file of a book's place, whole."""
    head = b"BNPL" + struct.pack("<HHIIIIIIII", PLACE_FORMAT, rules, sequence, 81234, 0x5A2B1C3D, 0xCAFEF00D, chapter,
                                 block, into, source)
    body = head + bytes(508 - len(head))
    return body + struct.pack("<I", zlib.crc32(body))


def settings_slot(sequence: int, step: int, kind: int, justification: int, book: bytes,
                  length: int | None = None, sleep: int = 0, light: int = 0) -> bytes:
    """A slot of the reader's settings file, whole. `light` is the byte that
    holds the light: its position plus one, or 0 for none."""
    head = b"BNST" + struct.pack("<HHIBBBBH", SETTINGS_FORMAT, 0, sequence, step, kind, justification, sleep,
                                 len(book) if length is None else length) + book
    head = head + bytes(273 - len(head)) + bytes([light])
    body = head + bytes(508 - len(head))
    return body + struct.pack("<I", zlib.crc32(body))


# ---- settings_file: byte 0 (which slots the target repairs), then the
# file ----

def settings_file_seeds() -> None:

    # Byte 0: 1 repairs the first slot and 2 the second.
    def seed(name: str, choices: int, file: bytes) -> None:
        write("settings_file", name, bytes([choices]) + file)

    first = settings_slot(6, 1, 0, 0, b"/books/a.epub")
    second = settings_slot(7, 2, 1, 2, b"/books/a-book-with-a-longer-name.epub")
    seed("two-slots-the-second-newer", 0, first + second)
    seed("two-slots-the-first-newer", 0, settings_slot(8, 0, 1, 1, b"/books/b.epub") + second)
    seed("one-slot", 0, first)
    seed("no-book", 0, settings_slot(1, 3, 0, 1, b""))
    seed("the-longest-path", 0, settings_slot(1, 0, 0, 0, b"/books/" + b"n" * 243 + b".epub"))
    seed("a-path-said-to-be-too-long", 0, settings_slot(1, 0, 0, 0, b"/books/a.epub", length=256))
    seed("an-unknown-typeface-and-alignment", 0, settings_slot(1, 0, 9, 9, b"/books/a.epub"))
    seed("each-sleep-screen", 0, settings_slot(1, 0, 0, 0, b"/a", sleep=1) + settings_slot(2, 0, 0, 0, b"/a", sleep=2))
    seed("an-unknown-sleep-screen", 0, settings_slot(1, 0, 0, 0, b"/books/a.epub", sleep=7))
    seed("the-light-at-each-end", 0,
         settings_slot(1, 0, 0, 0, b"/a", light=1) + settings_slot(2, 0, 0, 0, b"/a", light=101))
    seed("a-light-past-its-most", 0, settings_slot(1, 0, 0, 0, b"/books/a.epub", light=102))
    seed("the-sequence-numbers-wrapping", 0, settings_slot(0xFFFFFFFF, 0, 0, 0, b"/a") + settings_slot(0, 1, 1, 1, b"/b"))
    seed("a-file-cut-short", 0, first + second[:300])
    seed("other-bytes-repaired", 3, bytes(range(256)) * 4)
    seed("a-place-file", 0, b"BNPL" + bytes(508) + bytes(512))


def place_file_seeds() -> None:

    # Byte 0: 1 repairs the first slot and 2 the second; 4 makes the block
    # found begin where the place's block did, and 8 makes the search find
    # nothing.
    def seed(name: str, choices: int, file: bytes, blocks: int = 40, found: int = 9, source: int = 1000) -> None:
        write("place_file", name, bytes([choices]) + struct.pack("<HHH", blocks, found, source) + file)

    first = place_slot(6, 2, 9, 0, 1000)
    second = place_slot(7, 2, 12, 31, 1300)
    seed("two-slots-the-second-newer", 0, first + second)
    seed("two-slots-the-first-newer", 0, place_slot(8, 0, 3, 0, 400) + second)
    seed("one-slot", 0, first)
    seed("one-slot-found-by-its-source", 4, first)
    seed("one-slot-and-its-source-not-found", 8, first, blocks=0)
    seed("a-place-past-the-chapters-blocks", 4, place_slot(1, 0, 900, 12, 77), blocks=5, found=4)
    seed("the-second-slot-spoiled", 0, first + second[:100] + b"\x55" + second[101:])
    seed("both-slots-spoiled-and-mended", 3, first[:40] + b"\x99" + first[41:] + second[:40] + b"\x99" + second[41:])
    seed("the-last-number-there-is-and-the-first", 0, place_slot(0xFFFFFFFF, 1, 1, 1, 100) + place_slot(0, 1, 2, 0, 200))
    seed("numbers-half-round-apart", 0, place_slot(5, 1, 1, 1, 100) + place_slot(0x80000005, 1, 2, 0, 200))
    seed("another-version", 0, first[:4] + struct.pack("<H", PLACE_FORMAT + 1) + first[6:])
    seed("a-file-cut-short", 0, first[:300])
    seed("a-file-longer-than-two-slots", 0, first + second + TEXT.encode()[:400])
    seed("nothing", 0, b"")
    seed("text", 3, TEXT.encode()[:1024])


# ---- font: byte 0 (whether the target corrects the image's length, and how
# much room the map has), four code points to request, then a fonts image ----


def font_image(faces: list[dict]) -> bytes:
    """A fonts image (draw/font.h) written in the simplest way. A face is
    its role, style and size, and `glyphs`: a map from code point to
    (advance, width, height, left, top), each glyph drawn as a block of
    ink. It may have `kerning`: a map from two code points to the quarters
    of a pixel by which the second moves further on after the first. Each
    character that is the first of a pair then has a class of its own among
    the first classes, in the order of the code points, and each that is
    the second of a pair likewise among the second classes. And it may have
    `ligatures`, in
    the order the code tries them: the two or three code points whose
    glyphs each ligature is made of, and the code point whose glyph stands
    for them, or -1, -2 and so on for the first, the second and so on of
    its `extras`, which are glyphs that no character has, drawn after the
    rest. In every other face, starting with the first, each glyph's record
    states that its sides were moved, as `bn-font` moves them to line up
    its stems, by a small amount that differs from glyph to glyph, and the
    record is 14 bytes; in the other faces it is 12 bytes and states no
    such movement."""
    out = bytearray(16 + 48 * len(faces))
    out[0:5] = b"BNFN\x02"
    struct.pack_into("<H", out, 6, len(faces))
    for number, face in enumerate(faces):
        drawn = ([(40, 6, 9, 0, 9)] + [face["glyphs"][code] for code in sorted(face["glyphs"])] +
                 list(face.get("extras", [])))
        ranges: list[list[int]] = []
        for glyph, code in enumerate(sorted(face["glyphs"]), start=1):
            if ranges and ranges[-1][0] + ranges[-1][1] == code:
                ranges[-1][1] += 1
            else:
                ranges.append([code, 1, glyph])
        ranges_at = len(out)
        for first, count, glyph in ranges:
            out += struct.pack("<III", first, count, glyph)
        kerning = face.get("kerning", {})
        firsts = {code: at for at, code in enumerate(sorted({first for first, _ in kerning}), start=1)}
        seconds = {code: at for at, code in enumerate(sorted({second for _, second in kerning}), start=1)}
        codes = [None] + sorted(face["glyphs"]) + [None] * len(face.get("extras", []))
        glyphs_at = len(out)
        pictures = bytearray()
        moves = number % 2 == 0
        for index, (advance, width, height, left, top) in enumerate(drawn):
            out += struct.pack("<HBBbbBBI", advance, width, height, left, top, firsts.get(codes[index], 0),
                               seconds.get(codes[index], 0), len(pictures))
            if moves:
                out += struct.pack("<bb", (index * 7) % 61 - 30, (index * 11) % 61 - 30)
            pixels = [(x + y + index) % 4 for y in range(height) for x in range(width)]
            packed = bytearray((len(pixels) * 2 + 7) // 8)
            for at, ink in enumerate(pixels):
                packed[at // 4] |= ink << (6 - (at % 4) * 2)
            pictures += packed
        kerning_at = len(out)
        table = bytearray(len(firsts) * len(seconds))
        for (first, second), quarters in kerning.items():
            table[(firsts[first] - 1) * len(seconds) + seconds[second] - 1] = quarters & 0xFF
        out += table
        ligatures_at = len(out)
        ligatures = face.get("ligatures", [])
        for made_of, stands in ligatures:
            numbers = [codes.index(code) for code in made_of] + [0]
            out += struct.pack("<HHHH", numbers[0], numbers[1], numbers[2],
                               codes.index(stands) if stands >= 0 else len(face["glyphs"]) - stands)
        pictures_at = len(out)
        out += pictures
        struct.pack_into("<BBHhhHHIIIIII", out, 16 + 48 * number, face["role"], face["style"], face["size"],
                         face["size"] - 4, 5, face["size"] + 4, face["size"] // 2, len(ranges), ranges_at,
                         len(drawn), glyphs_at, pictures_at, len(pictures))
        if table:
            struct.pack_into("<IBB", out, 16 + 48 * number + 36, kerning_at, len(firsts), len(seconds))
        if ligatures:
            struct.pack_into("<BBI", out, 16 + 48 * number + 42, len(ligatures), 0, ligatures_at)
        out[16 + 48 * number + 43] = 1 if moves else 0
    struct.pack_into("<I", out, 8, len(out))
    return bytes(out)


# ---- outline: byte 0 (how many rows the target fills at once, minus one),
# the size in sixteenths of a pixel per em, the units per em; then an
# outline ----

def outline_number(value: int) -> bytes:
    """A number as an outline encodes it: seven bits per byte, lowest first, the top bit set in all but the last."""
    out = bytearray()
    while value > 0x7F:
        out.append(0x80 | (value & 0x7F))
        value >>= 7
    out.append(value)
    return bytes(out)


def outline_bytes(contours: list[list[tuple[int, int, int]]]) -> bytes:
    """An outline of contours of points, each (x, y, kind): 0 on the outline, 1 and 2 a curve's control points."""
    folded = lambda value: value * 2 if value >= 0 else -value * 2 - 1  # noqa: E731
    out = bytearray(outline_number(len(contours)))
    x = y = 0
    for contour in contours:
        out += outline_number(len(contour))
        for px, py, kind in contour:
            out += outline_number((folded(px - x) << 2) | kind) + outline_number(folded(py - y))
            x, y = px, py
    return bytes(out)


def font_seeds() -> None:

    def seed(name: str, image: bytes, mended: bool = False, asked: tuple[int, ...] = (0x61, 0x20, 0xE9, 0x2010),
             choices: int = 0) -> None:
        write("font", name, bytes([int(mended) | choices]) + struct.pack("<4H", *asked) + image)

    letters = {code: (36 + code % 5, 7, 9, 0, 9) for code in range(0x61, 0x67)}
    letters[0x20] = (20, 0, 0, 0, 0)
    letters[0xE9] = (38, 7, 12, -1, 12)
    one = [{"role": 0, "style": 0, "size": 20, "glyphs": letters}]
    seed("one-face", font_image(one))
    seed("four-styles-and-a-fallback", font_image(
        [{"role": 0, "style": style, "size": 20, "glyphs": letters} for style in range(4)]
        + [{"role": 3, "style": 0, "size": 20, "glyphs": {0x3B1: (40, 8, 9, 0, 9), 0x2010: (24, 5, 2, 1, 5)}}]))
    seed("two-sizes", font_image([{"role": 1, "style": 1, "size": size, "glyphs": letters} for size in (16, 30)]))
    apart = {code: (30 + code % 7, 3, 4, 0, 4) for code in range(0x100, 0x1C0, 3)}
    seed("many-ranges", font_image([{"role": 2, "style": 0, "size": 12, "glyphs": apart}]), asked=(0x100, 0x101, 0x1BD, 0xFF))
    seed("no-glyphs-but-the-first", font_image([{"role": 0, "style": 0, "size": 20, "glyphs": {}}]))
    seed("no-faces", font_image([]))

    whole = font_image(one)
    seed("with-more-after-it", whole + bytes(range(64)))
    seed("cut-short", whole[:-9])
    seed("cut-short-and-mended", whole[:-9], mended=True)
    seed("cut-in-its-faces", whole[:40], mended=True)
    # A glyph's picture that begins too late to fit, and one too large to fit.
    spoiled = bytearray(whole)
    glyphs_at = struct.unpack_from("<I", whole, 16 + 24)[0]
    struct.pack_into("<I", spoiled, glyphs_at + 12 * 3 + 8, 0xFFFFFFF0)
    spoiled[glyphs_at + 12 * 4 + 2] = 255
    spoiled[glyphs_at + 12 * 4 + 3] = 255
    seed("pictures-outside-their-face", bytes(spoiled))
    # A range that points past the glyphs, and ranges out of order.
    spoiled = bytearray(whole)
    ranges_at = struct.unpack_from("<I", whole, 16 + 16)[0]
    struct.pack_into("<I", spoiled, ranges_at + 12 + 8, 0xFFFFFFFE)
    seed("a-range-past-the-glyphs", bytes(spoiled))
    spoiled = bytearray(whole)
    spoiled[ranges_at:ranges_at + 12], spoiled[ranges_at + 12:ranges_at + 24] = (
        whole[ranges_at + 12:ranges_at + 24], whole[ranges_at:ranges_at + 12])
    seed("ranges-out-of-order", bytes(spoiled))
    spoiled = bytearray(whole)
    struct.pack_into("<I", spoiled, 16 + 12, 0x7FFFFFFF)
    seed("more-ranges-than-fit", bytes(spoiled))
    spoiled = bytearray(whole)
    struct.pack_into("<H", spoiled, 6, 1025)
    seed("more-faces-than-may-be", bytes(spoiled))

    # Kerning: a face that kerns, queried for letters that it kerns; two faces
    # that kern the same letters differently, and one beside them that does
    # not kern. Four classes of first glyphs and five of second glyphs, so
    # that a row's length differs from the number of rows.
    pairs = {(0x61, 0x62): -4, (0x61, 0x63): 2, (0x64, 0x62): -8, (0x66, 0x66): 5, (0xE9, 0x61): -1,
             (0x64, 0x65): 7}
    kerned = [{"role": 0, "style": 0, "size": 20, "glyphs": letters, "kerning": pairs}]
    seed("kerned", font_image(kerned), asked=(0x61, 0x62, 0x64, 0x63))
    seed("kerned-through-a-small-map", font_image(kerned), asked=(0x61, 0x62, 0x64, 0xE9), choices=0x02 | (5 << 2))
    seed("faces-that-kern-and-one-that-does-not", font_image(
        [{"role": 0, "style": 0, "size": 20, "glyphs": letters, "kerning": pairs},
         {"role": 0, "style": 2, "size": 20, "glyphs": letters, "kerning": {(0x61, 0x62): 9, (0x62, 0x61): -9}},
         {"role": 2, "style": 0, "size": 20, "glyphs": letters}]), asked=(0x61, 0x62, 0x64, 0x63))
    whole = font_image(kerned)
    glyphs_at = struct.unpack_from("<I", whole, 16 + 24)[0]
    # A glyph of a class that the table has no row for, and one of a class it has no column for.
    spoiled = bytearray(whole)
    spoiled[glyphs_at + 12 * 2 + 6] = 200
    spoiled[glyphs_at + 12 * 3 + 7] = 255
    seed("classes-the-table-has-not", bytes(spoiled), asked=(0x61, 0x62, 0x64, 0x63))
    # And one of the class after the last, of each kind.
    firsts, seconds = struct.unpack_from("<BB", whole, 16 + 40)
    spoiled = bytearray(whole)
    spoiled[glyphs_at + 12 * 2 + 6] = firsts + 1
    spoiled[glyphs_at + 12 * 3 + 7] = seconds + 1
    seed("a-class-past-the-last", bytes(spoiled), asked=(0x61, 0x62, 0x64, 0x63))
    # A table that begins too near the end to fit, and one with more classes
    # than fit.
    spoiled = bytearray(whole)
    struct.pack_into("<I", spoiled, 16 + 36, len(whole) - 3)
    seed("kerning-outside-the-image", bytes(spoiled))
    # A table whose first row is inside the image and whose last is not.
    spoiled = bytearray(whole)
    struct.pack_into("<I", spoiled, 16 + 36, len(whole) - seconds - 2)
    seed("kerning-that-runs-off-the-end", bytes(spoiled), asked=(0x61, 0x62, 0x64, 0x63))
    spoiled = bytearray(whole)
    spoiled[16 + 40] = 255
    spoiled[16 + 41] = 255
    seed("more-classes-than-fit", bytes(spoiled))
    # A table that lies after everything else of its face: at the image's end.
    spoiled = bytearray(whole)
    kerning_at, firsts, seconds = struct.unpack_from("<IBB", whole, 16 + 36)
    struct.pack_into("<I", spoiled, 16 + 36, len(whole))
    spoiled += bytes(range(1, firsts * seconds + 1))
    seed("kerning-apart-from-its-face", bytes(spoiled), mended=True, asked=(0x61, 0x62, 0x64, 0x63))
    # And one that lies before everything else of its face: the second of
    # two faces receives the first face's table.
    two = bytearray(font_image(kerned + [{"role": 1, "style": 0, "size": 20, "glyphs": letters, "kerning": pairs}]))
    two[16 + 48 + 36:16 + 48 + 40] = two[16 + 36:16 + 40]
    seed("kerning-before-its-face", bytes(two), asked=(0x61, 0x62, 0x64, 0x63))
    # Ligatures: a face that joins letters, queried for the letters it joins.
    # A ligature of three letters comes before one of its first two, as a
    # font orders them; one is drawn with a character's glyph and the
    # others with glyphs that no character has; and the last is made of the
    # same letters as an earlier one, so that the code never reaches it.
    joins = [((0x61, 0x62, 0x63), -1), ((0x61, 0x62), -2), ((0x64, 0x64), 0xE9), ((0x63, 0x61, 0x64), -1),
             ((0x61, 0x62), 0x66)]
    extras = [(70, 12, 9, 0, 9), (55, 9, 9, 0, 9)]
    joined = [{"role": 0, "style": 0, "size": 20, "glyphs": letters, "kerning": pairs, "ligatures": joins,
               "extras": extras}]
    seed("ligatures", font_image(joined), asked=(0x61, 0x62, 0x63, 0x64))
    seed("ligatures-through-a-small-map", font_image(joined), asked=(0x61, 0x62, 0x63, 0x64), choices=0x02 | (5 << 2))
    seed("faces-that-join-and-one-that-does-not", font_image(
        [{"role": 0, "style": 0, "size": 20, "glyphs": letters, "ligatures": joins, "extras": extras},
         {"role": 0, "style": 2, "size": 20, "glyphs": letters, "ligatures": [((0x62, 0x61), 0x63)]},
         {"role": 2, "style": 0, "size": 20, "glyphs": letters}]), asked=(0x61, 0x62, 0x63, 0x64))
    # A ligature of two letters before the ligature of three that begins
    # with them, which the code then never forms.
    seed("a-ligature-of-two-before-one-of-three", font_image(
        [{"role": 0, "style": 0, "size": 20, "glyphs": letters,
          "ligatures": [((0x61, 0x62), 0x65), ((0x61, 0x62, 0x63), 0x66)]}]), asked=(0x61, 0x62, 0x63, 0x64))
    whole = font_image(joined)
    count, _, ligatures_at = struct.unpack_from("<BBI", whole, 16 + 42)
    glyph_count = struct.unpack_from("<I", whole, 16 + 20)[0]
    # A ligature drawn with a glyph that the face does not have: the glyph
    # after its last one, and the largest glyph number. The first is the
    # ligature of three, so the code does not reach the ligature of two
    # after it either.
    spoiled = bytearray(whole)
    struct.pack_into("<H", spoiled, ligatures_at + 6, glyph_count)
    struct.pack_into("<H", spoiled, ligatures_at + 8 * 2 + 6, 0xFFFF)
    seed("ligatures-of-glyphs-the-face-has-not", bytes(spoiled), asked=(0x61, 0x62, 0x63, 0x64))
    # One made of a glyph that the face does not have, and one made of
    # glyph 0, which is drawn for a character that a face lacks.
    spoiled = bytearray(whole)
    struct.pack_into("<H", spoiled, ligatures_at + 2, glyph_count + 7)
    struct.pack_into("<H", spoiled, ligatures_at + 8, 0)
    seed("ligatures-made-of-glyphs-the-face-has-not", bytes(spoiled), asked=(0x61, 0x62, 0x63, 0x7A))
    # A list that begins too near the end to fit, one whose first ligature
    # is inside the image and whose last is not, and more than fit.
    spoiled = bytearray(whole)
    struct.pack_into("<I", spoiled, 16 + 44, len(whole) - 3)
    seed("ligatures-outside-the-image", bytes(spoiled))
    spoiled = bytearray(whole)
    struct.pack_into("<I", spoiled, 16 + 44, len(whole) - 8 * count + 1)
    seed("ligatures-that-run-off-the-end", bytes(spoiled), asked=(0x61, 0x62, 0x63, 0x64))
    spoiled = bytearray(whole)
    spoiled[16 + 42] = 255
    seed("more-ligatures-than-fit", bytes(spoiled))
    # A list that lies after everything else of its face: at the image's end.
    spoiled = bytearray(whole)
    struct.pack_into("<I", spoiled, 16 + 44, len(whole))
    spoiled += whole[ligatures_at:ligatures_at + 8 * count]
    seed("ligatures-apart-from-its-face", bytes(spoiled), mended=True, asked=(0x61, 0x62, 0x63, 0x64))
    # And one that lies before everything else of its face: the second of
    # two faces receives the first face's list.
    two = bytearray(font_image(joined + [{"role": 1, "style": 0, "size": 20, "glyphs": letters, "ligatures": joins,
                                          "extras": extras}]))
    two[16 + 48 + 44:16 + 48 + 48] = two[16 + 44:16 + 48]
    seed("ligatures-before-its-face", bytes(two), asked=(0x61, 0x62, 0x63, 0x64))
    whole = font_image(one)
    seed("another-version", whole[:4] + b"\x03" + whole[5:])
    seed("the-version-before", whole[:4] + b"\x01" + whole[5:])
    seed("not-an-image", b"<svg/>" * 20)
    seed("nothing", b"")

    # Faces of outlines: their records after the faces', and their tables
    # and outlines at the image's end.
    def with_outlines(image: bytes, faces: list[dict]) -> bytes:
        count = struct.unpack_from("<H", image, 6)[0]
        records = 16 + count * 48
        moved = len(faces) * 36
        out = bytearray(image[:records] + bytes(moved) + image[records:])
        for face in range(count):
            for field in (16, 24, 28, 36, 44):
                at = 16 + face * 48 + field
                struct.pack_into("<I", out, at, struct.unpack_from("<I", out, at)[0] + moved)
        struct.pack_into("<H", out, 12, len(faces))
        for number, face in enumerate(faces):
            codes = sorted(face["glyphs"])
            ranges_at = len(out)
            ranges = []
            for index, code in enumerate(codes):
                if ranges and ranges[-1][0] + ranges[-1][1] == code:
                    ranges[-1][1] += 1
                else:
                    ranges.append([code, 1, index])
            for first, length, glyph in ranges:
                out += struct.pack("<III", first, length, glyph)
            glyphs_at = len(out)
            outlines = b""
            for code in codes:
                advance, outline = face["glyphs"][code]
                out += struct.pack("<HHI", advance, len(outline), len(outlines))
                outlines += outline
            outlines_at = len(out)
            out += outlines
            struct.pack_into("<BBHhhHHIIIIII", out, records + number * 36, face["role"], face["style"],
                             face.get("units", 1000), 800, 200, 700, 500, len(ranges), ranges_at, len(codes), glyphs_at,
                             outlines_at, len(outlines))
        struct.pack_into("<I", out, 8, len(out))
        return bytes(out)

    box = outline_bytes([[(0, 0, 0), (0, 700, 0), (500, 700, 0), (500, 0, 0)]])
    curved = outline_bytes([[(60, 0, 0), (60, 714, 0), (330, 714, 1), (560, 530, 0), (560, 400, 2), (440, 370, 2),
                             (350, 0, 0)]])
    capitals = {0x20: (250, b""), 0x61: (600, box), 0x62: (610, curved), 0xE9: (620, box + curved[:5])}
    outlined = with_outlines(whole, [{"role": 0, "style": 0, "glyphs": capitals},
                                     {"role": 1, "style": 3, "units": 2048, "glyphs": {0x2010: (300, box)}}])
    seed("with-outlines", outlined)
    seed("with-outlines-and-room-for-half", outlined, choices=2 | (3 << 2))
    seed("with-outlines-and-no-faces", with_outlines(font_image([]), [{"role": 2, "style": 1, "glyphs": capitals}]))
    seed("with-outlines-cut-short", outlined[:-20], mended=True)
    seed("with-more-outlines-than-there-are", outlined[:12] + b"\x05\x00" + outlined[14:])
    spoiled = bytearray(outlined)
    record = 16 + 48
    struct.pack_into("<H", spoiled, record + 2, 0)
    seed("with-outlines-of-no-units", bytes(spoiled))
    spoiled = bytearray(outlined)
    glyphs_at = struct.unpack_from("<I", outlined, record + 24)[0]
    struct.pack_into("<I", spoiled, glyphs_at + 8 + 4, 0xFFFFFF00)
    struct.pack_into("<H", spoiled, glyphs_at + 16 + 2, 0xFFFF)
    seed("with-an-outline-outside-its-face", bytes(spoiled))

    # Records of the faces' lines: after the records of faces and of faces
    # of outlines, with the header counting them and everything after them
    # moved along.
    def with_lines(image: bytes, lines: list[tuple[int, int, int, int]]) -> bytes:
        count, outlines = struct.unpack_from("<H", image, 6)[0], struct.unpack_from("<H", image, 12)[0]
        records = 16 + count * 48 + outlines * 36
        moved = len(lines) * 8
        out = bytearray(image[:records] + b"".join(struct.pack("<hHhH", *line) for line in lines) + image[records:])
        for face in range(count):
            for field in (16, 24, 28, 36, 44):
                at = 16 + face * 48 + field
                struct.pack_into("<I", out, at, struct.unpack_from("<I", out, at)[0] + moved)
        for face in range(outlines):
            for field in (16, 24, 28):
                at = 16 + count * 48 + face * 36 + field
                struct.pack_into("<I", out, at, struct.unpack_from("<I", out, at)[0] + moved)
        struct.pack_into("<H", out, 14, len(lines))
        struct.pack_into("<I", out, 8, len(out))
        return bytes(out)

    two_sizes = font_image([{"role": 1, "style": 1, "size": size, "glyphs": letters} for size in (16, 30)])
    lined = with_lines(two_sizes, [(-3, 2, 8, 2), (-40, 0, 300, 0)])
    seed("with-lines", lined)
    seed("with-lines-through-a-small-map", lined, choices=2 | (1 << 2))
    seed("with-lines-and-outlines", with_lines(outlined, [(-2, 1, 9, 2)]))
    seed("with-lines-for-fewer-faces", with_lines(two_sizes, [(-3, 2, 8, 2)]))
    seed("with-lines-cut-short", lined[:16 + 2 * 48 + 4], mended=True)


# ---- chapter_import: byte 0 (how a file is read, and how much memory the
# ---- parser and the rule table have, and the book's own language), byte 1
# ---- (where the document fails, and at which write storage fails), then
# ---- the book's files, a byte of zero between them: a path, a line end,
# ---- and the file's contents.

def import_page(body: str, html: str = "") -> str:
    return (f"<!DOCTYPE html PUBLIC '-//W3C//DTD XHTML 1.1//EN' 'xhtml11.dtd'>\n<html{html}><head><title>A page</title>"
            f"<link rel='stylesheet' href='book.css'/></head><body>{body}</body></html>")


# ---- mark_composer: byte 0 (a piece's length minus one, pieces of whole characters, how often to flush), then text ----

def mark_composer_seeds() -> None:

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


# ---- text_caser: byte 0 (the transform, the room of each call beyond the least), byte 1 (bytes passed), then text ----

def text_caser_seeds() -> None:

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


def chapter_import_seeds() -> None:
    sheet = ("p { margin: 0; text-indent: 1em } .f::first-letter { float: left; font-size: 3em; font-weight: bold }\n"
             ".r::first-letter { font-size: 2em } .d { float: left; font-size: 3em } .gone { display: none }\n"
             ".in { display: inline } .sc { font-variant: small-caps } .big { font-size: 1.5em }\n"
             "code { font-family: monospace } .c { text-align: center; width: 60%; margin: 1em auto }\n"
             ".pb { page-break-before: always }\n")

    def seed(name: str, body: str, choices: int = 0, failing: int = 0, html: str = " xml:lang='en'",
             sheets: str = sheet, document: str | None = None) -> None:
        files = {"text/chapter.xhtml": import_page(body, html) if document is None else document,
                 "text/book.css": sheets}
        book = b"\0".join(path.encode() + b"\n" + contents.encode() for path, contents in files.items())
        write("chapter_import", name, bytes([choices, failing]) + book)

    space = ("<p>  Runs  of \t white\n   space are <b>  one </b> space,<i> </i>set as <u>the first </u> <b>of them</b> "
             "is. </p><p>None<span> </span>at a line's end <br/>  or its start, <b> </b> nor at the block's <i>end </i> "
             "</p><p><br/>After an empty line.<br/><br/>Two line ends.<br/></p><div><br/></div><div> <br/> </div>"
             "<p>A soft hy&#173;phen, a no-break&#160;space and&nbsp;a named one, and&#32;a numbered space.</p>"
             "<p>&nbsp;</p><p>caf&eacute; &mdash; &ldquo;quoted&rdquo; &hellip; &amp; &lt;tag&gt; &nosuchname; &Eacute;</p>")
    written = ("<pre>\n  first line, indented\n    second\tline\n\n  after an empty one\n</pre><pre>one line</pre>"
               "<pre>  </pre><pre>\n\n</pre><pre>   <b>bold after held white space</b>  <i>and</i>\n</pre>"
               "<div><pre class='in'>  inline, as written  </pre> then  combined  <pre class='in'>  and  again</pre></div>"
               "<p>Before <pre class='in'>   x   </pre>   after, <pre class='in'>y</pre>   <pre class='in'>  z</pre></p>"
               "<pre>" + " " * 70 + "more than is held</pre><pre><br/>  after a line end</pre>"
               "<pre>  <img src='a.png' alt='p'/>  </pre><pre>a<span id='in-pre'>  </span>b</pre>"
               "<pre>   <div>in a block</div>   </pre>")
    ids = ("<h2 id='one'>Ids</h2><p id='p2'>An id <a id='a1'/>in a line, <span id='s1'>on a span</span>, "
           "<a name='named'>by a name</a>, <a id='both' name='not-this'>both</a>, <a id=''>none</a>, at the end"
           "<a id='at-end'/></p><a id='between'/><p class='gone' id='hidden'>Not shown <span id='in-hidden'>at all"
           "</span></p><p>After white space <b id='after-space'>here</b> and <span id='x1'/><span id='x2'/>two together."
           "</p><p id='" + "i" * 255 + "'>A long id.</p><p id='" + "j" * 256 + "'>One too long.</p>"
           "<p>A picture <img src='a.png' alt='a small picture'/> in a line, <img src='b.png'/> one with nothing said, "
           "<img class='gone' src='d.png' alt='hidden'/> one hidden.</p><div><img src='e.png' alt='ab" + "é" * 127 +
           "'/></div><div> <img src='f.png' alt='alone'/> </div><hr id='rule'/><i>Text in no block</i><a id='last'/>")
    set_as = ("<p>English, <span xml:lang='fr'>fran&ccedil;ais, <i xml:lang='la'>lingua latina</i>, encore</span>, "
              "<span lang='EN'>the book's own</span>, <span xml:lang='de'> </span>and "
              "<span xml:lang='el'>&epsilon;&lambda;&lambda;&eta;&nu;&iota;&kappa;&#940;</span>.</p>"
              "<p xml:lang='fr'>Tout en fran&ccedil;ais.</p><p>Plain, <b>bold, <i>bold italic,</i></b> "
              "<span class='sc'>small capitals</span>, x<sup>2</sup>, H<sub>2</sub>O, <span class='big'>bigger</span>, "
              "<code>code</code>, <u>under<b>lined</b></u>.</p><h2 class='big'>A <small>heading</small></h2>")
    capitals = ("<p class='f'>The first letter.</p><p class='f'>&ldquo;Quoted.</p><p class='f'>&ldquo;&lsquo;Two marks.</p>"
                "<p class='f'>&ldquo;&lsquo;&rsquo;Three.</p><p class='f'>1900.</p><p class='f'>&hellip;neither.</p>"
                "<p class='f'> <b> W</b>hite space.</p><p class='f'>&ldquo;<b>M</b>ark apart.</p>"
                "<p class='f'><img src='i.png' alt='I'/>A picture.</p><p class='f'><br/>A line end.</p>"
                "<p class='f' id='l'><a id='il'/>&ldquo;<a id='am'/>An id.</p><p class='f'>&Eacute;cole, &Omega;.</p>"
                "<p class='f'>&#1046;ivago.</p><p class='f'>&times; no.</p><p class='f'>I</p><p class='r'>Raised.</p>"
                "<div class='f'><p>The first block inside.</p><p>Not the second.</p></div>"
                "<p><span class='d'>T</span>he letter.</p><p><span class='d'>&ldquo;T</span>he mark.</p>"
                "<p><span class='d'>T </span>he space.</p><p><span class='d'>Th</span>e two.</p>"
                "<p><span class='d'>7</span> no.</p><p><span class='d'>&ldquo;</span>A mark.</p>"
                "<p><span class='d'></span>Nothing.</p><p><span class='d'><img src='j.png' alt='J'/></span>ust.</p>"
                "<p><img class='d' src='k.png' alt='K'/>Itself.</p><p><span class='d'><img src='l.png' alt='L'/>x</span>"
                "More.</p><p><span class='d'><img alt='" + "a" * 70 + "'/></span>Long.</p>"
                "<p><span class='d' id='od'>D<a id='id'/></span>ropped.</p><p><span class='d'>E<br/></span>Line end.</p>"
                "<p><span class='d'><b>&ldquo;</b>G</span>Apart.</p><div><span class='d'>H<p>A block inside.</p></span>"
                "</div><p><span class='d'>&#7842;</span> and <span class='d'>&#7944;</span>.</p>"
                # A floated block that holds one picture, before a paragraph that takes it as its drop cap and
                # before what does not.
                "<div class='d' id='fb'><img src='a.png' alt='A' id='fp'/></div><a id='be'/><p id='ta'>LICE.</p>"
                "<div class='d'> <img alt='&#8220;C'/> </div> <div>URIOUSER.</div>"
                "<div class='d'><img alt='&#8220;&#8216;&#8217;T'/></div><p>Three marks.</p>"
                "<div class='d'><img alt='Gryphon'/></div><p>A word.</p><div class='d'><img alt='B'/></div>"
                "<h3 id='ha'>A heading.</h3><div class='d'><img alt='E'/></div><p><img alt='x'/>A picture.</p>"
                "<div class='d'><img alt='G'/></div><p class='f'>A first letter.</p><div class='d'><img alt='I'/>"
                "</div><p class='d'>Floated.</p><div class='d'><img alt='J'/></div><table><tr><td>A cell.</td></tr>"
                "</table><div class='d'><a href='#l'><img alt='L'/></a></div><p>A link.</p>"
                "<div class='d'><img alt='O'/></div><div class='d'><img alt='P'/></div><p>NLY the second.</p>"
                "<div class='d'><img alt='R'/>x</div><p>Text beside it.</p><div class='d'><img alt='Z'/></div>")
    blocks = ("<h1>Heading</h1><p class='c'>Centred</p><ol start='4'><li>Four</li><li><p>Five</p><p>Again</p></li></ol>"
              "<ul><li>One<ul><li>Inside</li></ul></li></ul><blockquote><p>Quoted</p></blockquote><hr/>"
              "<table><tr><th>Head</th><td>Cell <p>and a paragraph</p></td></tr></table><p dir='rtl'>Right to left</p>"
              "<div class='pb'><p>On a new page</p></div><div style='float: right'>Floated</div>"
              "<h3>Kept with the next</h3><p class='gone'>Nothing</p><p hidden=''>Nor this</p>"
              "<p>Before <span class='gone'> hidden </span> after.</p>"
              "<hr>Inside <b id='in-rule'>a rule</b><br/><img alt='r'/> </hr>")

    # Styles that a sheet removes from text: from every paragraph, where
    # removing them changes nothing, and from text that an element made
    # bold, slanted or raised.
    is_not = ("<p>Plain, <b class='n'>not bold</b>, <i class='n'>not italic</i>, x<sup class='l'>2</sup>, "
              "<b>and bold all the same</b>.</p><h2 class='n'>Nor a heading</h2><p class='f n'>Nor a first letter.</p>"
              "<p style='font-weight: 400'>Nor by <b style='font-style: inherit'>its own</b> style.</p>")
    not_sheet = (sheet + "p, .n { font-weight: normal; font-style: normal; font-variant: normal }\n"
                 ".l { vertical-align: baseline } .n::first-letter { font-weight: 300 }\n")

    pictures = ("<p>x<img src='a.png'/><img src='../pictures/b.jpg'/><img src='/c%20d.svg#part'/><img src='e.gif?x'/>"
                "<img src='https://example.com/a.png'/><img src='data:image/png;base64,AA'/><img src=''/><img/></p>"
                "<p>x<img width='300' height='200.5'/><img width='50%' height=' 12px '/><img width='12PX' height='.25'/>"
                "<img width='auto' height='1e3'/><img width='99999999' height='2.0625%'/><img class='c' width='7'/>"
                "<img style='width: 10em; height: 3em' width='1' height='2'/></p>"
                "<p>x<svg><image href='a.png'/><image xlink:href='b.png' width='600' height='800'/>"
                "<svg:image svg:href='a.png'/><IMAGE href='a.png'/><image/></svg></p>"
                "<div><img src='a.png' alt='alone'/></div><div> <a id='b'/> <b><img src='a.png'/></b> <a id='a'/> </div>"
                "<figure><img src='a.png'/><figcaption>A caption</figcaption></figure><pre><img src='a.png'/></pre>"
                "<p><img src='a.png'/>, text</p><p><img src='a.png'/><a id='m'/>g</p><p><img src='a.png'/><br/></p>"
                "<p><img src='a.png'/><img src='a.png'/></p><h2><img src='a.png'/></h2><ul><li><img src='a.png'/></li></ul>"
                "<pre>  <img src='a.png'/></pre><p class='f'><img src='a.png'/></p>"
                "<p><span class='d'><img src='a.png'/></span></p><div><img src='a.png'/><span class='gone'>x</span></div>")

    # A picture that is alone on a line of a paragraph or a heading is a
    # block of its own: where the line is first, between others and last,
    # with ids and links around the picture, and where something shares the
    # line or the block is of another kind, which leaves the picture in its
    # line.
    on_lines = ("<h2 class='pb' id='h'><a id='i'/><img src='a.png' alt='a headpiece'/><br/><br/>A TITLE</h2>"
                "<h3><img src='a.png'/> A caption<br/>NOT ALONE</h3><h3> <img src='a.png'/> <br/> </h3>"
                "<p class='c'>Before.<br/><a id='j'/> <img src='a.png'/> <a id='k'/> <br/><a id='l'/>After.</p>"
                "<p>Text, then<br/><img src='a.png'/></p><p><img src='a.png'/><br/><img/><br/><img src='a.png'/><br/>"
                "<a id='m'/></p><p><br/><img src='a.png'/><br/>x</p><p class='pl'>One\n<img src='a.png'/>\nTwo</p>"
                "<p>One<br/><img src='a.png'/> and text<br/><img src='a.png'/><img src='a.png'/><br/>x <img/><br/>x"
                "<br/><i><img src='a.png'/></i></p><p>In a link<br/><a href='#h'><img src='a.png'/></a><br/>stays.</p>"
                "<p><a href='#h'><img src='a.png'/></a><br/>After.</p><p><a href='#h'><img src='a.png'/><br/>On.</a></p>"
                "<p>Opens after<br/><img src='a.png'/><a href='#h'><br/>and holds this.</a></p>"
                "<p><img src='a.png'/><br/><a href='#h'></a><a id='n'/></p><p class='f'>First<br/><img/><br/>x</p>"
                "<p><span class='d'>F</span>loated<br/><img src='a.png'/><br/>on.</p><p class='f'><img/><br/>x</p>"
                "<ul><li>An item<br/><img src='a.png'/><br/>stays.</li></ul><table><tr><td><p>A cell<br/><img/><br/>"
                "stays.</p></td></tr></table><pre>As written\n<img src='a.png'/>\nstays.<br/><img/><br/>  goes.</pre>"
                "<div class='d'><img src='a.png' alt='A'/></div><p>FTER a capital<br/><img src='a.png'/><br/>on.</p>"
                "<div class='d'><img src='a.png' alt='S'/><br/></div><p>A line end beside it.</p>")

    links = ("<p>See <a href='notes.xhtml#n1'>a note</a>, <a href='#one'>this one</a>, <a href='https://example.com/'>"
             "out</a>, <a href='../other.xhtml'>another</a>, <a href=''>none</a>, <a href=' #x '>spaced</a>.</p>"
             "<p>a<a epub:type='noteref' href='#n1'>1</a> b<a role='doc-noteref' href='#n2'>2</a> c<sup><a href='#n3'>"
             "3</a></sup> <a href='#x'>outer <a href='#y'>inner</a> on</a> <a href='#x'></a></p>"
             "<a href='#one'><p>Around blocks.</p><p>The second.</p></a>"
             "<div><a href='#p'><img src='a.png' alt='alone'/></a></div><p>In a line <a href='#q'><img src='a.png'/>"
             "</a>.</p><p class='f'><a href='#c'>The</a> letter.</p><p class='f'>&ldquo;<a href='#c'>T</a>he mark.</p>"
             "<p class='f'><a href='#c'>&ldquo;</a><a href='#d'>A</a>nother.</p><p><span class='d'><a href='#e'>A</a>"
             "</span>nd.</p><p><a href='#" + "p" * 256 + "'>too long</a> <a href='#" + "p" * 255 + "'>kept</a></p>"
             "<aside epub:type='footnote' id='n1'><p>The note.</p><p>Its second paragraph.</p></aside>"
             "<ol epub:type='endnotes'><li epub:type='endnote footnote' id='n2'><p>An endnote.</p></li></ol>"
             "<div role='doc-footnote' id='n3'>A note by its role.</div>")

    seed("white-space-and-names", space)
    seed("links", links)
    seed("a-link-around-many-blocks", "<a href='#" + "n" * 255 + "'>" + "<hr/>a" * 1200 + "</a>")
    seed("pictures", pictures)
    seed("pictures-a-byte-at-a-time", pictures, choices=3)
    seed("pictures-alone-on-a-line", on_lines, sheets=sheet + ".pl { white-space: pre-line }\n")
    seed("pictures-alone-on-a-line-a-byte-at-a-time", on_lines, choices=3,
         sheets=sheet + ".pl { white-space: pre-line }\n")
    seed("as-written", written)
    seed("as-css-says", "<p class='pw'>  kept  as\nwritten  </p><pre class='n'>  collapsed\n  again </pre>"
         "<p class='nw'>no  wrap\nhere</p><address>\n\n  Line  one, \n  line two.\n\n  After an empty line.\n"
         "</address><p class='pl'>a <i>\n</i> b<span class='n'>\nc</span>\n<b class='pw'> d </b><br/>\ne</p>"
         "<div class='pl'>\n<p>\ninside\n</p>\n</div>",
         sheets=sheet + ".pw { white-space: pre-wrap } .pl { white-space: pre-line } .n { white-space: normal }\n"
         ".nw { white-space: nowrap } address { white-space: pre-line }\n")
    seed("moved-up-and-down", "<p>x<sup>2</sup> H<sub>2</sub>O<sup><a href='#n1'>1</a></sup> <span class='u'>up "
         "<span class='d'>back <i class='d'>down</i></span></span> <sub class='u'>back</sub></p>"
         "<p class='u'><span class='u'>a block is not moved</span></p>",
         sheets=sheet + "sub, sup { vertical-align: baseline; position: relative } sup { top: -0.5em }\n"
         "sub { bottom: -0.25em } .u { position: relative; top: -2px } .d { position: relative; bottom: -10% ; "
         "top: 0.2em }\n")
    seed("cased", "<p class='u'>stra\u00dfe <span class='n'>as written</span> \u01c6 \u0390</p>"
         "<p class='l'>\u0391\u03a3 HELLO \u0130</p><p class='c'>don't jean-paul 3rd (hello) <i>wor</i>ld two<br/>"
         "lines <span class='g'>hidden </span>x<span class='n'> no</span>t</p><p class='c f'>first letter</p>",
         sheets=sheet + ".u { text-transform: uppercase } .l { text-transform: lowercase } .g { display: none }\n"
         ".c { text-transform: capitalize } .n { text-transform: none } .f::first-letter { float: left }\n")
    seed("letters-apart", "<p class='s'>one <i>two</i> <span class='n'>three</span> <span class='t'>four</span></p>"
         "<h1>A heading</h1><p class='s f'>first letter</p><p class='w'>thought</p>"
         "<p class='s'>* &#160; * <i>&#8226;</i><br/>&#8212; * word *</p><h1>&#10086; I &#10086;</h1>"
         "<p class='s'>&#8220;* quoted</p><p class='s'><a href='#n1'>* note</a></p><pre class='s'>* *\n - a</pre><p class='s'>#1</p>",
         sheets=sheet + ".s { letter-spacing: 0.2em } .n { letter-spacing: normal } .t { letter-spacing: -1px }\n"
         "h1 { font-size: 2em; letter-spacing: 0.12em } .w { letter-spacing: 4em }\n"
         ".f::first-letter { float: left; font-size: 3em; letter-spacing: 0.1em }\n")
    seed("ids-and-pictures", ids)
    seed("how-text-is-set", set_as, choices=1 << 6)
    seed("what-text-is-not", is_not, sheets=not_sheet)
    seed("capitals", capitals)
    seed("blocks", blocks)
    seed("nested-and-empty-items-and-places-to-break",
         "<ol><li><ul><li><ol><li><ul><li><ol><li>Five deep</li></ol></li></ul></li></ol></li></ul></li><li></li>"
         "<li> <span></span> </li><li><hr/></li><hr style='display: list-item'/><li style='list-style-type: none'/>"
         "</ol><div dir='rtl'><ul><li><ol><li>Right to left</li></ol></li></ul></div>"
         "<p>A long<wbr/>word<wbr/>with places<wbr>to</wbr> break.</p><p>Pick <select><option>one</option>"
         "<optgroup label='more'><option>two</option></optgroup></select> now.</p>")
    seed("tables", "<table><td>Outside a row</td><thead><tr><th colspan='2'>Two wide</th><th rowspan='3'>High</th></tr>"
         "</thead><tbody><tr><td rowspan='2'>Two high<p>A paragraph</p></td><td>Beside</td></tr><tr><td colspan='x'>"
         "No number<td>in a cell</td></td></tr></tbody><tr><td><table><tr><td>Inner</td></tr></table>After</td></tr>"
         "</table>" + "<table><tr><td>Deep" * 6 + "</td></tr></table>" * 6 +
         "<table><tr><td colspan='64'>Wide</td><td rowspan='2'>Past</td></tr><tr><td>Below</td></tr></table>")
    rules_sheet = ("hr.space { border: none; height: 2em } hr.break { border: none; border-top: 1px solid; width: 25%; "
                   "margin: 1em auto } hr.under { border-style: none none solid } hr.zero { border-width: 0 } "
                   "hr.same { border: inherit } .boxed { border-bottom: 2px dotted } HR.caps { border-top: thick }\n")
    rules = ("<p>Before.</p><hr/><hr class='space'/><hr class='break'/><hr class='under'/><hr class='zero'/>"
             "<hr class='same'/><p class='boxed'>A box.</p><HR class='caps'/><div class='boxed'><hr/></div><p>After.</p>")
    seed("rules-as-lines-and-as-space", rules, sheets=rules_sheet)
    # Quotations in several languages, nested across blocks, emptied, shown
    # with no marks, and around a first letter, a picture and a line end.
    quoting = (sheet + ".o::before { content: open-quote } .c::after { content: close-quote } .n { quotes: none }\n"
               ".a { quotes: auto } .e q::before, .e q::after { content: '' } q.no::before { content: no-open-quote }\n")
    quotations = ("<p>He said <q>go <q>now</q></q>.</p><p xml:lang='fr'><q>Oui <q lang='de-CH'>ja <q>nein</q></q></q></p>"
                  "<p xml:lang='ja'><q>A</q></p><div class='o'><p>Opens</p></div><p class='c'>closes</p>"
                  "<p class='c'>closes nothing</p><p class='n'><q>none <span class='a'><q>auto</q></span></q></p>"
                  "<p class='e'>&ldquo;<q>emptied</q>&rdquo;</p><p class='f'><q>Quoted first letter.</q></p>"
                  "<p><q><img src='a.png'/><br/></q><q/><q class='gone'>x</q><q class='no'>y</q></p>"
                  "<p>" + "<q>" * 40 + "deep" + "</q>" * 40 + "</p>")
    seed("quotations", quotations, sheets=quoting)
    seed("quotations-a-byte-at-a-time", quotations, choices=3, sheets=quoting)
    seed("empty-quotations-as-close-as-they-come", "<p>" + "<q/>" * 600 + "</p>", sheets=quoting)
    seed("a-byte-at-a-time", space + capitals[:1200], choices=3)
    seed("seven-bytes-at-a-time", written + set_as, choices=2 | (2 << 6))
    seed("three-hundred-bytes-at-a-time", ids, choices=1 | (3 << 6))
    seed("a-parser-with-little-memory", ids, choices=3 << 2)
    seed("a-table-with-room-for-little", capitals, choices=2 << 4)
    seed("a-table-with-room-for-next-to-nothing", capitals, choices=3 << 4)
    seed("a-document-that-fails-in-its-head", space, failing=4)
    seed("a-document-that-fails-part-way", space, failing=30)
    seed("storage-that-fails-at-once", blocks, failing=1 << 6)
    seed("storage-that-fails-at-its-third-write", "<p>Words of a paragraph, and more of them.</p>" * 200, failing=2 << 6)
    seed("storage-that-fails-at-its-ninth-write", "<hr/>a" * 1500, failing=3 << 6)
    seed("blocks-as-close-as-they-come", "<div class='c pb'>" + "<hr/>a" * 1200 + "</div>")
    seed("a-long-paragraph", "<p>" + "words and more words — " * 300 + "</p><pre>" + "as written  \n" * 300 + "</pre>")
    seed("deeper-than-is-kept", "<p>" + "<span>" * 40 + "deep" + "</span>" * 40 + "</p>")
    seed("many-languages", "".join(f"<p xml:lang='l{n}'>Language {n}.</p>" for n in range(20)))
    seed("not-xml-part-way", "<p id='a'>The first.</p><p>The second, <b>and  <<< no more")
    # A reversed list, which the importer reads the document a second time to
    # number; and one in a document that is not XML part way.
    reversed_list = ("<p id='a'>Before <a href='#a'>a link</a> and <img src='a.png' alt='a picture'/>.</p>"
                     "<ol reversed=''><li>Three</li><li value='7'>Seven</li><li>Six<ol reversed=''><li>Own</li></ol>"
                     "</li></ol><ol reversed='reversed' start='1'><li>One</li><li>Zero</li></ol><p>After</p>")
    seed("a-reversed-list", reversed_list)
    seed("a-reversed-list-seven-bytes-at-a-time", reversed_list, choices=2)
    seed("a-reversed-list-and-not-xml-part-way", "<ol reversed=''><li>Two</li><li>One</li></ol><p>And <<< no more")
    # Drawings, of which the importer writes only the pictures.
    seed("drawings", "<p>Before <svg><desc>What it shows</desc><text>A <tspan>label</tspan></text><g>"
                     "<image href='a.png' alt='a'/></g></svg> after.</p><div><svg><path d='M 0 0 L 1 1'/></svg></div>"
                     "<div><svg>\n<image xlink:href='b.png'/>\n</svg></div><pre><svg>  <text>t</text><br/><hr/></svg>"
                     "as written</pre>")
    seed("not-xml-at-all", "", document="This is not XML at all. <")
    seed("nothing-in-it", " <div> <p></p> </div> ")
    seed("no-sheet", "", document="<html><body><p>Text <b>here</b>.</p></body></html>")
    seed("its-own-style", "", document="<html><head><style>p { text-align: center } b { display: block }</style></head>"
                                       "<body><p>One <b>two</b> three</p></body></html>")
    write("chapter_import", "nothing", b"")
    write("chapter_import", "no-document", bytes([0, 0]) + b"book.css\np { margin: 0 }")


# ---- outline ----

def outline_seeds() -> None:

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


# In this order: some make their target's seeds from an earlier target's.
MAKERS = (
    font_seeds, outline_seeds, inflate_seeds, zip_seeds, xml_seeds, package_seeds, toc_seeds, region_heap_seeds,
    hyphenator_seeds, css_seeds, svg_sheet_seeds, css_rules_seeds, document_sheets_seeds, chapter_import_seeds,
    mark_composer_seeds, text_caser_seeds, svg_tags_seeds, svg_values_seeds, svg_path_seeds, svg_seeds,
    paragraph_seeds, face_measure_seeds, face_setting_seeds, line_placer_seeds, list_marker_seeds, png_seeds,
    gif_seeds, jpeg_seeds, picture_size_seeds, scale_seeds, picture_cache_seeds, picture_maker_seeds, bundle_seeds,
    book_bundle_seeds, place_file_seeds, settings_file_seeds, segment_seeds, chapter_pager_seeds,
)


def differences(folder: Path, names_only: set[str]) -> list[str]:
    """How the kept seeds differ from the ones made, one line for each seed, or for the targets in `names_only`
    only how their names differ."""
    found = []
    kept = {path.relative_to(folder).as_posix(): path for path in folder.glob("*/seed-*")}
    for target, seeds in sorted(SEEDS.items()):
        for name, data in sorted(seeds.items()):
            path = kept.pop(f"{target}/seed-{name}", None)
            if path is None:
                found.append(f"{target}/seed-{name} is missing")
            elif target not in names_only and path.read_bytes() != data:
                found.append(f"{target}/seed-{name} has other bytes")
    found += [f"{name} is no longer made" for name in sorted(kept)]
    return found


def main() -> int:
    global usesZlib
    parser = argparse.ArgumentParser(description="Writes the seed inputs of the fuzz targets.")
    parser.add_argument("--check", action="store_true", help="write nothing, and fail if the kept seeds are not these")
    parser.add_argument("--inputs", type=Path, default=INPUTS, help="the folder of the kept inputs")
    options = parser.parse_args()
    other_zlib = sample_streams() != SAMPLE
    for make in MAKERS:
        usesZlib = False
        make()
    not_compared = COMPRESSED if other_zlib else set()
    if other_zlib:
        print(f"This Python's zlib ({zlib.ZLIB_RUNTIME_VERSION}) does not compress as the one that the kept seeds were "
              f"made with. {'Compared only by name' if options.check else 'Not written'}: {', '.join(sorted(not_compared))}.")
    if options.check:
        found = differences(options.inputs, not_compared)
        if found:
            print(f"The kept seeds in {options.inputs} are not the ones that tests/fuzz/make_seeds.py makes. Run it, and "
                  "commit what it writes:", file=sys.stderr)
            for line in found:
                print(f"  {line}", file=sys.stderr)
            return 1
        print(f"{sum(map(len, SEEDS.values()))} seeds of {len(SEEDS)} targets are as tests/fuzz/make_seeds.py makes them.")
        return 0
    for old in options.inputs.glob("*/seed-*"):
        if old.parent.name not in not_compared:
            old.unlink()
    for target, seeds in sorted(SEEDS.items()):
        if target in not_compared:
            continue
        directory = options.inputs / target
        directory.mkdir(parents=True, exist_ok=True)
        for name, data in seeds.items():
            (directory / f"seed-{name}").write_bytes(data)
        print(f"{target}: {len(seeds)} seeds, {sum(map(len, seeds.values()))} bytes")
    # A target whose seeds were not written leaves the kept ones out of date.
    return 1 if not_compared else 0


if __name__ == "__main__":
    sys.exit(main())
