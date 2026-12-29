"""A second reader of a book's bundle (epub/bundle.h), and a second reading of what a new bundle of a book should hold.

`read_bundle` reads a bundle's bytes at the offsets that the format defines,
and `book_says` reads the book with Python's zipfile and ElementTree. Neither
shares any code with the firmware's (epub/book_bundle.h).
"""

from __future__ import annotations

import posixpath
import struct
import xml.etree.ElementTree as ET
import zipfile
import zlib
from pathlib import Path
from urllib.parse import unquote, urlsplit

from support import expect

from .package import entry_name, first_entries, folded, kind_of_file, local, package_lines, tidy

PAGE = 4096
# The version of the format this reads.
FORMAT = 11
# A file's kind, as a bundle stores it: the number that the package reader assigns it.
KIND_NUMBERS = {"other": 0, "xhtml": 1, "css": 2, "ncx": 3, "jpeg": 4, "png": 5, "gif": 6, "svg": 7, "font": 8}
KIND_NAMES = {number: name for name, number in KIND_NUMBERS.items()}
PICTURES = ("jpeg", "png", "gif", "svg")
IN_RUN, PRESENT, COVER = 1, 2, 4
CONTENTS_NOT_WHOLE, PACKAGE_CUT_SHORT = 1, 2
NO_CHAPTER = 0xFFFF


def cut(text: str, most: int) -> bytes:
    """Text as the package reader keeps it: no more than `most` bytes, cut at a character boundary."""
    data = text.encode("utf-8")
    if len(data) <= most:
        return data
    at = most
    while at > 0 and (data[at] & 0xC0) == 0x80:
        at -= 1
    return data[:at].rstrip(b" ")


def printable(text: bytes) -> str:
    """A name as bn-bundle prints it: control characters and the backslash as their numbers."""
    return b"".join(b"\\x%02X" % byte if byte < 0x20 or byte == 0x5C else bytes([byte])
                    for byte in text).decode("utf-8", "replace")


# ---- A bundle, read at the offsets that the format defines ----

def read_bundle(data: bytes) -> dict:
    """What a new bundle's bytes hold. Raises Failure where they are not laid out as a new bundle's are."""
    expect(len(data) >= PAGE and data[:4] == b"BNBK", "the file does not begin as a bundle's header does")
    version, text_rules, importer = struct.unpack_from("<HHH", data, 4)
    expect(version == FORMAT, f"the format's version is {version}")
    expect(struct.unpack_from("<I", data, 4092)[0] == zlib.crc32(data[:4092]), "the header page fails its checksum")
    epub_bytes, epub_written, epub_directory, package = struct.unpack_from("<IIII", data, 12)
    documents, pictures, contents, amiss = struct.unpack_from("<HHHH", data, 28)
    slot_at, slot_bytes, data_begin = struct.unpack_from("<III", data, 36)
    made_by = data[108:140].split(b"\0", 1)[0]
    expect(not any(data[140:4092]), "the header page has nonzero bytes after its fields")

    tables = []
    at = PAGE
    for number in range(5):
        offset, length, checksum = struct.unpack_from("<III", data, 48 + 12 * number)
        expect(offset == at, f"table {number} is at {offset}, and the one before ends at {at}")
        expect(zlib.crc32(data[offset:offset + length]) == checksum, f"table {number} fails its checksum")
        tables.append(data[offset:offset + length])
        at += length
    expect(slot_at == at + (-at % PAGE), f"the slots are at {slot_at}, and the tables end at {at}")
    expect(not any(data[at:slot_at]), "nonzero bytes lie between the tables and the slots")
    used = 24 + 88 * documents
    expect(slot_bytes == used + (-used % PAGE), f"a slot is {slot_bytes} bytes for {documents} documents")
    expect(data_begin == slot_at + 2 * slot_bytes == len(data), "the file does not end where its slots do")
    for slot, sequence in ((0, 2), (1, 1)):
        begin = slot_at + slot * slot_bytes
        expect(data[begin:begin + 4] == b"BNSL", f"slot {slot} does not begin as a slot does")
        expect(struct.unpack_from("<IIIHH", data, begin + 4) == (sequence, used, data_begin, documents, 88),
               f"slot {slot}'s head is {struct.unpack_from('<IIIHH', data, begin + 4)}")
        expect(not any(data[begin + 20:begin + used - 4]), f"slot {slot} has a chapter that is imported")
        expect(struct.unpack_from("<I", data, begin + used - 4)[0] == zlib.crc32(data[begin:begin + used - 4]),
               f"slot {slot} fails its checksum")
        expect(not any(data[begin + used:begin + slot_bytes]), f"slot {slot} has nonzero bytes after the part it uses")

    strings = []
    at = 0
    while at < len(tables[0]):
        length = struct.unpack_from("<H", tables[0], at)[0]
        strings.append(tables[0][at + 2:at + 2 + length])
        at += 2 + length
    expect(len(strings) == 4 and at == len(tables[0]), f"the strings are {strings!r}")

    def files(table: bytes, count: int, what: str) -> list[tuple]:
        expect(len(table) == 24 * count, f"the table of {what} is {len(table)} bytes for {count}")
        return [struct.unpack_from("<IIIIHHHBB", table, 24 * number) for number in range(count)]

    entries = []
    at = 0
    while at < len(tables[3]):
        depth, fragment, chapter, label = struct.unpack_from("<BBHH", tables[3], at)
        entries.append((depth, None if chapter == NO_CHAPTER else chapter, tables[3][at + 6:at + 6 + fragment],
                        tables[3][at + 6 + fragment:at + 6 + fragment + label]))
        at += 6 + fragment + label
    expect(len(entries) == contents and at == len(tables[3]),
           f"the contents are {len(entries)} entries in {len(tables[3])} bytes, and the header states {contents}")
    return {"text_rules": text_rules, "importer": importer, "made_by": made_by, "epub_bytes": epub_bytes,
            "epub_written": epub_written, "epub_directory": epub_directory, "package": package, "amiss": amiss,
            "strings": strings, "spine": files(tables[1], documents, "the spine"),
            "pictures": files(tables[2], pictures, "the pictures"), "contents": entries, "slot_bytes": slot_bytes,
            "data_begin": data_begin, "paths": tables[4]}


# ---- The book, read by Python ----

def path_hash(path: bytes) -> bytes:
    """The hash of a path, folded(), as the paths table holds it: FNV-1a of 64 bits, folded to 48, low byte first."""
    value = 0xCBF29CE484222325
    for byte in path:
        value = (value ^ byte) * 0x100000001B3 & 0xFFFFFFFFFFFFFFFF
    return ((value ^ value >> 48) & 0xFFFFFFFFFFFF).to_bytes(6, "little")


def directory_checksum(path: Path) -> int:
    """The CRC-32 of the ZIP file's directory, at the position that its end record gives."""
    data = path.read_bytes()
    end = data.rfind(b"PK\x05\x06")
    length, offset = struct.unpack_from("<II", data, end + 12)
    return zlib.crc32(data[offset:offset + length])


def book_says(path: Path) -> dict:
    """What a bundle of the book at `path` should hold, except its contents."""
    with zipfile.ZipFile(path) as archive:
        # The first entry of each name, in any case of ASCII letters, as the package reader finds a book's files.
        names = first_entries(archive)
        container = ET.fromstring(archive.read(names[folded("META-INF/container.xml")]))
        package_path = next(e.get("full-path") for e in container.iter() if local(e.tag) == "rootfile")
        parser = ET.XMLParser()
        parser.entity["nbsp"] = " "
        parser.feed(archive.read(names[folded(package_path)]))
        package = parser.close()
    base = posixpath.dirname(package_path)

    def full(href: str) -> str:
        file = unquote(urlsplit(href).path)
        return posixpath.normpath(file.lstrip("/") if file.startswith("/") else posixpath.join(base, file))

    def record(file: str | None, kind_number: int, flags: int) -> tuple:
        info = names.get(folded(file)) if file is not None else None
        if info is None:
            return (0, 0, 0, 0, 0, 0, 0, kind_number, flags)
        return (info.header_offset, info.compress_size, info.file_size, info.CRC, info.compress_type, info.flag_bits,
                len(folded(entry_name(info))), kind_number, flags | PRESENT)

    metadata = next(e for e in package if local(e.tag) == "metadata")

    def first(tag: str) -> str:
        return next((tidy(e) for e in metadata.iter() if local(e.tag).lower() == tag and tidy(e)), "")

    # The identifier that the package names as its unique identifier, if
    # that is not empty; otherwise the first identifier that is not empty.
    identifiers = [e for e in metadata.iter() if local(e.tag).lower() == "identifier"]
    unique = package.get("unique-identifier")
    identifier = next((tidy(e) for e in identifiers if unique and e.get("id") == unique and tidy(e)), "") or \
        next((tidy(e) for e in identifiers if tidy(e)), "")

    items = [e for e in package.iter() if local(e.tag) == "item" and e.get("href") and not urlsplit(e.get("href")).scheme]
    by_id: dict[str, ET.Element] = {}
    for item in items:
        if item.get("id"):
            by_id.setdefault(item.get("id"), item)
    cover = next((e for e in items if "cover-image" in (e.get("properties") or "").split()), None)
    if cover is None:
        meta = next((e for e in metadata.iter() if local(e.tag) == "meta" and e.get("name") == "cover"
                     and e.get("content")), None)
        named = by_id.get(meta.get("content")) if meta is not None else None
        if named is not None and kind_of_file(named) in PICTURES:
            cover = named

    spine = []
    # The paths table: each document's path, except that a file that the spine
    # lists again has the first document's there; each picture's; and a bit for
    # each document, set for one that is not linear.
    document_paths: list[bytes] = []
    listed: list[ET.Element] = []
    aside = 0
    for reference in next(e for e in package if local(e.tag) == "spine"):
        if local(reference.tag) == "itemref" and reference.get("idref") in by_id:
            item = by_id[reference.get("idref")]
            again = any(item is before for before in listed)
            document_paths.append(document_paths[0] if again else path_hash(folded(full(item.get("href")))))
            aside |= (reference.get("linear") == "no") << len(listed)
            listed.append(item)
            spine.append(record(full(item.get("href")), KIND_NUMBERS[kind_of_file(item)],
                                0 if reference.get("linear") == "no" else IN_RUN))
    # A picture has its file if it is the first of the manifest's pictures
    # with that path, in any case of ASCII letters, and the EPUB has the file.
    pictures = []
    picture_paths: list[bytes] = []
    seen = set()
    # Each picture's index by its path, folded(): the first, for one listed twice.
    numbers: dict[bytes, int] = {}
    picture_files: dict[int, tuple[str, str]] = {}  # The file and kind of each picture that the EPUB has.
    for item in items:
        if kind_of_file(item) not in PICTURES:
            continue
        file = folded(full(item.get("href")))
        picture_paths.append(path_hash(file))
        numbers.setdefault(file, len(pictures))
        if file in seen or file not in names:
            pictures.append(record(None, 0, 0))
        else:
            picture_files[len(pictures)] = (entry_name(names[file]), kind_of_file(item))
            pictures.append(record(full(item.get("href")), KIND_NUMBERS[kind_of_file(item)],
                                   COVER if item is cover else 0))
        seen.add(file)
    lines = package_lines(path)
    return {"strings": [cut(first("title"), 256), cut(first("creator"), 128), cut(first("language"), 16),
                        cut(identifier, 128)],
            "spine": spine, "pictures": pictures, "picture_numbers": numbers, "picture_files": picture_files,
            "paths": b"".join(document_paths + picture_paths) + aside.to_bytes((len(spine) + 7) // 8, "little"),
            "epub_bytes": path.stat().st_size,
            "epub_directory": directory_checksum(path),
            "package": int(next(line for line in lines if line.startswith("checksum: ")).split()[1], 16),
            "package_cut_short": False}


def info_lines(bundle: dict) -> list[str]:
    """What `bn-bundle info` should print of a bundle read as read_bundle() reads one."""
    def place(file: tuple) -> str:
        return f"{file[0]} {file[2]} {file[3]:08x}" if file[8] & PRESENT else "?"

    amiss = [what for bit, what in ((CONTENTS_NOT_WHOLE, "contents not whole"), (PACKAGE_CUT_SHORT, "package cut short"))
             if bundle["amiss"] & bit]
    lines = [f"format: {FORMAT}", f"text rules: {bundle['text_rules']}", f"importer: {bundle['importer']}",
             f"made by: {printable(bundle['made_by']) or '-'}",
             f"epub: {bundle['epub_bytes']} bytes, written {bundle['epub_written']}, "
             f"directory {bundle['epub_directory']:08x}",
             f"package: {bundle['package']:08x}", f"amiss: {', '.join(amiss) or '-'}"]
    lines += [f"{name}: {printable(text) or '-'}"
              for name, text in zip(("title", "author", "language", "identifier"), bundle["strings"])]
    lines.append(f"spine: {len(bundle['spine'])}")
    lines += [f"{'+' if file[8] & IN_RUN else '-'} {KIND_NAMES.get(file[7], 'unknown')} {place(file)}"
              for file in bundle["spine"]]
    lines.append(f"pictures: {len(bundle['pictures'])}")
    lines += [f"{KIND_NAMES.get(file[7], 'unknown')} {place(file)}{' cover' if file[8] & COVER else ''}"
              if file[8] & PRESENT else "?" for file in bundle["pictures"]]
    lines.append(f"contents: {len(bundle['contents'])}")
    lines += [f"{depth}\t{'-' if chapter is None else chapter}\t{printable(fragment) or '-'}\t{printable(label)}"
              for depth, chapter, fragment, label in bundle["contents"]]
    lines += [f"slot: sequence 2, {bundle['slot_bytes']} bytes, segments from {bundle['data_begin']} to "
              f"{bundle['data_begin']}",
              f"chapters: {len(bundle['spine'])} not imported, 0 whole, 0 cut short, 0 no document, 0 refused, "
              "0 started",
              "tables: ok ok ok ok ok"]
    return lines
