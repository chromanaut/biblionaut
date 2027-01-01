#!/usr/bin/env python3
"""Tests tools/firmware-notices.py. CTest runs it.

tools/firmware-notices.py writes the notices that a firmware needs, from what
the firmware's build linked. This script writes a small build in the formats of
the linker, CMake, and Ninja, with an ESP-IDF and a toolchain of a few files,
and runs the tool on it. The tool must fail if it cannot account for a linked
file, because the firmware would then lack a notice.

The script also checks the repository's own files:

- tools/font/notices.cmake, which writes the notices of a fonts image, keeps
  each license whole.
- third_party/licenses/about has exactly the license texts that a device shows.
  Each text that comes from this repository is what the tool writes, and each
  row of the About list names the texts of its project.
- Each project in the tool's table has an entry in THIRD_PARTY.md, and each entry
  whose code or tables ship has a part in the table.

  firmware_notices.py REPOSITORY CMAKE WORK_FOLDER
"""

from __future__ import annotations

import importlib.util
import json
import re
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

# picolibc's copyright file is in Debian's format. It names the license of each
# file, and then has the text of each license.
PICOLIBC = """\
Format: https://www.debian.org/doc/packaging-manuals/copyright-format/1.0/
Upstream-Name: picolibc

Files: *
Copyright: 2019 Keith Packard
License: BSD3-1

Files: newlib/other.c
Copyright: 1990 Someone
License: Other-1

License: BSD3-1
 picolibc's terms.
 .
 Their second paragraph, which someone
 broke by hand into two lines.

License: Default-1
 The default terms.

License: Other-1
 Other terms.
"""
HEADER = "/*\n * Copyright (c) {year} {holder}\n *\n * {terms}\n */\n"

IDF = {
    "LICENSE": "The Apache License's text.\n\nIts second paragraph, which someone\nbroke by hand into two lines.\n",
    "components/riscv/include/riscv/csr.h": HEADER.format(year=2010, holder="A University", terms="Redistribution and use: the first header's terms."),
    "components/riscv/include/riscv/encoding.h": HEADER.format(year=2011, holder="A University", terms="Redistribution and use: the second header's terms."),
    "components/xtensa/xtensa_context.S": HEADER.format(year=2015, holder="Cadence", terms="Permission is hereby granted: the context's terms."),
    "components/xtensa/esp32s3/include/xtensa/config/core-isa.h": HEADER.format(year=2016, holder="Tensilica", terms="Permission is hereby granted: the core's terms."),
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
    "share/licenses/picolibc/COPYING.picolibc": PICOLIBC,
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
    """The build of one program, as the linker, CMake, and Ninja record it."""

    def __init__(self, folder: Path) -> None:
        self.folder = folder
        self.linked: list[str] = []
        self.commands: list[dict[str, str]] = []
        self.included: list[tuple[str, list[str]]] = []

    def compile(self, library: str, source: Path, headers: list[Path], address: int | None = 0x42000000, full: bool = False) -> None:
        """Compiles a source into a library, and links it at `address`, or does
        not link it if `address` is None.
        """
        built = f"esp-idf/{library}/CMakeFiles/__idf_{library}.dir/{source.name}.obj"
        # CMake writes some output paths in full, and Ninja writes none in full.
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
    """The build of a firmware that links ESP-IDF, FreeRTOS, and the C library,
    with a bootloader that links the UBSan runtime.
    """

    def __init__(self, work: Path) -> None:
        shutil.rmtree(work, ignore_errors=True)
        self.idf, self.toolchain, self.project = work / "idf", work / "toolchain", work / "project"
        write(self.idf, IDF)
        write(self.toolchain, TOOLCHAIN)
        write(self.project, PROJECT)
        self.build = self.project / "app/firmware/build"
        # Expat's license comes with its download. A folder of this test
        # replaces third_party/licenses/about.
        write(self.build, {"_deps/expat-src/COPYING": "Copyright (c) 1998 Its Authors\n\nPermission is hereby granted: Expat's terms.\n"})
        self.shown = work / "shown"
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

    def run(self, repository: Path, *options: str) -> subprocess.CompletedProcess:
        command = [sys.executable, str(repository / "tools/firmware-notices.py"), *options, "--shown-in", str(self.shown), str(self.build)]
        return subprocess.run(command, capture_output=True, text=True, encoding="utf-8", check=False)

    def notices(self, repository: Path) -> str:
        """Writes the build and the texts that a device shows, and returns the
        build's notices. Fails if the tool fails.
        """
        self.write()
        shown = self.run(repository, "--shown")
        expect(shown.returncode == 0, f"--shown for a build that it can read: exit status {shown.returncode}\n{shown.stderr}")
        result = self.run(repository)
        expect(result.returncode == 0, f"a build that it can read: exit status {result.returncode}\n{result.stderr}")
        return (self.build / "biblionaut-notices.txt").read_text(encoding="utf-8")

    def refused(self, repository: Path, what: str, *says: str) -> None:
        """Checks that the tool fails for a build, reports why, and writes no
        notices.
        """
        result = self.run(repository)
        expect(result.returncode == 1, f"{what}: exit status {result.returncode}\n{result.stdout}{result.stderr}")
        for words in says:
            expect(words in result.stderr, f"{what}: does not say {words!r}\n{result.stderr}")
        expect(not (self.build / "biblionaut-notices.txt").exists(), f"{what}: wrote the notices")


def listed(notices: str) -> list[str]:
    """Returns the projects in the list at the start of the notices."""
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
        # The comment has blank lines, which separate its paragraphs.
        "Copyright (c) 2016, Linaro Limited\n\n\nRedistribution and use: the first paragraph.\n\nThe second paragraph.",
        "picolibc's terms.",
        "newlib's terms.",
        # The years run from the first year in log.c to the last year in the
        # kernel's tasks.c, which names Espressif as a contributor.
        "Copyright (c) 2015-2025 Espressif Systems (Shanghai) CO LTD",
        "Copyright (c) 2021 Amazon.com, Inc. or its affiliates",
    ):
        expect(words in notices, f"the notices lack {words!r}:\n{notices}")
    for words in ("Uwe Stuehler", "1999", "1998", "Someone Else"):
        expect(words not in notices, f"the notices have {words!r}, which was not linked")


def check_own_files(repository: Path, work: Path) -> None:
    """Checks that the tool accepts Biblionaut's own files if they name
    Biblionaut's holder, or the holder of the project to which the table assigns
    the file.
    """
    firmware = Firmware(work)
    write(
        firmware.project,
        {
            "hw/parts/own.cpp": "// Copyright (c) 2026 chromanaut\n",
            "third_party/hyph-en-us/american_english.cpp": "// Copyright (c) 1990, 2004, 2005 Gerard D.C. Kuiken\n",
        },
    )
    firmware.app.compile("bn_hw", firmware.project / "hw/parts/own.cpp", [])
    firmware.app.compile("bn_hyph_en_us", firmware.project / "third_party/hyph-en-us/american_english.cpp", [])
    notices = firmware.notices(repository)
    expected = ["Biblionaut", "ESP-IDF", "FreeRTOS", "UBSan runtime", "picolibc", "TeX's hyphenation patterns for American English"]
    expect(listed(notices) == expected, f"the projects are {listed(notices)}, not {expected}")


def check_additions(repository: Path, work: Path) -> None:
    firmware = Firmware(work)
    # A header, a library, a changed copy of FatFs, and a file with tables from
    # other projects.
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
        # The notice leaves out the frame that FatFs draws around its comment.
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

    # The same faults in Biblionaut's own folders. The second file of the
    # component names no holder.
    firmware = Firmware(work)
    component = firmware.project / "app/firmware/managed_components/vendor__codec"
    vendor = "/*\n * Copyright (c) 2021 Some Vendor Inc.\n * SPDX-License-Identifier: BSD-3-Clause\n */\n"
    write(firmware.project, {"hw/parts/vendor_driver.cpp": vendor, "hw/parts/vendor_driver.h": "// SPDX-FileCopyrightText: 2022 A Second Vendor\n"})
    write(component, {"src/codec.c": vendor, "include/codec.h": "int Codec(void);\n"})
    firmware.app.compile("bn_hw", firmware.project / "hw/parts/vendor_driver.cpp", [firmware.project / "hw/parts/vendor_driver.h"])
    firmware.app.compile("vendor__codec", component / "src/codec.c", [component / "include/codec.h"])
    firmware.app.link(f"{firmware.project}/hw/parts/libvendor.a(three.o)")
    write(firmware.project, {"hw/parts/libvendor.a": "!<arch>\n"})
    firmware.write()
    firmware.refused(
        repository,
        "files in Biblionaut's folders that no project accounts for",
        "biblionaut:hw/parts/vendor_driver.cpp is copyright 2021 Some Vendor Inc",
        "biblionaut:hw/parts/vendor_driver.h is copyright 2022 A Second Vendor",
        "biblionaut:hw/parts/libvendor.a belongs to no project",
        "biblionaut:app/firmware/managed_components/vendor__codec/src/codec.c belongs to no project",
        "biblionaut:app/firmware/managed_components/vendor__codec/include/codec.h belongs to no project",
    )

    # The linker writes the map of one program in an unknown format.
    for program in ("biblionaut", "bootloader/bootloader"):
        firmware = Firmware(work)
        firmware.write()
        link_map = firmware.build / f"{program}.map"
        text = link_map.read_text(encoding="utf-8")
        changed = text.replace("       0x1c ", "       28 ")
        expect(changed != text, f"{link_map.name} has no size to write in another form")
        link_map.write_text(changed, encoding="utf-8")
        firmware.refused(repository, f"a map in another form, {program}", f"{link_map.name} names no object that is linked")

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
    firmware.run(repository, "--shown")
    result = firmware.run(repository)
    expect(result.returncode == 0, f"a log that Ninja is writing: exit status {result.returncode}\n{result.stderr}")


def check_fonts(repository: Path, cmake: str, work: Path) -> None:
    # In CMake, semicolons separate the items of a list, and brackets group
    # them.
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


def load_tool(repository: Path):
    """Loads the tool as a module, to use its table and its functions."""
    sys.dont_write_bytecode = True
    spec = importlib.util.spec_from_file_location("firmware_notices_tool", repository / "tools/firmware-notices.py")
    tool = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = tool
    spec.loader.exec_module(tool)
    return tool


def check_shown(repository: Path, work: Path, tool) -> None:
    """Checks that the tool writes the texts that a device shows from a build's
    files, and that each later run compares them.
    """
    firmware = Firmware(work)
    firmware.write()
    advice = f"Run tools/firmware-notices.py --shown {tool.from_root(firmware.build)}"
    write(
        firmware.build,
        {
            "_deps/freetype-src/docs/FTL.TXT": "The FreeType Project LICENSE.\n",
            "_deps/harfbuzz-src/COPYING": "HarfBuzz license.\n",
            "_deps/sheenbidi-src/LICENSE": "SheenBidi license.\n",
        },
    )
    first = next(iter(tool.shown_texts()))
    firmware.refused(repository, "a build with no kept texts", f"{first}.txt is not what", advice)

    result = firmware.run(repository, "--shown")
    expect(result.returncode == 0, f"--shown: exit status {result.returncode}\n{result.stderr}")
    names = sorted(tool.shown_texts())
    expect(len(names) > 15, f"the table names only {len(names)} texts that a device shows")
    kept = sorted(path.name for path in firmware.shown.iterdir())
    expect(kept == [f"{name}.txt" for name in names], f"--shown wrote {kept}, and the table names {names}")
    expect(f"{len(names)} texts, {len(names)} written: " in result.stdout, f"--shown says {result.stdout!r}")
    expect(not (firmware.build / "biblionaut-notices.txt").exists(), "--shown wrote the notices")
    shown = {name: (firmware.shown / f"{name}.txt").read_bytes().decode("utf-8") for name in names}
    for name, expected in {
        # A whole file, a comment without its marks, and paragraphs of a file in
        # Debian's format.
        "freetype": "The FreeType Project LICENSE.\n",
        "harfbuzz": "HarfBuzz license.\n",
        "sheenbidi": "SheenBidi license.\n",
        "apache-2.0": "The Apache License's text.\n\nIts second paragraph, which someone broke by hand into two lines.\n",
        "riscv-csr": "Copyright (c) 2010 A University\n\nRedistribution and use: the first header's terms.\n",
        "fatfs": "FatFs - its name\n\nCopyright (C) 2025, ChaN, all right reserved.\n\nFatFs module is an open source software: its terms.\n",
        "picolibc": (
            "Format: https://www.debian.org/doc/packaging-manuals/copyright-format/1.0/\nUpstream-Name: picolibc\n\n"
            "Files: *\nCopyright: 2019 Keith Packard\nLicense: BSD3-1\n\n"
            "License: BSD3-1\n\npicolibc's terms.\n\nTheir second paragraph, which someone broke by hand into two lines.\n\n"
            "License: Default-1\n\nThe default terms.\n"
        ),
    }.items():
        expect(shown[name] == expected, f"--shown wrote {name} as {shown[name]!r}, not {expected!r}")

    # The second run has no text to write, and the build passes.
    result = firmware.run(repository, "--shown")
    expect(f"{len(names)} texts, 0 written\n" in result.stdout, f"a second --shown says {result.stdout!r}")
    result = firmware.run(repository)
    expect(result.returncode == 0, f"a build whose files give the kept texts: exit status {result.returncode}\n{result.stderr}")

    # If a license changes at its source, the build fails until someone runs
    # --shown, so that they review the change.
    (firmware.build / "biblionaut-notices.txt").unlink()
    write(firmware.idf, {"LICENSE": IDF["LICENSE"].replace("second", "other")})
    firmware.refused(repository, "a license text that has changed", "apache-2.0.txt is not what idf:LICENSE gives", advice, "commit the result")
    result = firmware.run(repository, "--shown")
    expect(f"{len(names)} texts, 1 written: apache-2.0\n" in result.stdout, f"--shown after a change says {result.stdout!r}")
    expect(firmware.run(repository).returncode == 0, "the build still fails after --shown")

    (firmware.build / "biblionaut-notices.txt").unlink()
    (firmware.shown / "tlsf.txt").unlink()
    firmware.refused(repository, "a kept text that has gone", "tlsf.txt is not what licenses:tlsf.txt gives")
    firmware.run(repository, "--shown")

    write(firmware.toolchain, {"share/licenses/picolibc/COPYING.picolibc": PICOLIBC.replace("License: Default-1", "License: Default-2")})
    firmware.refused(repository, "a paragraph that has gone", "COPYING.picolibc has no paragraph that begins with “License: Default-1”")


def check_form(tool) -> None:
    """Checks how the tool divides the lines of a license file into paragraphs.
    """
    for text, expected in (
        # A full line continues on the next line. Any number of empty lines ends
        # a part.
        (
            "Permission is hereby granted, free of charge, to any person obtaining a copy\nof this software, to deal in the "
            "Software without restriction, including the\nrights to use it.\n\n\n\nTHE SOFTWARE IS PROVIDED \"AS IS\".\n\n\n",
            "Permission is hereby granted, free of charge, to any person obtaining a copy of this software, to deal in the "
            "Software without restriction, including the rights to use it.\n\nTHE SOFTWARE IS PROVIDED \"AS IS\".\n",
        ),
        # A copyright line and an address each stay on a line of their own.
        (
            "Copyright (c) 2020 Someone\nCopyright 2021 Someone Else\nhttps://example.org/license\n",
            "Copyright (c) 2020 Someone\nCopyright 2021 Someone Else\nhttps://example.org/license\n",
        ),
        # Each item of a list is a paragraph, with the indented lines below it.
        (
            "Redistribution is permitted provided that the following conditions are met:\n\n"
            "1. Redistributions of source code must retain the above copyright notice and\n   this list of conditions.\n"
            "2. Neither the name of the holder nor the names of its contributors may be used.\n"
            " * A third kind of item, whose text is long enough to need a second line\n   to hold all of it.\n",
            "Redistribution is permitted provided that the following conditions are met:\n\n"
            "1. Redistributions of source code must retain the above copyright notice and this list of conditions.\n"
            "2. Neither the name of the holder nor the names of its contributors may be used.\n"
            "* A third kind of item, whose text is long enough to need a second line to hold all of it.\n",
        ),
        # A rule ends a part as an empty line does. The text also has both kinds
        # of line ending, and a tab.
        (
            "First part of the text, with a line that is long enough to be full here\r\nand a second line.\r\n"
            "-----------\r\nSecond part.\r\n\tIndented with a tab, which goes on.\r\n",
            "First part of the text, with a line that is long enough to be full here and a second line.\n\n"
            "Second part. Indented with a tab, which goes on.\n",
        ),
        # A field of a form, with an indented line that continues it.
        ("Name: a field of a form\nSource: another field\n    that goes on, further in\n", "Name: a field of a form\nSource: another field that goes on, further in\n"),
        (
            "A short line.\nAnother line, which begins a new paragraph because the first was not full at all.\n",
            "A short line.\nAnother line, which begins a new paragraph because the first was not full at all.\n",
        ),
    ):
        made = tool.shown_form(text)
        expect(made == expected, f"shown_form({text!r}) is {made!r}, not {expected!r}")
        expect(tool.shown_form(made) == made, f"shown_form() changes its own result {made!r}")


def check_kept(repository: Path, tool) -> None:
    """Checks the kept texts, and the rows of the About list that name them."""
    licenses = repository / "third_party/licenses"
    names = tool.shown_texts()
    kept = sorted(path.name for path in (licenses / "about").iterdir())
    expect(kept == sorted(f"{name}.txt" for name in names), f"third_party/licenses/about holds {kept}, and the table names {sorted(names)}")
    # The texts from this repository need no firmware build for the comparison.
    for name, text in names.items():
        root, _, path = text.path.partition(":")
        content = (licenses / "about" / f"{name}.txt").read_bytes()
        expect(b"\r" not in content and content.endswith(b"\n"), f"third_party/licenses/about/{name}.txt does not end each line with a line feed alone")
        if root == "licenses":
            made = tool.shown_form((licenses / path).read_text(encoding="utf-8"))
            expect(content.decode("utf-8") == made, f"third_party/licenses/about/{name}.txt is not what {path} gives: run tools/firmware-notices.py --shown")

    # Each row of the About list that has texts names those of its project's
    # parts, in the table's order.
    about = (repository / "settings/src/about.cpp").read_text(encoding="utf-8")
    table = about[about.index("kAcknowledgements = {") :]
    rows = re.findall(r'Acknowledgement\{\s*\.name = "([^"]*)",(.*?)\}(?=,\s*Acknowledgement\{|\s*\};)', table, re.S)
    expect(len(rows) > 20, f"settings/src/about.cpp has only {len(rows)} rows that this test can read")
    with_texts = 0
    for name, rest in rows:
        texts = re.search(r'\.texts = "([^"]*)"', rest)
        expected = [tool.shown_name(text) for part in tool.PARTS if name in part.entry for text in (*part.texts, *part.excerpts)]
        expected = [text for text in expected if text]
        said = texts.group(1).split() if texts else []
        expect(said == expected, f"the row {name} of settings/src/about.cpp has the texts {said}, and tools/firmware-notices.py {expected}")
        with_texts += 1 if said else 0
    expect(with_texts > 15, f"only {with_texts} rows of settings/src/about.cpp have texts")


def check_table(repository: Path, tool) -> None:
    """Compares the tool's table with THIRD_PARTY.md and the repository's files."""
    entries: dict[str, str] = {}
    heading = ""
    for line in (repository / "THIRD_PARTY.md").read_text(encoding="utf-8").splitlines():
        if line.startswith("### "):
            heading = line[4:]
        elif line.startswith("- **Shipped in firmware**: "):
            entries[heading] = line.split(": ", 1)[1]
    for part in tool.PARTS:
        if part.entry != "papyrix-reader":  # The entry of the X3's SDK covers it.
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
    kept = {path.name for path in (repository / "third_party/licenses").glob("*.txt")}
    expect(used == kept, f"third_party/licenses holds {sorted(kept)}, and the table uses {sorted(used)}")


def main(argv: list[str]) -> int:
    repository, cmake, work = Path(argv[1]).resolve(), argv[2], Path(argv[3]).resolve()
    check_notices(repository, work)
    check_own_files(repository, work)
    check_additions(repository, work)
    check_refusals(repository, work)
    tool = load_tool(repository)
    check_shown(repository, work, tool)
    check_form(tool)
    check_kept(repository, tool)
    check_fonts(repository, cmake, work)
    check_table(repository, tool)
    print("firmware-notices.py: ok")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
