"""Pack the A4 touch program into twelve numbered pages for the I2C port."""

import struct
import sys
from pathlib import Path


def pack(code: bytes) -> bytes:
    if not 0 < len(code) <= 12 * 128 or len(code) % 4:
        raise ValueError("expected whole SPARC words fitting in twelve pages")
    # SPARC instructions are big-endian. The port takes each word low byte first.
    pages = struct.iter_unpack(">32I", code.ljust(12 * 128, b"\0"))
    return b"".join(struct.pack("<B32I", number, *words) for number, words in enumerate(pages))


if __name__ == "__main__":
    source, target = map(Path, sys.argv[1:])
    target.write_bytes(pack(source.read_bytes()))
