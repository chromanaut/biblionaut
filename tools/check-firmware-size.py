#!/usr/bin/env python3
"""Fails if a firmware build takes more flash or RAM than its limits.

A firmware's flash and RAM grow a little with many changes, and nothing
else says so until something no longer fits. So CI runs this after each
firmware it builds, and fails a build that takes more than the limits
kept in app/firmware/size-limits: a pull request that needs more raises a
limit there, and the growth is seen in review.

It reads two of ESP-IDF's own figures for the build, from the report
`idf.py size --format json2` writes:

  image  the app image ("Total image size"), which goes in the app
         partition (app/firmware/partitions.csv);
  dram   the RAM the image takes before anything runs (DRAM, used): code
         kept in RAM, and static data. On the ESP32-C3 code and data share
         that memory, and the heap is what is left of it. The ESP32-S3's
         report calls the memory they share DIRAM, and that is read there.

Each build has limits of its own. Which build it is, it finds in the
build's CMakeCache.txt: the firmware's switches (BN_ settings) whose value
is not the default that the firmware's CMakeLists.txt gives them, written
as tools/idf is given them (-DBN_BOOK_VIEWER=ON). The firmware with no
switches has to have a limit for each figure; a build with switches that
has none of its own has its figures printed, and passes.

The limits file has a limit to a line, `FIGURE BYTES [SWITCH ...]`, with
`#` comments, and a line that is not a limit between any two limits: git
takes changes to two lines next to each other as one, and two pull
requests that raise different limits would conflict.

Usage: tools/check-firmware-size.py [--limits FILE] [--report FILE] [BUILD]
  BUILD is the firmware's build directory, app/firmware/build unless
  named. Without --report, the report is made by running
  tools/idf -B BUILD size --format json2.

Prints the build's figures and its limits. Exits 1 if a figure is over
its limit, or if the build, its report or the limits cannot be read.
"""

from __future__ import annotations

import argparse
import json
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

# What a raised limit is: the size rounded up to a whole step, and a step
# more, so that a build has between one and two steps to grow into before
# its limit is raised again. Flash is plentiful (the app partition is
# nearly 4 MB), so its step is large; static RAM is taken from the heap,
# and moves little from one change to the next, so its step is small.
STEPS = {"image": 32768, "dram": 2048}

CACHE_ENTRY = re.compile(r"^([A-Za-z_][A-Za-z0-9_]*):([A-Z]+)=(.*)$")
DECLARED_OPTION = re.compile(r'\boption\(\s*(BN_\w+)\s+"[^"]*"(?:\s+(\w+))?\s*\)')
DECLARED_SETTING = re.compile(r'\bset\(\s*(BN_\w+)\s+"([^"]*)"\s+CACHE\s+(\w+)')
SWITCH = re.compile(r"^-D(BN_\w+)=(.*)$")


class Unreadable(Exception):
    """What could not be read, said in a sentence."""


def true_to_cmake(value: str) -> bool:
    """Whether CMake takes the value of a BOOL setting as true."""
    upper = value.strip().upper()
    if upper in ("1", "ON", "YES", "TRUE", "Y"):
        return True
    try:
        return float(upper) != 0
    except ValueError:
        return False


def read_cache(build: Path) -> tuple[dict[str, tuple[str, str]], Path]:
    """The build's BN_ settings, as name: (type, value), and its source directory."""
    cache = build / "CMakeCache.txt"
    if not cache.is_file():
        raise Unreadable(f"there is no firmware build in {build}: it has no CMakeCache.txt. Build one first (tools/idf build).")
    settings: dict[str, tuple[str, str]] = {}
    source = None
    for line in cache.read_text(encoding="utf-8", errors="replace").splitlines():
        match = CACHE_ENTRY.match(line)
        if not match:
            continue
        name, kind, value = match.groups()
        if name == "CMAKE_HOME_DIRECTORY":
            source = Path(value)
        elif name.startswith("BN_"):
            settings[name] = (kind, value)
    if source is None:
        raise Unreadable(f"{cache} does not say what it was configured from (CMAKE_HOME_DIRECTORY).")
    return settings, source


def read_defaults(source: Path) -> dict[str, tuple[str, str]]:
    """The settings the firmware's CMakeLists.txt declares, as name: (type, default)."""
    lists = source / "CMakeLists.txt"
    try:
        text = lists.read_text(encoding="utf-8")
    except OSError as error:
        raise Unreadable(f"the build was configured from {source}, and its CMakeLists.txt cannot be read ({error.strerror}).") from error
    declared: dict[str, tuple[str, str]] = {}
    for match in DECLARED_OPTION.finditer(text):
        declared[match[1]] = ("BOOL", match[2] or "OFF")
    for match in DECLARED_SETTING.finditer(text):
        declared[match[1]] = (match[3], match[2])
    return declared


def switch(name: str, kind: str, value: str, defaults: dict[str, tuple[str, str]]) -> str | None:
    """The switch a setting is, as tools/idf is given it, or None if it is none.

    A setting is a switch where its value is not its default: what the
    firmware's CMakeLists.txt declares, or OFF or nothing where it declares
    nothing. A BOOL is ON or OFF, however CMake writes it. A file's or a
    folder's place (PATH, FILEPATH) is never a switch, nor is a setting
    given on the command line and declared nowhere (UNINITIALIZED), which
    the build does not use.
    """
    kind, default = defaults.get(name, (kind, "OFF" if kind == "BOOL" else ""))
    if kind == "BOOL" and true_to_cmake(value) != true_to_cmake(default):
        return f"-D{name}={'ON' if true_to_cmake(value) else 'OFF'}"
    if kind == "STRING" and value != default:
        return f"-D{name}={value}"
    return None


def build_switches(settings: dict[str, tuple[str, str]], defaults: dict[str, tuple[str, str]]) -> tuple[str, ...]:
    """The build's switches, in order of their names."""
    found = (switch(name, kind, value, defaults) for name, (kind, value) in sorted(settings.items()))
    return tuple(made for made in found if made)


def read_limits(
    path: Path, settings: dict[str, tuple[str, str]], defaults: dict[str, tuple[str, str]]
) -> dict[tuple[str, ...], dict[str, tuple[int, int]]]:
    """The limits, as switches: figure: (bytes, line)."""
    try:
        lines = path.read_text(encoding="utf-8").splitlines()
    except OSError as error:
        raise Unreadable(f"the limits cannot be read from {path} ({error.strerror}).") from error
    limits: dict[tuple[str, ...], dict[str, tuple[int, int]]] = {}
    previous = None
    for number, line in enumerate(lines, start=1):
        words = line.split("#", 1)[0].split()
        if not words:
            continue
        where = f"{path}, line {number}"
        if len(words) < 2 or words[0] not in STEPS or not re.fullmatch(r"[0-9]+", words[1]):
            raise Unreadable(f"{where} is not a limit: FIGURE BYTES [SWITCH ...], where FIGURE is {' or '.join(STEPS)}.")
        if previous == number - 1:
            raise Unreadable(
                f"{where} is a limit next to another. Put a line that is not one between them (a blank line, or a comment): "
                "git takes changes to two lines next to each other as one, and two pull requests raising different limits would conflict."
            )
        previous = number
        switches = []
        for word in words[2:]:
            match = SWITCH.match(word)
            if not match:
                raise Unreadable(f"{where}: {word} is not a switch, as -DBN_NAME=VALUE.")
            kind = settings.get(match[1], ("STRING", ""))[0]
            if made := switch(match[1], kind, match[2], defaults):
                switches.append(made)
        build = tuple(sorted(switches))
        figure = words[0]
        if figure in limits.get(build, {}):
            raise Unreadable(f"{where} gives {figure} a second limit, after line {limits[build][figure][1]}.")
        limits.setdefault(build, {})[figure] = (int(words[1]), number)
    return limits


def read_report(text: str, name: str) -> dict[str, int]:
    """The figures in a report of `idf.py size --format json2`."""
    what = f"{name} is not a report of idf.py size --format json2 that this can read"
    try:
        report = json.loads(text)
    except json.JSONDecodeError as error:
        raise Unreadable(f"{what}: it is not JSON ({error}).") from error
    if not isinstance(report, dict) or not str(report.get("version", "")).startswith("1."):
        raise Unreadable(f"{what}: it is not of version 1.")
    dram = None
    layout = report.get("layout")
    if isinstance(layout, list):
        # The C3's DRAM, or the S3's DIRAM, where the other is not.
        for called in ("DRAM", "DIRAM"):
            for memory in layout:
                if dram is None and isinstance(memory, dict) and memory.get("name") == called:
                    dram = memory.get("used")
    figures = {}
    for figure, value, called in (("image", report.get("total_size"), "total_size"), ("dram", dram, "DRAM used")):
        if not isinstance(value, int) or isinstance(value, bool) or value < 0:
            raise Unreadable(f"{what}: it has no {called}.")
        figures[figure] = value
    return figures


def make_report(build: Path) -> str:
    """The report of `idf.py size --format json2` for a build."""
    with tempfile.TemporaryDirectory() as folder:
        out = Path(folder) / "size.json"
        command = [str(ROOT / "tools" / "idf"), "-B", str(build), "size", "--format", "json2", "--output-file", str(out)]
        result = subprocess.run(command, capture_output=True, text=True, check=False)
        if result.returncode != 0 or not out.is_file():
            sys.stderr.write(result.stdout + result.stderr)
            raise Unreadable(f"ESP-IDF did not make a size report for {build} (above).")
        return out.read_text(encoding="utf-8")


def raised(figure: str, size: int) -> int:
    """The limit a figure of this size would be raised to."""
    step = STEPS[figure]
    return (size + 2 * step - 1) // step * step


def row(figure: str, size: int) -> str:
    """A figure and its size, as a line of what is printed."""
    return f"  {figure:<5} {size:>7} bytes"


def shown(path: Path) -> str:
    """A path as the repository names it, where it is in the repository."""
    try:
        return path.resolve().relative_to(ROOT).as_posix()
    except ValueError:
        return str(path)


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description="Fails if a firmware build takes more flash or RAM than its limits.")
    parser.add_argument("build", nargs="?", type=Path, default=ROOT / "app" / "firmware" / "build", help="the firmware's build directory")
    parser.add_argument("--limits", type=Path, default=ROOT / "app" / "firmware" / "size-limits", help="the limits file")
    parser.add_argument("--report", type=Path, help="a report of idf.py size --format json2, made already")
    args = parser.parse_args(argv[1:])

    try:
        settings, source = read_cache(args.build)
        defaults = read_defaults(source)
        switches = build_switches(settings, defaults)
        limits = read_limits(args.limits, settings, defaults)
        if args.report is not None:
            try:
                text = args.report.read_text(encoding="utf-8")
            except OSError as error:
                raise Unreadable(f"the report cannot be read from {args.report} ({error.strerror}).") from error
            figures = read_report(text, str(args.report))
        else:
            figures = read_report(make_report(args.build.resolve()), "ESP-IDF's size report")
    except Unreadable as error:
        print(f"error: {error}", file=sys.stderr)
        return 1

    name = f"The firmware built with {' '.join(switches)}" if switches else "The firmware"
    file = shown(args.limits)
    own = limits.get(switches, {})
    if not own and switches:
        print(f"{name} has no limits of its own in {file}, and is not checked:")
        for figure, size in figures.items():
            print(row(figure, size))
        return 0

    over = []
    missing = []
    lines = []
    for figure, size in figures.items():
        if figure not in own:
            # The firmware with no switches is always built, and is what
            # the others grow from: a limit of its gone is a check gone.
            if not switches:
                missing.append(figure)
            lines.append(f"{row(figure, size)}, with no limit")
            continue
        limit, line = own[figure]
        if size > limit:
            over.append(figure)
            lines.append(f"{row(figure, size)}, over its limit of {limit} (line {line}) by {size - limit}")
        else:
            lines.append(f"{row(figure, size)}, of {limit}")

    if not over and not missing:
        print(f"{name} is within its limits in {file}:")
        print("\n".join(lines))
        return 0
    if over:
        print(f"{name} is over its limit{'s' if len(over) > 1 else ''} for {' and '.join(over)} in {file}:", file=sys.stderr)
    else:
        print(f"{name} has no limit for {' or '.join(missing)} in {file}, and has to have one for each figure:", file=sys.stderr)
    print("\n".join(lines), file=sys.stderr)
    wanted = over + missing
    steps = " and ".join(f"{STEPS[figure]} bytes for {figure}" for figure in wanted)
    print(
        "If the change needs more, raise the limit there, in the same pull request, so that the growth is seen in review."
        if over
        else "Give it one there.",
        f"A limit is the size rounded up to a whole step and a step more ({steps}), on a line of its own:",
        file=sys.stderr,
    )
    for figure in wanted:
        print(f"  {' '.join((figure, str(raised(figure, figures[figure])), *switches))}", file=sys.stderr)
    return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
