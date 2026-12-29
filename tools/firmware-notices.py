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
names a holder that no part of PARTS accounts for, or if the firmware links
a library that no part covers. So a new version of ESP-IDF, or a new
driver, cannot add someone's code without its notice.

Usage: tools/firmware-notices.py [--out FILE] [BUILD]
  BUILD is the firmware's build directory (default: app/firmware/build).
  --out names the file to write (default: BUILD/biblionaut-notices.txt).

Prints the parts it found. Exits 1 if a linked file has no notice, or if
the script cannot read the build or a license text.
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

# A file's notices are in the comments at its start.
HEAD_BYTES = 8192


@dataclass(frozen=True)
class Whole:
    """A license text that is a whole file."""

    path: str


@dataclass(frozen=True)
class Comment:
    """A license text that is a comment in a source file: the first one that contains `holding`."""

    path: str
    holding: str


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
    # script checks the holders of ESP-IDF's files only: each other project
    # comes whole, with license texts that cover all of its files.
    holders: tuple[str, ...] = ()
    note: str = ""


APACHE = Whole("idf:LICENSE")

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
        texts=(Comment("idf:components/freertos/FreeRTOS-Kernel/tasks.c", "Permission is hereby granted"),),
        holders=("Amazon",),
    ),
    Part(
        entry="FatFs",
        license="FatFs License",
        files=("idf:components/fatfs/src/*", "idf:components/fatfs/port/*", "build:*/ff.c"),
        texts=(Comment("idf:components/fatfs/src/ff.c", "FatFs module is an open source software"),),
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
        texts=(Comment("idf:components/sdmmc/sdmmc_common.c", "Permission to use, copy, modify"),),
        holders=("Uwe Stuehler",),
    ),
    Part(
        entry="UBSan runtime",
        license="BSD 2-Clause License",
        files=("idf:components/esp_system/ubsan.c",),
        texts=(Comment("idf:components/esp_system/ubsan.c", "Redistribution and use"),),
        holders=("Linaro",),
    ),
    Part(
        entry="RISC-V headers",
        license="BSD 3-Clause License",
        files=("idf:components/riscv/*",),
        texts=(
            Comment("idf:components/riscv/include/riscv/csr.h", "Redistribution and use"),
            Comment("idf:components/riscv/include/riscv/encoding.h", "Redistribution and use"),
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
            Comment("idf:components/xtensa/xtensa_context.S", "Permission is hereby granted"),
            Comment("idf:components/xtensa/esp32s3/include/xtensa/config/core-isa.h", "Permission is hereby granted"),
        ),
        holders=("Cadence", "Tensilica"),
    ),
    Part(
        entry="GCC's runtime libraries",
        license="GPL 3.0 with the GCC Runtime Library Exception",
        files=("toolchain:*/libstdc++.a", "toolchain:*/libgcc.a", "toolchain:*/crt*.o", "toolchain:*/include/c++/*", "toolchain:*lib/gcc/*"),
        texts=(
            Whole("toolchain:share/licenses/gcc/COPYING.RUNTIME"),
            Comment("toolchain:*/include/c++/*/bits/stl_algo.h", "Hewlett-Packard"),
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
        texts=(Whole("build:_deps/expat-src/COPYING"),),
    ),
    Part(
        entry="FreeType",
        license="FreeType License",
        files=("build:_deps/freetype-src/*",),
        texts=(Whole("build:_deps/freetype-src/docs/FTL.TXT"),),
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
OWN = Part(entry="Biblionaut", license="MIT License", files=(), texts=(Whole("biblionaut:LICENSE"),))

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
            "licenses": ROOT / "third_party" / "licenses",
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
    return {(file, member) for file, member in objects if member or file.endswith((".o", ".obj"))}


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
        raise Failed(f"{path} was linked, and cannot be read ({error.strerror}).") from error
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
            # Our own file, which may hold the values of several projects.
            for part in covering:
                parts.setdefault(part.entry, set())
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
    args = parser.parse_args(argv[1:])
    try:
        build = Build(args.build)
        files = linked_files(build.folder, build.app) | linked_files(build.folder / "bootloader", "bootloader")
        linked, unknown = sort_files(build, files)
        if unknown:
            print("error: the firmware links files whose license no part of PARTS in tools/firmware-notices.py accounts for:", file=sys.stderr)
            print("\n".join(f"  {line}" for line in unknown), file=sys.stderr)
            print("Read the license of each, and add its project there and to THIRD_PARTY.md.", file=sys.stderr)
            return 1
        notices = write_notices(build, linked)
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
