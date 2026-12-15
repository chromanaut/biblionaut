#!/usr/bin/env python3
"""Measures the size of a class, or of a source file's code, as the device has it.

The desktop is 64-bit and the devices are 32-bit, and their compilers
differ, so a size measured on the desktop is not the device's. This script
measures with the firmware's own compiler and options:

    tools/measure-size.py layout::ChapterPager
    tools/measure-size.py layout/src/chapter_pager.cpp

Given a type, it prints the bytes that an object of the type occupies, and
its alignment. The name starts at the namespace inside bn (bn::layout::
works too), and may be a type inside a class, private or not
(layout::LineBreaker::Node). The script finds the header that defines the
type. --in FILE names the file instead, which a type defined in a .cpp file
needs, and so does a type whose name is not the project's own.

Given a source file, it compiles the file and prints the flash that its
code and constants occupy, and the RAM that its static data occupies. The
figures are those of the file by itself, before the firmware is linked: the
linker leaves out what nothing uses and shortens some instructions, and it
keeps one copy of an inline function that several files contain.

It needs a configured firmware build, for the command that compiles each
file, but not a finished one: it compiles what it measures itself, from the
sources as they are now, and writes nothing in the build.

    tools/idf reconfigure
    tools/idf --board t5 reconfigure && tools/measure-size.py --build app/firmware/build-t5 ...

Exits 1 if it could not measure something, and says why.
"""

from __future__ import annotations

import argparse
import itertools
import json
import os
import re
import shlex
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_BUILD = ROOT / "app" / "firmware" / "build"

# The folders at the top of the repository that hold no code of the firmware's.
NOT_FIRMWARE = {"build", "corpus", "docs", "tests", "third_party", "tools"}

# Options of a compile command that name or make an output, with and without
# a value of their own. The script gives the compiler its own output.
OUTPUT_OPTIONS_WITH_VALUE = {"-o", "-MF", "-MT", "-MQ"}
OUTPUT_OPTIONS = {"-c", "-MD", "-MMD", "-MP"}

# The lines of readelf's list of sections: the number that each begins with,
# and the whole of one, for its name, type, size and flags.
SECTION_NUMBER = re.compile(r"^\s*\[\s*(\d+)\]")
SECTION = re.compile(
    r"^\s*\[\s*\d+\]\s+(\S+)\s+([A-Z_0-9]+)\s+[0-9a-f]+\s+[0-9a-f]+\s+([0-9a-f]+)\s+[0-9a-f]+\s+([A-Za-z]*)\s+\d+\s+\d+\s+\d+\s*$"
)


class NotMeasured(Exception):
    """Why something could not be measured."""


def shown(path: Path) -> str:
    return str(path.relative_to(ROOT)) if path.is_relative_to(ROOT) else str(path)


class Build:
    """A configured firmware build: its compiler, and how it compiles each of the project's C++ files."""

    def __init__(self, folder: Path) -> None:
        self.folder = folder.resolve()
        database = self.folder / "compile_commands.json"
        if not database.is_file():
            raise NotMeasured(f"{shown(database)} does not exist. Configure the firmware first (tools/idf reconfigure).")
        self.entries: dict[Path, dict] = {}
        for entry in json.loads(database.read_text(encoding="utf-8")):
            path = Path(entry["directory"], entry["file"]).resolve()
            if path.suffix == ".cpp" and is_ours(path) and not path.is_relative_to(self.folder):
                self.entries[path] = entry
        if not self.entries:
            raise NotMeasured(f"{shown(database)} lists none of the project's sources. Is it a firmware's build directory?")

    def command(self, entry: dict) -> list[str]:
        """The command that compiles a file, without the file and without its output."""
        directory = Path(entry["directory"])
        arguments = entry["arguments"] if "arguments" in entry else shlex.split(entry["command"])
        expanded: list[str] = []
        for argument in arguments:
            if argument.startswith("@"):
                expanded.extend(shlex.split((directory / argument[1:]).read_text(encoding="utf-8")))
            else:
                expanded.append(argument)
        kept: list[str] = []
        skip = False
        for argument in expanded:
            if skip:
                skip = False
            elif argument in OUTPUT_OPTIONS_WITH_VALUE:
                skip = True
            elif argument not in OUTPUT_OPTIONS and argument != entry["file"]:
                kept.append(argument)
        if not Path(kept[0]).is_file():
            raise NotMeasured(f"the build's compiler, {kept[0]}, does not exist. Install it (tools/setup-idf.sh), or configure the build again.")
        return kept

    def compile(self, entry: dict, source: Path, output: Path, extra: list[str]) -> None:
        # ESP-IDF asks for colored messages, whose codes a log would show.
        command = [*self.command(entry), "-fdiagnostics-color=never", *extra, "-c", str(source), "-o", str(output)]
        result = subprocess.run(command, cwd=entry["directory"], capture_output=True, text=True, check=False)
        if result.returncode != 0:
            raise NotMeasured(f"the firmware's compiler rejected it:\n{result.stderr.rstrip()}")

    def entry_near(self, file: Path) -> dict:
        """How the build compiles a file, or, for a file it does not compile itself, the source nearest to it."""
        if file in self.entries:
            return self.entries[file]
        parts = file.relative_to(ROOT).parts

        def shared(path: Path) -> int:
            pairs = zip(parts, path.relative_to(ROOT).parts)
            return len(list(itertools.takewhile(lambda pair: pair[0] == pair[1], pairs)))

        nearest = min(self.entries, key=lambda path: (-shared(path), path))
        if shared(nearest) == 0:
            raise NotMeasured(f"{shown(self.folder)} compiles nothing in {parts[0]}/")
        return self.entries[nearest]


def is_ours(path: Path) -> bool:
    """Whether a file is the firmware's own code, and not ESP-IDF's or something the build downloaded."""
    if not path.is_relative_to(ROOT):
        return False
    top = path.relative_to(ROOT).parts[0]
    return not top.startswith(".") and top not in NOT_FIRMWARE


def tool(compiler: str, name: str) -> str:
    """The toolchain's program that goes with a compiler: riscv32-esp-elf-g++ has riscv32-esp-elf-nm beside it."""
    path = Path(compiler)
    prefix = re.sub(r"(g\+\+|gcc|c\+\+)(\.exe)?$", "", path.name)
    return str(path.with_name(prefix + name + path.suffix if path.suffix == ".exe" else prefix + name))


def run_tool(command: list[str]) -> str:
    try:
        # The C locale: the script reads what the program prints.
        result = subprocess.run(command, capture_output=True, text=True, check=False, env={**os.environ, "LC_ALL": "C"})
    except OSError as error:
        raise NotMeasured(f"{command[0]} cannot be run ({error.strerror})") from error
    if result.returncode != 0:
        raise NotMeasured(f"{Path(command[0]).name} failed:\n{result.stderr.rstrip()}")
    return result.stdout


def headers() -> list[Path]:
    found: list[Path] = []
    for folder, folders, files in os.walk(ROOT):
        here = Path(folder)
        # A firmware's build directory may be anywhere, and holds no header of ours.
        if "CMakeCache.txt" in files:
            folders.clear()
            continue
        folders[:] = [name for name in folders if is_ours(here / name)]
        found.extend(here / name for name in files if name.endswith(".h") and here != ROOT)
    return sorted(found)


def header_defining(name: str) -> Path:
    """The header that defines a type, found by the type's name and the namespace it is given in."""
    parts = [part.strip() for part in re.sub(r"<.*>", "", name).split("::") if part.strip() not in ("", "bn")]
    # Namespaces are in snake_case and types in PascalCase. A type inside a
    # class is found by the outermost class.
    namespaces: list[str] = []
    while parts and not parts[0][0].isupper():
        namespaces.append(parts.pop(0))
    if not parts:
        raise NotMeasured("it names no type: a type's name begins with a capital letter (--in FILE for one that does not)")
    outer = re.escape(parts[0])
    definition = re.compile(
        r"\b(?:class|struct|union|enum(?:\s+(?:class|struct))?)\s+(?:\[\[[^\]]*\]\]\s*|alignas\([^)]*\)\s*)*"
        + outer
        + r"(?:\s+final)?\s*(?::[^:;{][^;{]*)?\{|\busing\s+"
        + outer
        + r"\s*="
    )
    inside = re.compile(r"^namespace\s+(bn(?:::\w+)*)\s*\{", re.MULTILINE)
    wanted = "::".join(["bn", *namespaces])
    matches: list[Path] = []
    elsewhere: set[str] = set()
    for header in headers():
        text = header.read_text(encoding="utf-8")
        if not definition.search(text):
            continue
        spaces = set(inside.findall(text))
        if wanted in spaces:
            matches.append(header)
        else:
            elsewhere.update("::".join([*space.split("::")[1:], *parts]) for space in spaces)
    if len(matches) == 1:
        return matches[0]
    if matches:
        raise NotMeasured(f"more than one header may define it: {', '.join(map(shown, matches))}. Name one with --in.")
    hint = f" Did you mean {' or '.join(sorted(elsewhere))}?" if elsewhere else " Name the file that does with --in."
    raise NotMeasured(f"no header defines it in namespace {wanted}.{hint}")


def measure_type(build: Build, name: str, file: Path | None, work: Path) -> str:
    defined_in = file or header_defining(name)
    entry = build.entry_near(defined_in)
    # The compiler gives two arrays as many bytes as the type's size and its
    # alignment, and the object file records how large each array is.
    probe = work / "probe.cpp"
    probe.write_text(
        f'#include "{defined_in.as_posix()}"\n'
        "namespace bn {\n"
        'extern "C" {\n'
        f"char bn_measured_size[sizeof({name})];\n"
        f"char bn_measured_alignment[alignof({name})];\n"
        "}\n"
        "}\n",
        encoding="utf-8",
    )
    output = work / "probe.o"
    # Without access control, so that a private type can be measured too.
    build.compile(entry, probe, output, ["-fno-access-control", "-w"])
    sizes: dict[str, int] = {}
    for line in run_tool([tool(build.command(entry)[0], "nm"), "-P", str(output)]).splitlines():
        fields = line.split()
        if len(fields) == 4:
            sizes[fields[0]] = int(fields[3], 16)
    if not {"bn_measured_size", "bn_measured_alignment"} <= sizes.keys():
        raise NotMeasured("the compiled probe does not hold its size")
    size = sizes["bn_measured_size"]
    return f"{name}: {size:,} {'byte' if size == 1 else 'bytes'}, aligned to {sizes['bn_measured_alignment']} ({shown(defined_in)})"


def sections_in(listed: str) -> list[tuple[str, str, int, str]]:
    """The name, type, size and flags of each section in readelf's list.

    A list that the script cannot read fails, or the sections it left out
    would make the file look smaller than it is."""
    found: list[tuple[str, str, int, str]] = []
    for line in listed.splitlines():
        number = SECTION_NUMBER.match(line)
        # Section 0 has no name and no contents.
        if not number or int(number[1]) == 0:
            continue
        match = SECTION.match(line)
        if not match:
            raise NotMeasured(f"readelf lists a section in a form that this script cannot read:\n{line.strip()}")
        found.append((match[1], match[2], int(match[3], 16), match[4]))
    if not found:
        raise NotMeasured("readelf lists no section that this script can read")
    return found


def measure_source(build: Build, source: Path, work: Path) -> str:
    if not source.is_file():
        raise NotMeasured("there is no such file")
    if source not in build.entries:
        raise NotMeasured(f"{shown(build.folder)} does not compile it")
    entry = build.entries[source]
    output = work / "source.o"
    build.compile(entry, source, output, [])
    code = constants = code_in_ram = data = zeroed = rtc = shared = 0
    listed = run_tool([tool(build.command(entry)[0], "readelf"), "-S", "-W", str(output)])
    for name, kind, size, flags in sections_in(listed):
        # A section without A is not in the firmware's memory: debugging
        # information, and notes for the linker.
        if "A" not in flags:
            continue
        if name.startswith(".rtc"):
            rtc += size
            continue
        if kind == "NOBITS":
            zeroed += size
            continue
        if name.startswith(".iram"):
            code_in_ram += size
        elif name.startswith((".init_array", ".ctors")):
            # The addresses of what runs before main. The compiler marks them
            # writable, and the firmware reads them from flash.
            constants += size
        elif "W" in flags or name.startswith(".dram"):
            data += size
        elif "X" in flags:
            code += size
        else:
            constants += size
        # A section in a group is one that other files may hold too, and the
        # linker keeps one of them.
        if "G" in flags:
            shared += size
    in_flash = [f"{code:,} of code", f"{constants:,} of constants"]
    if code_in_ram:
        in_flash.append(f"{code_in_ram:,} of code that runs from RAM")
    if data:
        in_flash.append(f"{data:,} of initial values")
    lines = [
        f"{shown(source)}:",
        f"  flash {code + constants + code_in_ram + data:,} bytes: {', '.join(in_flash)}",
        f"  RAM   {code_in_ram + data + zeroed:,} bytes",
    ]
    if rtc:
        lines.append(f"  RTC   {rtc:,} bytes of the memory that a restart leaves as it is")
    if shared:
        lines.append(f"  {shared:,} bytes of the flash are inline functions and templates, which other files may hold too")
    return "\n".join(lines)


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Measures the size of a class, or of a source file's code, with the firmware's compiler."
    )
    parser.add_argument("what", nargs="+", help="a type (layout::ChapterPager) or a source file (layout/src/chapter_pager.cpp)")
    parser.add_argument("--build", type=Path, default=DEFAULT_BUILD, help="the firmware's build directory (default: app/firmware/build)")
    parser.add_argument("--in", dest="file", type=Path, help="the header or source file that defines the types")
    options = parser.parse_args()
    try:
        build = Build(options.build)
        file = options.file.resolve() if options.file else None
        if file is not None and not (file.is_file() and is_ours(file)):
            raise NotMeasured(f"{options.file} is not a file of the firmware's code")
    except NotMeasured as error:
        print(f"error: {error}", file=sys.stderr)
        return 1
    failed = False
    for what in options.what:
        with tempfile.TemporaryDirectory(prefix="bn-measure-size-") as work:
            try:
                if what.endswith(".cpp"):
                    print(measure_source(build, Path(what).resolve(), Path(work)), flush=True)
                else:
                    print(measure_type(build, what, file, Path(work)), flush=True)
            except NotMeasured as error:
                print(f"error: {what}: {error}", file=sys.stderr, flush=True)
                failed = True
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
