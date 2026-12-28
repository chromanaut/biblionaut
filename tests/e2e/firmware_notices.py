#!/usr/bin/env python3
"""End-to-end check of tools/firmware-notices.py, run by CTest.

tools/firmware-notices.py writes the notices that go with a firmware, from
what the firmware's build linked. This test writes a small build in the
forms that the linker, CMake and Ninja write theirs, with an ESP-IDF and a
toolchain of a few files, and checks what the tool promises:

  - the notices hold each project that the firmware or its bootloader
    links, with its holders, their years, and its license text;
  - a project counts if only a header of its own was compiled in, or if
    only the bootloader holds it;
  - a project that was compiled and not linked, or of which the firmware
    holds only debugging information, is left out;
  - values from other projects in Biblionaut's own files bring those
    projects in;
  - a source or a header by someone whom no project accounts for, and a
    library that belongs to no project, each fail, and the tool names them;
  - a license text that has moved, an object whose headers are not in
    Ninja's log, a log in another version, a build whose toolchain has gone
    and a folder with no build fail; a record that Ninja has not finished
    writing does not.

It checks that tools/font/notices.cmake, which writes the notices of a
fonts image, keeps each license whole.

It also compares the tool's table with THIRD_PARTY.md: each entry whose
code or tables ship has a part in the table, and each part has an entry.
Each path that the table gives in this repository exists.

  firmware_notices.py REPOSITORY CMAKE WORK_FOLDER
"""

from __future__ import annotations

import importlib.util
import json
import shutil
import struct
import subprocess
import sys
from pathlib import Path

from support import expect

ESPRESSIF = "/*\n * SPDX-FileCopyrightText: {years} Espressif Systems (Shanghai) CO LTD\n *\n * SPDX-License-Identifier: Apache-2.0\n */\n"
KERNEL = """\
/*
 * FreeRTOS Kernel
 * SPDX-FileCopyrightText: {years} Amazon.com, Inc. or its affiliates
 * SPDX-FileContributor: 2023-2025 Espressif Systems (Shanghai) CO LTD
 *
 * Permission is hereby granted, free of charge: the kernel's terms.
 */
"""
UBSAN = """\
// Copyright (c) 2016, Linaro Limited
//

// Redistribution and use: the first paragraph.

// The second paragraph.
#include "nothing.h"
"""
FATFS = """\
/*-------------------/
/  FatFs - its name  /
/--------------------/
/
/ Copyright (C) 2025, ChaN, all right reserved.
/
/ FatFs module is an open source software: its terms.
/-------------------*/
"""

IDF = {
    "LICENSE": "The Apache License's text.\n",
    "components/log/log.c": ESPRESSIF.format(years="2015-2019"),
    "components/log/include/log.h": ESPRESSIF.format(years="2021"),
    "components/log/buffer.c": ESPRESSIF.format(years="1999"),
    "components/log/debug.c": ESPRESSIF.format(years="1998"),
    "components/freertos/FreeRTOS-Kernel/tasks.c": KERNEL.format(years="2021"),
    "components/heap/tlsf/tlsf.h": "/*\n * SPDX-FileCopyrightText: 2006-2016 Matthew Conte\n */\n",
    "components/sdmmc/sdmmc_common.c": "/*\n * Copyright (c) 2006 Uwe Stuehler\n * Permission to use, copy, modify: its terms.\n */\n",
    "components/esp_system/ubsan.c": UBSAN,
    "components/fatfs/src/ff.c": FATFS,
}
TOOLCHAIN = {
    "bin/gcc": "",
    "lib/chip/libc.a": "",
    "lib/chip/libstdc++.a": "",
    "share/licenses/picolibc/COPYING.picolibc": "picolibc's terms.\n",
    "share/licenses/picolibc/COPYING.NEWLIB": "newlib's terms.\n",
    "share/licenses/gcc/COPYING.RUNTIME": "The exception's text.\n",
    "chip/include/c++/15/bits/stl_algo.h": "// GCC's\n\n/*\n * Copyright (c) 1994\n * Hewlett-Packard Company: its terms.\n */\n",
    "chip/include/stdio.h": "/* Copyright (c) 2002, Someone Else */\n",
}
PROJECT = {
    "LICENSE": "Biblionaut's own terms.\n",
    "app/firmware/main/app_main.cpp": "// Our own.\n",
    "hw/x3/waveforms.h": "// The panel's tables.\n",
}


def write(folder: Path, files: dict[str, str]) -> None:
    for name, text in files.items():
        path = folder / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")


class Program:
    """The build of one program, as the linker, CMake and Ninja record it."""

    def __init__(self, folder: Path) -> None:
        self.folder = folder
        self.linked: list[str] = []
        self.commands: list[dict[str, str]] = []
        self.included: list[tuple[str, list[str]]] = []

    def compile(self, library: str, source: Path, headers: list[Path], address: int | None = 0x42000000, full: bool = False) -> None:
        """Compiles a source into a library, and links it at an address, or not at all."""
        built = f"esp-idf/{library}/CMakeFiles/__idf_{library}.dir/{source.name}.obj"
        # CMake writes some outputs in full, and Ninja none of them.
        output = str(self.folder / built) if full else built
        self.commands.append({"directory": str(self.folder), "command": f"gcc -c {source} -o {output}", "file": str(source), "output": output})
        self.included.append((built, [str(source), *map(str, headers)]))
        if address is not None:
            self.link(f"esp-idf/{library}/lib{library}.a({source.name}.obj)", address)

    def link(self, name: str, address: int = 0x42000000) -> None:
        self.linked.append(f" .text.a_long_section_name\n                0x{address:08x}       0x1c {name}\n")

    def write(self, name: str, version: int = 4, tail: bytes = b"") -> None:
        self.folder.mkdir(parents=True, exist_ok=True)
        discarded = "Discarded input sections\n\n .text  0x00000000  0x10 esp-idf/log/liblog.a(buffer.c.obj)\n"
        script = "\nLinker script and memory map\n\n *(.iram1 .iram1.*)\n" + " *fill*         0x42000100        0x4 \n" + "".join(self.linked)
        (self.folder / f"{name}.map").write_text(discarded + script, encoding="utf-8")
        (self.folder / "compile_commands.json").write_text(json.dumps(self.commands), encoding="utf-8")
        log = b"# ninjadeps\n" + struct.pack("<I", version)
        numbers: dict[str, int] = {}
        for built, files in self.included:
            for path in (built, *files):
                if path not in numbers:
                    numbers[path] = len(numbers)
                    text = path.encode()
                    text += b"\0" * (-len(text) % 4)
                    log += struct.pack("<I", len(text) + 4) + text + struct.pack("<I", ~numbers[path] & 0xFFFFFFFF)
            record = struct.pack(f"<{3 + len(files)}I", numbers[built], 7, 7, *(numbers[path] for path in files))
            log += struct.pack("<I", len(record) | 0x80000000) + record
        (self.folder / ".ninja_deps").write_bytes(log + tail)


class Firmware:
    """A firmware's build that links ESP-IDF, FreeRTOS and the C library, and whose bootloader links the UBSan runtime."""

    def __init__(self, work: Path) -> None:
        shutil.rmtree(work, ignore_errors=True)
        self.idf, self.toolchain, self.project = work / "idf", work / "toolchain", work / "project"
        write(self.idf, IDF)
        write(self.toolchain, TOOLCHAIN)
        write(self.project, PROJECT)
        self.build = self.project / "app/firmware/build"
        self.app = Program(self.build)
        self.bootloader = Program(self.build / "bootloader")
        components = self.idf / "components"
        self.app.compile("main", self.project / "app/firmware/main/app_main.cpp", [])
        self.app.compile("log", components / "log/log.c", [components / "log/include/log.h", self.toolchain / "chip/include/stdio.h"], full=True)
        self.app.compile("log", components / "log/buffer.c", [], address=None)
        self.app.compile("log", components / "log/debug.c", [], address=0)
        self.app.compile("freertos", components / "freertos/FreeRTOS-Kernel/tasks.c", [])
        self.app.compile("sdmmc", components / "sdmmc/sdmmc_common.c", [], address=None)
        self.app.link(f"{self.toolchain}/bin/../lib/chip/libc.a(libc_string_strlen.c.o)")
        self.bootloader.compile("esp_system", components / "esp_system/ubsan.c", [])

    def write(self, version: int = 4, tail: bytes = b"") -> None:
        self.app.write("biblionaut", version, tail)
        self.bootloader.write("bootloader")
        described = {"idf_path": str(self.idf), "c_compiler": str(self.toolchain / "bin/gcc"), "project_path": str(self.project / "app/firmware")}
        (self.build / "project_description.json").write_text(json.dumps(described), encoding="utf-8")

    def run(self, repository: Path) -> subprocess.CompletedProcess:
        command = [sys.executable, str(repository / "tools/firmware-notices.py"), str(self.build)]
        return subprocess.run(command, capture_output=True, text=True, encoding="utf-8", check=False)

    def notices(self, repository: Path) -> str:
        """The notices of a build that must have them."""
        self.write()
        result = self.run(repository)
        expect(result.returncode == 0, f"a build that it can read: exit status {result.returncode}\n{result.stderr}")
        return (self.build / "biblionaut-notices.txt").read_text(encoding="utf-8")

    def refused(self, repository: Path, what: str, *says: str) -> None:
        """Checks that a build fails, that the tool says why, and that it writes no notices."""
        result = self.run(repository)
        expect(result.returncode == 1, f"{what}: exit status {result.returncode}\n{result.stdout}{result.stderr}")
        for words in says:
            expect(words in result.stderr, f"{what}: does not say {words!r}\n{result.stderr}")
        expect(not (self.build / "biblionaut-notices.txt").exists(), f"{what}: wrote the notices")


def listed(notices: str) -> list[str]:
    """The projects in the list at the start of the notices."""
    head = notices.split("\n\n\n", 1)[0]
    return [line.split(". ", 1)[1].split(": ")[0] for line in head.splitlines() if ". " in line and line.startswith("  ")]


def check_notices(repository: Path, work: Path) -> None:
    notices = Firmware(work).notices(repository)
    expected = ["Biblionaut", "ESP-IDF", "FreeRTOS", "UBSan runtime", "picolibc"]
    expect(listed(notices) == expected, f"the projects are {listed(notices)}, not {expected}")
    for words in (
        "Biblionaut's own terms.",
        "The Apache License's text.",
        "the kernel's terms.",
        # The paragraphs of a comment with blank lines in it.
        "Copyright (c) 2016, Linaro Limited\n\n\nRedistribution and use: the first paragraph.\n\nThe second paragraph.",
        "picolibc's terms.",
        "newlib's terms.",
        # From the source's first year to the header's last, which only the
        # kernel's contributor is later than.
        "Copyright (c) 2015-2025 Espressif Systems (Shanghai) CO LTD",
        "Copyright (c) 2021 Amazon.com, Inc. or its affiliates",
    ):
        expect(words in notices, f"the notices lack {words!r}:\n{notices}")
    for words in ("Uwe Stuehler", "1999", "1998", "Someone Else"):
        expect(words not in notices, f"the notices have {words!r}, which was not linked")


def check_additions(repository: Path, work: Path) -> None:
    firmware = Firmware(work)
    # A header, a library, a changed copy of FatFs, and tables of our own.
    firmware.app.compile("extra", firmware.idf / "components/log/log.c", [firmware.idf / "components/heap/tlsf/tlsf.h"])
    firmware.app.link(f"{firmware.toolchain}/lib/chip/libstdc++.a(new_op.o)")
    write(firmware.build, {"fatfs/ff.c": IDF["components/fatfs/src/ff.c"]})
    firmware.app.compile("fatfs", firmware.build / "fatfs/ff.c", [])
    firmware.app.compile("bn_hw", firmware.project / "app/firmware/main/app_main.cpp", [firmware.project / "hw/x3/waveforms.h"])
    notices = firmware.notices(repository)
    for entry in ("TLSF", "GCC's runtime libraries", "FatFs", "OpenX4 E-Paper Community SDK", "papyrix-reader"):
        expect(entry in listed(notices), f"{entry} is not among {listed(notices)}")
    for words in (
        "IN NO EVENT SHALL MATT CONTE",
        "Hewlett-Packard Company: its terms.",
        # Without the frame that FatFs draws around its comment.
        "FatFs - its name\n\n\nCopyright (C) 2025, ChaN, all right reserved.\n\nFatFs module is an open source software: its terms.\n",
        "Copyright (c) 2025 Dave Allie",
    ):
        expect(words in notices, f"the notices lack {words!r}")


def check_refusals(repository: Path, work: Path) -> None:
    firmware = Firmware(work)
    write(firmware.idf, {"components/log/new.c": "/* Copyright (c) 2026 A. N. Other */\n"})
    write(firmware.idf, {"components/log/include/new.h": "// SPDX-FileCopyrightText: 2025 Another One\n"})
    firmware.app.compile("log", firmware.idf / "components/log/new.c", [firmware.idf / "components/log/include/new.h"])
    firmware.app.link(f"{firmware.toolchain}/lib/chip/libnew.a(one.o)")
    firmware.app.link(f"{firmware.idf}/components/log/chip/libbinary.a(two.o)")
    firmware.write()
    firmware.refused(
        repository,
        "files that no project accounts for",
        "idf:components/log/new.c is copyright 2026 A. N. Other",
        "idf:components/log/include/new.h is copyright 2025 Another One",
        "toolchain:lib/chip/libnew.a belongs to no project",
        "idf:components/log/chip/libbinary.a belongs to no project",
        "THIRD_PARTY.md",
    )

    firmware = Firmware(work)
    write(firmware.idf, {"components/freertos/FreeRTOS-Kernel/tasks.c": "/* SPDX-FileCopyrightText: 2021 Amazon.com */\n"})
    firmware.write()
    firmware.refused(repository, "a license text that has gone", "tasks.c has no comment that holds “Permission is hereby granted”")

    firmware = Firmware(work)
    (firmware.toolchain / "share/licenses/picolibc/COPYING.NEWLIB").unlink()
    firmware.write()
    firmware.refused(repository, "a license file that has gone", "there is no license text at toolchain:share/licenses/picolibc/COPYING.NEWLIB")

    firmware = Firmware(work)
    del firmware.app.included[1]
    firmware.write()
    firmware.refused(repository, "an object that is not in Ninja's log", "does not list the headers of", "log.c.obj")

    firmware = Firmware(work)
    firmware.write(version=5)
    firmware.refused(repository, "a log in another version", "in version 4")

    firmware = Firmware(work)
    firmware.write()
    shutil.move(firmware.toolchain, work / "elsewhere")
    firmware.refused(repository, "a toolchain that has gone", "the build's toolchain is gone from")

    (firmware.build / "project_description.json").unlink()
    firmware.refused(repository, "a folder with no build", "there is no firmware build in")

    firmware = Firmware(work)
    firmware.write(tail=struct.pack("<I", 400) + b"half a rec")
    result = firmware.run(repository)
    expect(result.returncode == 0, f"a log that Ninja is writing: exit status {result.returncode}\n{result.stderr}")


def check_fonts(repository: Path, cmake: str, work: Path) -> None:
    # Semicolons and brackets separate and group a list's items in CMake.
    first = "Copyright 2020 One; with [a] name;\n\n1) The terms; [and more\n"
    second = "Copyright © 2021 Two\n\n\\ ${NAME} @NAME@ \"quoted\"\n"
    folder = work / "fonts"
    folder.mkdir(parents=True, exist_ok=True)
    (folder / "one.txt").write_bytes(first.replace("\n", "\r\n").encode())
    (folder / "two.txt").write_bytes(second.encode())
    script = repository / "tools/font/notices.cmake"
    out = folder / "fonts-notices.txt"
    command = [cmake, f"-DLICENSES={folder.as_posix()}/one.txt;{folder.as_posix()}/two.txt", f"-DOUT={out.as_posix()}", "-P", str(script)]
    result = subprocess.run(command, capture_output=True, text=True, check=False)
    expect(result.returncode == 0, f"notices.cmake: exit status {result.returncode}\n{result.stderr}")
    notices = out.read_text(encoding="utf-8")
    rule = "\n" + "-" * 78 + "\n"
    expect(notices.endswith(f"\n\n{rule}{first}\n{rule}{second}"), f"the fonts' notices do not hold each license whole:\n{notices}")


def check_table(repository: Path) -> None:
    """Compares the tool's table with THIRD_PARTY.md and the repository's files."""
    sys.dont_write_bytecode = True
    spec = importlib.util.spec_from_file_location("firmware_notices_tool", repository / "tools/firmware-notices.py")
    tool = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = tool
    spec.loader.exec_module(tool)

    entries: dict[str, str] = {}
    heading = ""
    for line in (repository / "THIRD_PARTY.md").read_text(encoding="utf-8").splitlines():
        if line.startswith("### "):
            heading = line[4:]
        elif line.startswith("- **Shipped in firmware**: "):
            entries[heading] = line.split(": ", 1)[1]
    for part in tool.PARTS:
        if part.entry != "papyrix-reader":  # The SDK's entry for the X3 covers it.
            expect(any(part.entry in heading for heading in entries), f"THIRD_PARTY.md has no entry for {part.entry}")
    ships = [heading for heading, shipped in entries.items() if shipped.startswith("Yes") and ("linked" in shipped or "table" in shipped)]
    expect(len(ships) > 10, f"THIRD_PARTY.md has only {len(ships)} entries whose code or tables ship")
    for heading in ships:
        expect(any(part.entry in heading for part in tool.PARTS) or "Common Locale" in heading, f"{heading} has no part in tools/firmware-notices.py")

    used = set()
    for part in tool.PARTS:
        for pattern in part.files:
            root, _, path = pattern.partition(":")
            expect(root != "biblionaut" or any(repository.glob(path)), f"{part.entry}: no file matches {pattern}")
        used.update(text.path.removeprefix("licenses:") for text in part.texts if text.path.startswith("licenses:"))
    kept = {path.name for path in (repository / "third_party/licenses").iterdir()}
    expect(used == kept, f"third_party/licenses holds {sorted(kept)}, and the table uses {sorted(used)}")


def main(argv: list[str]) -> int:
    repository, cmake, work = Path(argv[1]).resolve(), argv[2], Path(argv[3]).resolve()
    check_notices(repository, work)
    check_additions(repository, work)
    check_refusals(repository, work)
    check_fonts(repository, cmake, work)
    check_table(repository)
    print("firmware-notices.py: ok")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
