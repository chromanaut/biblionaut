#!/usr/bin/env python3
"""Writes the copyright notices and license texts that go with a firmware.

A firmware holds other people's code: ESP-IDF, the parts that ESP-IDF
bundles, the C and C++ libraries, and the data and panel tables that
THIRD_PARTY.md lists. Most of their licenses require that whoever
distributes the firmware passes on their notices. The firmware build runs
this script last, and it writes all of them into one text file beside the
firmware.

The script reads what the build linked, not what the project believes it
linked:

  1. The linker's map names each object file that the firmware or its
     bootloader holds something of.
  2. The build's compile_commands.json names the source of each object, and
     its .ninja_deps names each header that the source includes.
  3. Each source and header names its copyright holders.

PARTS, below, lists each project, the files that belong to it, the holders
it accounts for, and where its license text is. The script fails if a file
of ESP-IDF's or of this repository names a holder that no part of PARTS
accounts for, or if the firmware links a library, or a file of a downloaded
component, that no part covers. So a new version of ESP-IDF, a new driver or
a file copied into the repository cannot add someone's code without its
notice. The script also fails if it reads no linked object from a map:
every program links some, so the map is then in a form that it cannot read.

The About list in the book viewer's menu shows a license text too
(settings/about.h). A device has a narrow page, and the desktop build has no
ESP-IDF to read a text from, so third_party/licenses/about keeps each text
in the form that a device shows: one paragraph to a line. The script makes
that form from the text that PARTS names (--shown), and every run fails
while a kept text is not what the build's files give. So a license that
changes in a new version of ESP-IDF fails the build until someone has read
the change.

Usage: tools/firmware-notices.py [--out FILE] [--shown] [--shown-in FOLDER] [BUILD]
  BUILD is the firmware's build directory (default: app/firmware/build).
  --out names the file to write (default: BUILD/biblionaut-notices.txt).
  --shown writes the texts that a device shows, from this build's files,
  and no notices.
  --shown-in names their folder (default: third_party/licenses/about).

Prints the parts it found. Exits 1 if a linked file has no notice, if a
text that a device shows is not what the build's files give, or if the
script cannot read the build or a license text.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import struct
import sys
import textwrap
from dataclasses import dataclass
from fnmatch import fnmatchcase
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
LICENSES = ROOT / "third_party" / "licenses"
# The texts that a device shows, each as `NAME.txt`.
SHOWN = LICENSES / "about"

# A file's notices are in the comments at its start.
HEAD_BYTES = 8192


@dataclass(frozen=True)
class Whole:
    """A license text that is a whole file."""

    path: str
    # Its name among the texts that a device shows (third_party/licenses/about),
    # which settings/src/about.cpp lists for its project. A text in `licenses:`
    # has its file's name there, and any other text without a name is not
    # shown.
    shown_as: str = ""


@dataclass(frozen=True)
class Comment:
    """A license text that is a comment in a source file: the first one that contains `holding`."""

    path: str
    holding: str
    shown_as: str = ""


@dataclass(frozen=True)
class Excerpt:
    """The paragraphs of a license file that begin with each of `starts`, in that order: what a device shows of a
    text that is too long for it."""

    path: str
    starts: tuple[str, ...]
    shown_as: str


@dataclass(frozen=True)
class Part:
    """A project that a firmware holds something of."""

    # Part of the heading of its entry in THIRD_PARTY.md; a test compares the two.
    entry: str
    license: str
    # The files that belong to it, as patterns in which `*` also matches `/`.
    # A path begins with the folder it is in: `idf:`, `toolchain:`, `build:`
    # or `biblionaut:`.
    files: tuple[str, ...]
    # Where its license text is. `licenses:` is third_party/licenses.
    texts: tuple[Whole | Comment, ...]
    # The copyright holders that it accounts for, as regular expressions. The
    # script reads them for ESP-IDF and what it bundles, and for Biblionaut:
    # each other project comes whole, with license texts that cover all of
    # its files.
    holders: tuple[str, ...] = ()
    note: str = ""
    # What a device shows of texts that are too long for it.
    excerpts: tuple[Excerpt, ...] = ()


APACHE = Whole("idf:LICENSE", shown_as="apache-2.0")

# A file belongs to the first part that covers it and that accounts for its
# holders. So ESP-IDF, which covers everything in its folder, comes after the
# parts that it bundles, and picolibc after GCC, whose headers are in a
# folder of picolibc's. A file of our own belongs to every part that covers
# it.
PARTS = (
    Part(
        entry="FreeRTOS",
        license="MIT License",
        files=("idf:components/freertos/*",),
        texts=(Comment("idf:components/freertos/FreeRTOS-Kernel/tasks.c", "Permission is hereby granted", shown_as="freertos"),),
        holders=("Amazon",),
    ),
    Part(
        entry="FatFs",
        license="FatFs License",
        files=("idf:components/fatfs/src/*", "idf:components/fatfs/port/*", "build:*/ff.c"),
        texts=(Comment("idf:components/fatfs/src/ff.c", "FatFs module is an open source software", shown_as="fatfs"),),
        holders=("ChaN",),
    ),
    Part(
        entry="TLSF",
        license="BSD 3-Clause License",
        files=("idf:components/heap/*",),
        texts=(Whole("licenses:tlsf.txt"),),
        holders=("Matthew Conte",),
    ),
    Part(
        entry="Mbed TLS",
        license="Apache License 2.0",
        files=("idf:components/mbedtls/*",),
        texts=(APACHE,),
        holders=("Mbed TLS Contributors",),
        note="Offered under the Apache License 2.0 or the GNU General Public License. Biblionaut uses it under the Apache License 2.0.",
    ),
    Part(
        entry="OpenBSD's SD card driver",
        license="ISC License",
        files=("idf:components/sdmmc/*",),
        texts=(Comment("idf:components/sdmmc/sdmmc_common.c", "Permission to use, copy, modify", shown_as="openbsd-sdmmc"),),
        holders=("Uwe Stuehler",),
    ),
    Part(
        entry="UBSan runtime",
        license="BSD 2-Clause License",
        files=("idf:components/esp_system/ubsan.c",),
        texts=(Comment("idf:components/esp_system/ubsan.c", "Redistribution and use", shown_as="ubsan"),),
        holders=("Linaro",),
    ),
    Part(
        entry="RISC-V headers",
        license="BSD 3-Clause License",
        files=("idf:components/riscv/*",),
        texts=(
            Comment("idf:components/riscv/include/riscv/csr.h", "Redistribution and use", shown_as="riscv-csr"),
            Comment("idf:components/riscv/include/riscv/encoding.h", "Redistribution and use", shown_as="riscv-encoding"),
        ),
        holders=("Regents of the University of California", "libfemto"),
    ),
    Part(
        entry="Xtensa support code",
        license="MIT License",
        files=(
            "idf:components/xtensa/*",
            "idf:components/freertos/*/xtensa/*",
            "idf:components/esp_rom/patches/esp_rom_longjmp.S",
        ),
        texts=(
            Comment("idf:components/xtensa/xtensa_context.S", "Permission is hereby granted", shown_as="xtensa-context"),
            Comment(
                "idf:components/xtensa/esp32s3/include/xtensa/config/core-isa.h", "Permission is hereby granted", shown_as="xtensa-core-isa"
            ),
        ),
        holders=("Cadence", "Tensilica"),
    ),
    Part(
        entry="GCC's runtime libraries",
        license="GPL 3.0 with the GCC Runtime Library Exception",
        files=("toolchain:*/libstdc++.a", "toolchain:*/libgcc.a", "toolchain:*/crt*.o", "toolchain:*/include/c++/*", "toolchain:*lib/gcc/*"),
        texts=(
            Whole("toolchain:share/licenses/gcc/COPYING.RUNTIME", shown_as="gcc-runtime-exception"),
            Comment("toolchain:*/include/c++/*/bits/stl_algo.h", "Hewlett-Packard", shown_as="libstdcxx"),
        ),
        note="The exception lets a program that GCC compiled hold these libraries and be distributed under any terms.",
    ),
    Part(
        entry="picolibc",
        license="BSD licenses and others",
        files=("toolchain:*/libc.a", "toolchain:*/libm.a", "toolchain:*/include/*", "idf:components/esp_libc/*"),
        texts=(
            Whole("toolchain:share/licenses/picolibc/COPYING.picolibc"),
            Whole("toolchain:share/licenses/picolibc/COPYING.NEWLIB"),
        ),
        holders=("Red Hat", "SiFive"),
        note="picolibc is made from newlib and from AVR Libc. The first text lists the terms of each file, and the second is newlib's own.",
        # The first text is 237 KB. A device shows who picolibc and newlib are by,
        # and the terms of both, which have the same words.
        excerpts=(
            Excerpt(
                "toolchain:share/licenses/picolibc/COPYING.picolibc",
                starts=("Format:", "Files: *\n", "License: BSD3-1\n", "License: Default-1\n"),
                shown_as="picolibc",
            ),
        ),
    ),
    Part(
        entry="ESP-IDF",
        license="Apache License 2.0",
        files=("idf:*",),
        texts=(APACHE,),
        # Espressif took one Xtensa header from Zephyr, which is Intel's under
        # the same license. Another header credits the text of a standard.
        holders=("Espressif", "Intel Corporation", "The Open Group"),
    ),
    Part(
        entry="Expat",
        license="MIT License",
        files=("build:_deps/expat-src/*",),
        texts=(Whole("build:_deps/expat-src/COPYING", shown_as="expat"),),
    ),
    Part(
        entry="HarfBuzz",
        license="Old MIT License",
        files=("build:_deps/harfbuzz-src/*",),
        texts=(Whole("build:_deps/harfbuzz-src/COPYING", shown_as="harfbuzz"),),
    ),
    Part(
        entry="SheenBidi",
        license="Apache License 2.0",
        files=("build:_deps/sheenbidi-src/*",),
        texts=(Whole("build:_deps/sheenbidi-src/LICENSE", shown_as="sheenbidi"),),
        note="Copyright 2014-2025 Muhammad Tayyab Akram.",
    ),
    Part(
        entry="FreeType",
        license="FreeType License",
        files=("build:_deps/freetype-src/*",),
        texts=(Whole("build:_deps/freetype-src/docs/FTL.TXT", shown_as="freetype"),),
        note="Portions of this software are copyright The FreeType Project (https://freetype.org). All rights reserved.",
    ),
    Part(
        entry="TeX's hyphenation patterns for American English",
        license="Free to copy and change with its notice",
        files=("biblionaut:third_party/hyph-en-us/american_english.cpp",),
        texts=(Whole("licenses:hyph-en-us.txt"),),
    ),
    Part(
        entry="The Unicode Character Database",
        license="Unicode License v3",
        files=("biblionaut:third_party/unicode/*.cpp", "biblionaut:epub/src/quote_marks.cpp"),
        texts=(Whole("licenses:unicode.txt"),),
        note="Also covers values from the Unicode Common Locale Data Repository. Copyright © 2001–2026 Unicode, Inc.",
    ),
    Part(
        entry="OpenX4 E-Paper Community SDK",
        license="MIT License",
        files=("biblionaut:hw/parts/ssd1677.cpp", "biblionaut:hw/x4/*.cpp", "biblionaut:hw/x3/waveforms.h", "biblionaut:hw/xteink/input.cpp"),
        texts=(Whole("licenses:openx4-sdk.txt"),),
    ),
    Part(
        entry="papyrix-reader",
        license="MIT License",
        files=("biblionaut:hw/x3/waveforms.h",),
        texts=(Whole("licenses:papyrix-reader.txt"),),
    ),
    Part(
        entry="FreeInk",
        license="MIT License",
        files=(
            "biblionaut:hw/eegoreada4/*.cpp",
            "biblionaut:hw/metalio4/*.cpp",
            "biblionaut:hw/x3/*.cpp",
            "biblionaut:hw/x4/power.cpp",
            "biblionaut:hw/papers3/power.cpp",
        ),
        texts=(Whole("licenses:freeink.txt"),),
    ),
    Part(
        entry="Metalio's firmware for the E-Ink 4 Plus",
        license="MIT License",
        files=("biblionaut:hw/metalio4plus/*.cpp", "biblionaut:hw/metalio4/power.cpp"),
        texts=(Whole("licenses:metalio4plus.txt"),),
    ),
    Part(
        entry="Metalio's firmware for the E-Ink 4,",
        license="MIT License",
        files=("biblionaut:hw/metalio4/*.cpp",),
        texts=(Whole("licenses:metalio4.txt"),),
    ),
)

# Biblionaut itself comes first in the notices, whatever is linked.
OWN = Part(entry="Biblionaut", license="MIT License", files=(), texts=(Whole("biblionaut:LICENSE"),), holders=("chromanaut",))

# Where ESP-IDF's component manager puts the components that it downloads.
DOWNLOADED = "biblionaut:app/firmware/managed_components/"

# `0xADDRESS 0xSIZE FILE`, where FILE is an object or a library's member.
# The linker gives address 0 to what the firmware does not hold, such as
# debugging information.
LINKED = re.compile(r"^\s.*?0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+([^\s*]+?)(?:\(([^()\s*]+)\))?$", re.MULTILINE)
SPDX_HOLDER = re.compile(r"SPDX-File(?:CopyrightText|Contributor):\s*(.+)")
HOLDER = re.compile(r"copyright\s*(?:\(c\)|©|(?=\d{4})|(?=the\s))\s*(.*)", re.IGNORECASE)
YEARS = re.compile(r"^(?:\(c\)\s*)?((?:\d{4}\s*(?:[-–,]\s*)?)*)(?:by\s+)?(.*)$", re.IGNORECASE)
# A comment of `//` lines goes on over blank lines, which some licenses have
# between their paragraphs.
COMMENT = re.compile(r"/\*.*?\*/|(?:^[ \t]*//[^\n]*\n(?:[ \t]*\n)*)+", re.DOTALL | re.MULTILINE)
# What begins a line that is not the rest of the line before it: an item of a
# list, a copyright line, a field ("Name: value"), or an address.
BEGINS = re.compile(r"(?:\d+\.|\([a-z0-9]{1,3}\)|[-*•])(?:\s|$)|copyright\s*(?:\(c\)|©|\d{4})|https?://|[a-z][\w-]*:(?:\s|$)", re.IGNORECASE)
# A line that only separates two parts of a text. A copyright file in Debian's
# format has a lone "." for an empty line.
RULE = re.compile(r"[-=_*#~]{3,}|\.")


class Failed(Exception):
    """What stops the script, described in a sentence."""


class Build:
    """A firmware's build directory, and the folders that its files are in."""

    def __init__(self, folder: Path) -> None:
        self.folder = folder.resolve()
        about = self.folder / "project_description.json"
        try:
            described = json.loads(about.read_text(encoding="utf-8"))
            idf, compiler, project = (Path(described[name]) for name in ("idf_path", "c_compiler", "project_path"))
        except (OSError, ValueError, KeyError) as error:
            raise Failed(f"there is no firmware build in {folder}: {about.name} cannot be read. Build one first (tools/idf build).") from error
        # The build is in the repository's folder, and so may ESP-IDF be: the
        # first folder that holds a file names it.
        self.roots = {
            "build": self.folder,
            "idf": idf.resolve(),
            "toolchain": compiler.resolve().parent.parent,
            "biblionaut": project.resolve().parent.parent,
            "licenses": LICENSES,
        }
        for root, path in self.roots.items():
            if not path.is_dir():
                raise Failed(f"the build's {root} is gone from {path}. Build the firmware again.")
        self.app = described.get("app_elf", "biblionaut.elf").removesuffix(".elf")

    def name(self, path: Path) -> str:
        """A file's path as PARTS writes it, or its full path if it is in none of the folders."""
        for root, folder in self.roots.items():
            if path.is_relative_to(folder):
                return f"{root}:{path.relative_to(folder).as_posix()}"
        return str(path)

    def find(self, name: str) -> Path:
        """The file that PARTS names."""
        root, _, path = name.partition(":")
        found = sorted(self.roots[root].glob(path)) if "*" in path else [self.roots[root] / path]
        if not found or not found[0].is_file():
            raise Failed(f"there is no license text at {name} ({self.roots[root]}).")
        return found[0]


def read(path: Path) -> str:
    try:
        return path.read_text(encoding="utf-8", errors="replace")
    except OSError as error:
        raise Failed(f"{path} cannot be read ({error.strerror}).") from error


def full(build: Path, name: str) -> str:
    """A path as each file of the build may name it, in full or from the build's folder, in one form: in full, with `/`
    between its folders on every system."""
    return Path(os.path.normpath(build / name)).as_posix()


def linked_objects(link_map: Path) -> set[tuple[str, str]]:
    """The objects that a program holds something of, as (library, member) or (object, "")."""
    _, found, placed = read(link_map).partition("Linker script and memory map")
    if not found:
        raise Failed(f"{link_map} is not a linker map.")
    objects = {(match[3], match[4] or "") for match in LINKED.finditer(placed) if int(match[1], 16) and int(match[2], 16)}
    objects = {(file, member) for file, member in objects if member or file.endswith((".o", ".obj"))}
    if not objects:
        raise Failed(f"{link_map} names no object that is linked, in a form that this script can read.")
    return objects


def compiled_sources(build: Path) -> dict[str, Path]:
    """The source of each object that the build compiles."""
    commands = build / "compile_commands.json"
    try:
        entries = json.loads(read(commands))
        return {
            full(build, entry.get("output") or re.search(r" -o (\S+)", entry["command"])[1]): Path(entry["directory"], entry["file"])
            for entry in entries
        }
    except (ValueError, KeyError, TypeError) as error:
        raise Failed(f"{commands} is not a list of compile commands.") from error


def included_files(build: Path) -> dict[str, list[str]]:
    """The files that each object was compiled from, from Ninja's log of them (.ninja_deps, version 4).

    The script reads the log itself: `ninja -t deps` may rewrite the log,
    and the build that runs this script is still writing it.
    """
    log = build / ".ninja_deps"
    try:
        data = log.read_bytes()
    except OSError as error:
        raise Failed(f"{log} cannot be read ({error.strerror}).") from error
    if data[:16] != b"# ninjadeps\n" + struct.pack("<I", 4):
        raise Failed(f"{log} is not Ninja's log of dependencies in version 4, which this script reads.")
    paths: list[str] = []
    files: dict[str, list[str]] = {}
    at = 16
    while at + 4 <= len(data):
        (size,) = struct.unpack_from("<I", data, at)
        at += 4
        is_files, size = size >> 31, size & 0x7FFFFFFF
        if at + size > len(data):
            break  # Ninja has not finished writing this record.
        if is_files:
            # The object, when it was built (two numbers), and its files.
            numbers = struct.unpack_from(f"<{size // 4}I", data, at)
            files[full(build, paths[numbers[0]])] = [paths[number] for number in numbers[3:]]
        else:
            # A path, padded to a multiple of four bytes, and a check.
            paths.append(data[at : at + size - 4].rstrip(b"\0").decode("utf-8", errors="replace"))
        at += size
    return files


def linked_files(build: Path, program: str) -> set[Path]:
    """The sources and headers of what a program links, and each library that the build did not compile."""
    sources = compiled_sources(build)
    includes = included_files(build)
    by_name: dict[str, list[str]] = {}
    for output in sources:
        by_name.setdefault(output.rsplit("/", 1)[-1], []).append(output)
    files: set[Path] = set()
    for file, member in linked_objects(build / f"{program}.map"):
        library = full(build, file)
        folder, _, name = library.rpartition("/")
        outputs = by_name.get(member or name, []) if library.startswith(f"{build.as_posix()}/") else []
        # Two libraries may each have an object of this name. CMake compiles
        # a library's objects in the folder that holds the library.
        outputs = [output for output in outputs if output.startswith(f"{folder}/")] or outputs
        if not outputs:
            files.add(Path(library).resolve())
        for output in outputs:
            if output not in includes:
                raise Failed(f"{build / '.ninja_deps'} does not list the headers of {output}, which was linked.")
            files.add(sources[output].resolve())
            files.update((build / header).resolve() for header in includes[output])
    return files


def holders(path: Path) -> set[str]:
    """The copyright holders that a file names at its start, each with its years."""
    try:
        with path.open("rb") as file:
            head = file.read(HEAD_BYTES).decode("utf-8", errors="replace")
    except OSError as error:
        raise Failed(f"{path} was linked, and cannot be read ({error.strerror}). Build the firmware again.") from error
    found = set(SPDX_HOLDER.findall(head)) | set(HOLDER.findall(head))
    return {text for text in (re.sub(r"\s*\*/.*$", "", line).strip(" \t\r*.\";") for line in found) if YEARS.match(text)[2]}


def covers(part: Part, name: str) -> bool:
    return any(fnmatchcase(name, pattern) for pattern in part.files)


def sort_files(build: Build, files: set[Path]) -> tuple[dict[str, set[str]], list[str]]:
    """The holders of each linked part, by the part's entry, and what no part accounts for."""
    parts: dict[str, set[str]] = {}
    unknown: list[str] = []
    for path in sorted(files):
        name = build.name(path)
        root = name.partition(":")[0]
        covering = [part for part in PARTS if covers(part, name)]
        if root == "biblionaut":
            # Our own file, which may hold the values of several projects, or
            # someone else's file in our folders, which needs a part.
            for part in covering:
                parts.setdefault(part.entry, set())
            if covering:
                continue
            if name.startswith(DOWNLOADED) or path.suffix == ".a":
                unknown.append(f"{name} belongs to no project")
                continue
            others = [holder for holder in sorted(holders(path)) if not any(re.search(known, holder) for known in OWN.holders)]
            unknown.extend(f"{name} is copyright {holder}" for holder in others)
        elif root == "build" and not covering and not name.startswith("build:_deps/"):
            continue  # The build made it from files that are listed themselves.
        elif root == "idf" and path.suffix != ".a":
            named = holders(path)
            for holder in named:
                part = next((one for one in covering if any(re.search(known, holder) for known in one.holders)), None)
                if part is None:
                    unknown.append(f"{name} is copyright {holder}")
                else:
                    parts.setdefault(part.entry, set()).add(holder)
            if not named:
                parts.setdefault(covering[0].entry, set())
        elif covering and covering[0].files != ("idf:*",):
            parts.setdefault(covering[0].entry, set())
        else:
            unknown.append(f"{name} belongs to no project")
    return parts, unknown


def merge_years(lines: set[str]) -> list[str]:
    """One line for each holder, from its first year to its last."""
    years: dict[str, set[int]] = {}
    for line in lines:
        match = YEARS.match(line)
        years.setdefault(match[2].strip(), set()).update(int(year) for year in re.findall(r"\d{4}", match[1]))
    merged = []
    for holder, when in sorted(years.items()):
        span = "" if not when else f"{min(when)} " if len(when) == 1 else f"{min(when)}-{max(when)} "
        merged.append(f"Copyright (c) {span}{holder}")
    return merged


def text_of(build: Build, text: Whole | Comment) -> str:
    """A license text, without the marks of the comment that it is in."""
    path = build.find(text.path)
    content = read(path)
    if isinstance(text, Whole):
        return content.replace("\r\n", "\n").strip("\n")
    for comment in COMMENT.findall(content):
        if text.holding in comment:
            if comment.startswith("/*"):
                # FatFs begins its lines with `/`, where others have `*` or nothing.
                first, *rest = [re.sub(r"^\s*[*/](?=\s|$) ?", "", line) for line in comment[2:-2].splitlines()]
            else:
                first, *rest = [re.sub(r"^\s*// ?", "", line) for line in comment.splitlines()]
            # Lines that only frame the comment.
            lines = ["" if re.fullmatch(r"[-*/\s]*", line) else line.rstrip(" /") for line in rest]
            first = "" if re.fullmatch(r"[-*/\s]*", first) else first.strip()
            return f"{first}\n{textwrap.dedent(chr(10).join(lines))}".strip("\n")
    raise Failed(f"{text.path} has no comment that holds “{text.holding}”: its license text has moved or changed.")


def excerpt_of(build: Build, excerpt: Excerpt) -> str:
    """The paragraphs of a license file that an excerpt names, as a text with an empty line between two of them."""
    content = read(build.find(excerpt.path)).replace("\r\n", "\n")
    blocks = [block.strip("\n") + "\n" for block in re.split(r"\n[ \t]*\n", content)]
    chosen = []
    for start in excerpt.starts:
        block = next((one for one in blocks if one.startswith(start)), None)
        if block is None:
            raise Failed(f"{excerpt.path} has no paragraph that begins with “{start.strip()}”: its license text has moved or changed.")
        # Debian's format gives the name of a license on a line of its own and
        # indents each line of its text by a space.
        first, *rest = block.rstrip("\n").split("\n")
        chosen.append("\n".join([first, *([""] if first.startswith("License:") and rest else []), *(line.removeprefix(" ") for line in rest)]))
    return "\n\n".join(chosen)


def shown_form(text: str) -> str:
    """A license text as a device shows it: each paragraph on one line, and one empty line between two parts.

    A license file breaks its lines at about 75 characters, and a device's
    page has room for about half as many, so the device breaks the lines
    itself. Whether a line goes on with the one before it is a guess, from
    the same signs that a person reads: an empty line, how a line begins,
    how far in it begins, and whether the line before it was full. People
    break lines by hand, so a line counts as full if it is seven tenths as
    long as the longest of its part, or if the next word would not have
    fitted on it. A line that begins with a small letter goes on too.
    """
    paragraphs: list[str] = []
    block: list[str] = []

    def end_block() -> None:
        # How long a full line of the block is. A line of one word, such as an
        # address, may be longer than any line of prose.
        full = max((len(line) for line in block if len(line.split()) > 1), default=0)
        first_indent = 0
        for at, line in enumerate(block):
            indent = len(line) - len(line.lstrip())
            words = line.split()
            before = block[at - 1] if at else ""
            if at == 0 or BEGINS.match(line.lstrip()):
                goes_on = False
            elif indent > first_indent:
                goes_on = True  # The rest of an item of a list, or of a field.
            else:
                goes_on = words[0][0].islower() or 10 * len(before) >= 7 * full or len(before) + 1 + len(words[0]) > full
            if goes_on:
                paragraphs[-1] += " " + " ".join(words)
            else:
                paragraphs.append(" ".join(words))
                first_indent = indent
        block.clear()

    for line in text.replace("\r\n", "\n").expandtabs().split("\n"):
        line = line.rstrip()
        if not line.strip() or RULE.fullmatch(line.strip()):
            if block:
                end_block()
                paragraphs.append("")
        else:
            block.append(line)
    end_block()
    while paragraphs and not paragraphs[-1]:
        paragraphs.pop()
    return "\n".join(paragraphs) + "\n"


def from_root(path: Path) -> str:
    """A path as a message gives it: from the repository's folder, if it is in it."""
    path = path.resolve()
    return path.relative_to(ROOT).as_posix() if path.is_relative_to(ROOT) else str(path)


def shown_name(text: Whole | Comment | Excerpt) -> str:
    """The name of a text among those that a device shows, or nothing if no device shows it."""
    if text.shown_as:
        return text.shown_as
    root, _, path = text.path.partition(":")
    return Path(path).stem if root == "licenses" else ""


def shown_texts() -> dict[str, Whole | Comment | Excerpt]:
    """Each text that a device shows, by its name."""
    texts: dict[str, Whole | Comment | Excerpt] = {}
    for part in PARTS:
        for text in (*part.texts, *part.excerpts):
            name = shown_name(text)
            if name and texts.setdefault(name, text) != text:
                raise Failed(f"PARTS names two different texts {name}.")
    return texts


def shown_from(build: Build, text: Whole | Comment | Excerpt) -> str:
    return shown_form(excerpt_of(build, text) if isinstance(text, Excerpt) else text_of(build, text))


def available_texts(build: Build):
    # Optional libraries are only downloaded for builds that use them.
    # The notices still require the original text of every linked library.
    for name, text in shown_texts().items():
        if name in ("freetype", "harfbuzz", "sheenbidi") and not (build.folder / "_deps" / f"{name}-src").is_dir():
            continue
        yield name, text


def write_shown(build: Build, folder: Path) -> list[str]:
    """Writes each text that a device shows, from the build's files. Returns the names of those that changed."""
    folder.mkdir(parents=True, exist_ok=True)
    changed = []
    for name, text in available_texts(build):
        kept = folder / f"{name}.txt"
        now = shown_from(build, text)
        if not kept.is_file() or kept.read_text(encoding="utf-8") != now:
            kept.write_text(now, encoding="utf-8", newline="\n")
            changed.append(name)
    return changed


def check_shown(build: Build, folder: Path) -> None:
    """Fails if a text that a device shows is not what the build's files give."""
    for name, text in available_texts(build):
        kept = folder / f"{name}.txt"
        if not kept.is_file() or kept.read_text(encoding="utf-8") != shown_from(build, text):
            raise Failed(
                f"{from_root(kept)} is not what {text.path} gives: the license text is new or has changed, or the way that this "
                f"script writes it has. Run tools/firmware-notices.py --shown {from_root(build.folder)}, read what changed, and "
                "commit the result."
            )


def write_notices(build: Build, linked: dict[str, set[str]]) -> str:
    """The notices of the parts that are linked, in the order of PARTS."""
    listed = [OWN]
    for part in PARTS:
        if part.entry in linked and part.entry not in (one.entry for one in listed):
            listed.append(part)
    # ESP-IDF comes before the parts that it bundles.
    listed.sort(key=lambda part: (part.entry != OWN.entry, part.entry != "ESP-IDF"))
    title = "Notices for the software in this firmware"
    lines = [title, "=" * len(title), ""]
    lines += ["This firmware is Biblionaut. It includes software, data and tables from the", "projects below. Each has its own copyright and license.", ""]
    lines += [f"  {number:>2}. {part.entry.rstrip(',')}: {part.license}" for number, part in enumerate(listed, start=1)]
    printed: dict[str, int] = {}
    for number, part in enumerate(listed, start=1):
        heading = f"{number}. {part.entry.rstrip(',')}"
        lines += ["", "", "-" * 78, heading, part.license, ""]
        if part.note:
            lines += [*textwrap.wrap(part.note, 78), ""]
        if linked.get(part.entry):
            lines += [*merge_years(linked[part.entry]), ""]
        for text in part.texts:
            body = text_of(build, text)
            if body in printed:
                lines += [f"The text of this license is under {printed[body]}, above.", ""]
            else:
                printed[body] = number
                lines += [body, ""]
        lines.pop()
    return "\n".join(lines) + "\n"


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description="Writes the copyright notices and license texts that go with a firmware.")
    parser.add_argument("build", nargs="?", type=Path, default=ROOT / "app" / "firmware" / "build", help="the firmware's build directory")
    parser.add_argument("--out", type=Path, help="the file to write (default: biblionaut-notices.txt in the build directory)")
    parser.add_argument("--shown", action="store_true", help="write the texts that a device shows from this build's files, and no notices")
    parser.add_argument("--shown-in", type=Path, default=SHOWN, help="the folder of the texts that a device shows")
    args = parser.parse_args(argv[1:])
    try:
        build = Build(args.build)
        if args.shown:
            changed = write_shown(build, args.shown_in)
            print(f"{from_root(args.shown_in)}: {len(dict(available_texts(build)))} texts, {len(changed)} written" + (f": {', '.join(changed)}" if changed else ""))
            return 0
        files = linked_files(build.folder, build.app) | linked_files(build.folder / "bootloader", "bootloader")
        linked, unknown = sort_files(build, files)
        if unknown:
            print("error: the firmware links files whose license no part of PARTS in tools/firmware-notices.py accounts for:", file=sys.stderr)
            print("\n".join(f"  {line}" for line in unknown), file=sys.stderr)
            print("Read the license of each, and add its project there and to THIRD_PARTY.md.", file=sys.stderr)
            return 1
        notices = write_notices(build, linked)
        check_shown(build, args.shown_in)
    except Failed as error:
        print(f"error: {error}", file=sys.stderr)
        return 1
    out = args.out or build.folder / "biblionaut-notices.txt"
    out.write_text(notices, encoding="utf-8")
    print(f"{out.name}: the notices of {len(linked) + 1} projects, {len(notices.encode())} bytes")
    return 0


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8", newline="\n")
    sys.stderr.reconfigure(encoding="utf-8", newline="\n")
    sys.exit(main(sys.argv))
