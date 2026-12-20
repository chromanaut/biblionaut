"""A checksum repair flag, then the file for chapter zero of a one-chapter book."""

import struct
import zlib

from .registry import declared, write

VERSION = declared("reader/include/reader/page_index.h", "kPageIndexFormat")


def sector(body: bytes) -> bytes:
    body = body.ljust(508, b"\0")
    return body + struct.pack("<I", zlib.crc32(body))


def make() -> None:
    directory = sector(b"BNPD" + struct.pack("<HHII", VERSION, 0, 1, 1024)) + bytes(512)
    for name, pages, apart in (("dense", 3, 1), ("sparse", 5762, 8)):
        starts = b"".join(struct.pack("<I", i << 14) for i in range(0, pages, apart))
        record = bytearray()
        for part, at in enumerate(range(0, len(starts), 480)):
            header = b"BNPC" + struct.pack("<HHIIIIHH", VERSION, part, 1024, 7, 11, 16000, 0, pages)
            record += sector(header + starts[at:at + 480])
        write("page_index", name, b"\x01" + directory + record)
    write("page_index", "truncated", b"\x00" + directory + record[:-1])
