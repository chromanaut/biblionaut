#!/usr/bin/env python3
"""Writes the copyright notices and license texts that go with a firmware.

A firmware contains other people's code, such as ESP-IDF and the C and C++
libraries. Most of their licenses require anyone who distributes the firmware
to include their notices. The firmware build runs this script last, and the
script writes the notices into one text file beside the firmware.

The script finds the linked code in the build itself:

  1. The linker's map names each object file that the firmware or its
     bootloader contains a part of.
  2. The build's compile_commands.json names the source of each object, and
     its .ninja_deps names each header that the source includes.
  3. Each source and header names its copyright holders.

PARTS, below, lists the projects, with the files, the copyright holders, and
the license texts of each. The script fails if linked code belongs to no
project there, so nobody can add someone's code without its notice.

The About list in the library's settings shows license texts too
(settings/about.h). third_party/licenses/about has them in the form that a
device shows, with one paragraph on each line. --shown writes those files
from the texts that PARTS names. Every other run fails if one of them differs
from the build's text, so someone must read a license that changed.

docs/building.md (The notices) explains what to do when the script fails.

Usage: tools/firmware-notices.py [--out FILE] [--shown] [--shown-in FOLDER] [BUILD]
  BUILD is the firmware's build directory (default: app/firmware/build).
  --out names the file to write (default: BUILD/biblionaut-notices.txt).
  --shown writes only the texts that a device shows, from this build's
  files, and no notices.
  --shown-in names their folder (default: third_party/licenses/about).

Prints the number of projects that it found. Exits 1 if a linked file has no notice,
if a text that a device shows differs from the build's, or if the script
cannot read the build or a license text.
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
# The folder of the texts that a device shows, each in `NAME.txt`.
SHOWN = LICENSES / "about"

# How much of a file's start the script searches for copyright notices.
HEAD_BYTES = 8192


@dataclass(frozen=True)
class Whole:
    """A license text that is a whole file."""

    path: str
    # The text's name in third_party/licenses/about, which settings/src/about.cpp
    # lists for its project. If this is empty, a text in `licenses:` has the name
    # of its file, and a device does not show any other text.
    shown_as: str = ""


@dataclass(frozen=True)
class Comment:
    """A license text that is a comment in a source file: the first comment that contains `holding`."""

    path: str
    holding: str
    shown_as: str = ""


@dataclass(frozen=True)
class Excerpt:
    """The paragraphs that a device shows of a license file that is too long to show whole. `starts` has the
    beginning of each paragraph, in order."""

    path: str
    starts: tuple[str, ...]
    shown_as: str


@dataclass(frozen=True)
class Part:
    """A project whose code or data a firmware can contain."""

    # A part of the heading of the project's entry in THIRD_PARTY.md. A test
    # compares the two.
    entry: str
    license: str
    # Patterns for the files that belong to the project. `*` also matches `/`. A
    # path begins with the name of a root folder: `idf:`, `toolchain:`, `build:`,
    # or `biblionaut:`.
    files: tuple[str, ...]
    # The project's license texts. `licenses:` is third_party/licenses.
    texts: tuple[Whole | Comment, ...]
    # Regular expressions for the project's copyright holders. Only ESP-IDF, the
    # projects that it bundles, and Biblionaut need them. The license texts of
    # any other project cover all of its files.
    holders: tuple[str, ...] = ()
    note: str = ""
    # The parts that a device shows of texts that are too long to show whole.
    excerpts: tuple[Excerpt, ...] = ()


APACHE = Whole("idf:LICENSE", shown_as="apache-2.0")

# The order matters: a file belongs to the first project whose patterns and
# holders match it. So ESP-IDF, whose pattern matches everything in its folder,
# comes after the projects that it bundles. picolibc comes after GCC, whose
# headers are in one of picolibc's folders. A file of this repository belongs to
# every project whose patterns match it.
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
        # The first text is hundreds of KB. A device shows only the copyright
        # holders of picolibc and newlib, and the terms of each. Both have the
        # same wording.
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
        # Intel holds the copyright of one Xtensa header, which comes from
        # Zephyr and has the same license. Another header credits the text of a
        # standard.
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

# Biblionaut itself, which always comes first in the notices.
OWN = Part(entry="Biblionaut", license="MIT License", files=(), texts=(Whole("biblionaut:LICENSE"),), holders=("chromanaut",))

# The folder of the components that ESP-IDF's component manager downloads.
DOWNLOADED = "biblionaut:app/firmware/managed_components/"

# A section in the linker's map: `0xADDRESS 0xSIZE FILE`, where FILE is an object
# or a library's member. The address is 0 if the firmware does not contain the
# section, such as debugging information.
LINKED = re.compile(r"^\s.*?0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+([^\s*]+?)(?:\(([^()\s*]+)\))?$", re.MULTILINE)
SPDX_HOLDER = re.compile(r"SPDX-File(?:CopyrightText|Contributor):\s*(.+)")
HOLDER = re.compile(r"copyright\s*(?:\(c\)|©|(?=\d{4})|(?=the\s))\s*(.*)", re.IGNORECASE)
YEARS = re.compile(r"^(?:\(c\)\s*)?((?:\d{4}\s*(?:[-–,]\s*)?)*)(?:by\s+)?(.*)$", re.IGNORECASE)
# A comment. A comment of `//` lines continues over blank lines, because some
# licenses have blank lines between their paragraphs.
COMMENT = re.compile(r"/\*.*?\*/|(?:^[ \t]*//[^\n]*\n(?:[ \t]*\n)*)+", re.DOTALL | re.MULTILINE)
# The start of a line that does not continue the line before it: an item of a
# list, a copyright line, a field ("Name: value"), or an address.
BEGINS = re.compile(r"(?:\d+\.|\([a-z0-9]{1,3}\)|[-*•])(?:\s|$)|copyright\s*(?:\(c\)|©|\d{4})|https?://|[a-z][\w-]*:(?:\s|$)", re.IGNORECASE)
# A line that only separates two parts of a text. A copyright file in Debian's
# format has a lone "." for an empty line.
RULE = re.compile(r"[-=_*#~]{3,}|\.")


class Failed(Exception):
    """Describes, in a sentence, why the script cannot continue."""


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
        # The order matters: the build is inside the repository's folder, and
        # ESP-IDF may be too. name() uses the first root that contains a file.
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
        """Returns a file's path in the form of PARTS, or its full path if it is in none of the root folders."""
        for root, folder in self.roots.items():
            if path.is_relative_to(folder):
                return f"{root}:{path.relative_to(folder).as_posix()}"
        return str(path)

    def find(self, name: str) -> Path:
        """Returns the path of a file from its name in PARTS."""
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
    """Returns the full path of `name`, which may be relative to the build's folder, with `/` on every system. The
    files of a build write the same path in different forms."""
    return Path(os.path.normpath(build / name)).as_posix()


def linked_objects(link_map: Path) -> set[tuple[str, str]]:
    """Reads the objects that a program contains a part of, as (library, member) or (object, "")."""
    _, found, placed = read(link_map).partition("Linker script and memory map")
    if not found:
        raise Failed(f"{link_map} is not a linker map.")
    objects = {(match[3], match[4] or "") for match in LINKED.finditer(placed) if int(match[1], 16) and int(match[2], 16)}
    objects = {(file, member) for file, member in objects if member or file.endswith((".o", ".obj"))}
    if not objects:
        raise Failed(f"{link_map} names no object that is linked, in a form that this script can read.")
    return objects


def compiled_sources(build: Path) -> dict[str, Path]:
    """Returns the source of each object that the build compiles."""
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
    """Reads the source and the headers of each object from Ninja's log (.ninja_deps, version 4).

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
            # The object, the time of its build (two numbers), and its files.
            numbers = struct.unpack_from(f"<{size // 4}I", data, at)
            files[full(build, paths[numbers[0]])] = [paths[number] for number in numbers[3:]]
        else:
            # A path, padded to a multiple of four bytes, and a checksum.
            paths.append(data[at : at + size - 4].rstrip(b"\0").decode("utf-8", errors="replace"))
        at += size
    return files


def linked_files(build: Path, program: str) -> set[Path]:
    """Returns the sources and the headers of the objects that a program links, and each library that the build did
    not compile."""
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
        # Two libraries may each have an object with this name. CMake compiles
        # the objects of a library in the library's folder.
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
    """Finds the copyright holders that a file names at its start, each with its years."""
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
    """Assigns the linked files to the projects of PARTS. Returns the holders in each project's files, by the
    project's entry, and a message for each file or holder that matches no project."""
    parts: dict[str, set[str]] = {}
    unknown: list[str] = []
    for path in sorted(files):
        name = build.name(path)
        root = name.partition(":")[0]
        covering = [part for part in PARTS if covers(part, name)]
        if root == "biblionaut":
            # A file of this project may contain values from several others.
            # Someone else's file in this repository must match a project.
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
            continue  # The build generated this file from others, which the script checks too.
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
    """Returns one line for each holder, with its first and its last year."""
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
    """Returns a license text, without the marks of the comment around it."""
    path = build.find(text.path)
    content = read(path)
    if isinstance(text, Whole):
        return content.replace("\r\n", "\n").strip("\n")
    for comment in COMMENT.findall(content):
        if text.holding in comment:
            if comment.startswith("/*"):
                # FatFs begins its lines with `/`. Others have `*` or nothing.
                first, *rest = [re.sub(r"^\s*[*/](?=\s|$) ?", "", line) for line in comment[2:-2].splitlines()]
            else:
                first, *rest = [re.sub(r"^\s*// ?", "", line) for line in comment.splitlines()]
            # Empty the lines that only frame the comment.
            lines = ["" if re.fullmatch(r"[-*/\s]*", line) else line.rstrip(" /") for line in rest]
            first = "" if re.fullmatch(r"[-*/\s]*", first) else first.strip()
            return f"{first}\n{textwrap.dedent(chr(10).join(lines))}".strip("\n")
    raise Failed(f"{text.path} has no comment that holds “{text.holding}”: its license text has moved or changed.")


def excerpt_of(build: Build, excerpt: Excerpt) -> str:
    """Returns the paragraphs that an excerpt names, with an empty line between them."""
    content = read(build.find(excerpt.path)).replace("\r\n", "\n")
    blocks = [block.strip("\n") + "\n" for block in re.split(r"\n[ \t]*\n", content)]
    chosen = []
    for start in excerpt.starts:
        block = next((one for one in blocks if one.startswith(start)), None)
        if block is None:
            raise Failed(f"{excerpt.path} has no paragraph that begins with “{start.strip()}”: its license text has moved or changed.")
        # Debian's format has the name of a license on a separate line, and
        # begins each line of its text with a space.
        first, *rest = block.rstrip("\n").split("\n")
        chosen.append("\n".join([first, *([""] if first.startswith("License:") and rest else []), *(line.removeprefix(" ") for line in rest)]))
    return "\n\n".join(chosen)


def shown_form(text: str) -> str:
    """Converts a license text to the form that a device shows: each paragraph on one line, and an empty line
    between two parts.

    The lines of a license file are longer than a device's line, so the
    device must break the paragraphs itself. The function guesses whether a
    line continues the paragraph of the previous line. The first rule that
    applies decides:

      - The first line after an empty line, and a line that BEGINS matches,
        begin a paragraph.
      - A line with a larger indent than the paragraph's first line continues
        the paragraph.
      - Any other line continues it if the line begins with a lowercase
        letter, or if the previous line is full: at least seven tenths as
        long as the longest line of its part, or too long to add the next
        word.
    """
    paragraphs: list[str] = []
    block: list[str] = []

    def end_block() -> None:
        # The length of a full line. Ignore a line of one word, such as an
        # address, which may be longer than any line of prose.
        full = max((len(line) for line in block if len(line.split()) > 1), default=0)
        first_indent = 0
        for at, line in enumerate(block):
            indent = len(line) - len(line.lstrip())
            words = line.split()
            before = block[at - 1] if at else ""
            if at == 0 or BEGINS.match(line.lstrip()):
                goes_on = False
            elif indent > first_indent:
                goes_on = True  # It continues an item of a list, or a field.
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
    """Returns a path for a message, relative to the repository if it is inside."""
    path = path.resolve()
    return path.relative_to(ROOT).as_posix() if path.is_relative_to(ROOT) else str(path)


def shown_name(text: Whole | Comment | Excerpt) -> str:
    """Returns a text's name among those that a device shows, or an empty string if no device shows it."""
    if text.shown_as:
        return text.shown_as
    root, _, path = text.path.partition(":")
    return Path(path).stem if root == "licenses" else ""


def shown_texts() -> dict[str, Whole | Comment | Excerpt]:
    """Returns the texts that a device shows, by name."""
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
    # Skip an optional library that this build did not download. write_notices()
    # still needs the text of every linked library.
    for name, text in shown_texts().items():
        if name in ("freetype", "harfbuzz", "sheenbidi") and not (build.folder / "_deps" / f"{name}-src").is_dir():
            continue
        yield name, text


def write_shown(build: Build, folder: Path) -> list[str]:
    """Writes each text that a device shows, from the build's files. Returns the names of the texts that changed."""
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
    """Raises Failed if a text that a device shows differs from the build's."""
    for name, text in available_texts(build):
        kept = folder / f"{name}.txt"
        if not kept.is_file() or kept.read_text(encoding="utf-8") != shown_from(build, text):
            raise Failed(
                f"{from_root(kept)} is not what {text.path} gives: the license text is new or has changed, or the way that this "
                f"script writes it has. Run tools/firmware-notices.py --shown {from_root(build.folder)}, read what changed, and "
                "commit the result."
            )


def write_notices(build: Build, linked: dict[str, set[str]]) -> str:
    """Returns the notices of Biblionaut, of ESP-IDF, and of the other linked projects in the order of PARTS."""
    listed = [OWN]
    for part in PARTS:
        if part.entry in linked and part.entry not in (one.entry for one in listed):
            listed.append(part)
    # Put ESP-IDF before the projects that it bundles.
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
