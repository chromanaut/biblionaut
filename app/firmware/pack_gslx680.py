"""Packs the A4's touch program into numbered pages for the controller's I2C port.

usage: pack_gslx680.py CODE OUT
"""

import struct
import sys
from pathlib import Path

PAGES = 22


def pack(code: bytes) -> bytes:
    if not 0 < len(code) <= PAGES * 128 or len(code) % 4:
        raise ValueError("expected whole SPARC words fitting in 22 pages")
    # SPARC instructions are big-endian, and the port expects each word with its
    # low byte first.
    pages = struct.iter_unpack(">32I", code.ljust(PAGES * 128, b"\0"))
    return b"".join(struct.pack("<B32I", number, *words) for number, words in enumerate(pages))


if __name__ == "__main__":
    source, target = map(Path, sys.argv[1:])
    target.write_bytes(pack(source.read_bytes()))
