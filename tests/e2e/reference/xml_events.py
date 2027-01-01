"""Parses a document with Python's expat, and writes what it finds in the lines
that bn-xml prints.

Python's expat is a separate build of the library. Its version, its
configuration, and the code that calls it all differ from those of the
firmware's XML parser (epub/xml.h).
"""

from __future__ import annotations

import zlib
from xml.parsers import expat

ESCAPES = str.maketrans({"\\": "\\\\", "\n": "\\n", "\t": "\\t", "\r": "\\r"})


def expat_events(data: bytes) -> tuple[bool, list[str]]:
    """Returns whether Python's expat finds a document well formed, and the
    lines that bn-xml should print for it."""
    lines: list[str] = []
    text: list[str] = []

    def flush() -> None:
        if text:
            lines.append("-" + "".join(text).translate(ESCAPES))
            text.clear()

    def start(name: str, attributes: list[str]) -> None:
        flush()
        lines.append("(" + name)
        for at in range(0, len(attributes), 2):
            lines.append("A" + attributes[at] + " " + attributes[at + 1].translate(ESCAPES))

    def end(name: str) -> None:
        flush()
        lines.append(")" + name)

    def skipped(name: str, is_parameter_entity: int) -> None:
        if not is_parameter_entity:
            flush()
            lines.append("&" + name)

    parser = expat.ParserCreate()
    parser.ordered_attributes = True
    parser.StartElementHandler = start
    parser.EndElementHandler = end
    parser.CharacterDataHandler = text.append
    parser.SkippedEntityHandler = skipped
    try:
        parser.Parse(data, True)
        well_formed = True
    except expat.ExpatError:
        well_formed = False
    flush()
    return well_formed, lines


def checksum(lines: list[str]) -> int:
    crc = 0
    for line in lines:
        crc = zlib.crc32((line + "\n").encode("utf-8"), crc)
    return crc
