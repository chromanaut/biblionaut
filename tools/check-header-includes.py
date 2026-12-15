#!/usr/bin/env python3
"""Reports the includes that a header of the project does not use.

clang-tidy reports an include that a file does not use (misc-include-cleaner,
in .clang-tidy), but only in the file that is compiled: it reports nothing
about the headers that the file includes. This script gives each header the
same check, by having clang-tidy read the header as a file of its own.

It needs a host build that has been built, for two things: the command that
compiles each source file (compile_commands.json, which the builds of the
host, window and tidy presets write), and Ninja's record of the headers that
each source file read. It also needs the clang-tidy version that
tools/llvm-version names. tools/check-tidy.sh runs it on the tidy preset's
build, and it runs on the host and window presets' builds too:

    tools/check-tidy.sh
    cmake --build --preset host && tools/check-header-includes.py build/host

It checks every header of the project that a source file of the build
reads, with the options of one of those source files: a source file in the
header's own folder if there is one, then one in the header's own part
(core, epub, reader and so on), and otherwise the first by name. A
header that no source file of the build reads is not checked, and the script
names the folders of those headers. That is the device code, which only the
firmware build compiles, and whatever the build was configured without.

A header is read alone, so the script also reports a header that does not
compile unless another is included before it.

It uses the clang-tidy that the build was configured with
(BN_CLANG_TIDY_EXE), if it was configured with one. Set CLANG_TIDY to use
another.
"""

from __future__ import annotations

import argparse
import concurrent.futures
import json
import os
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_BUILD = ROOT / "build" / "tidy"

# Folders of the repository whose headers are not the project's code: what
# the builds make and download.
NOT_OURS = ("build", ".downloads", ".esp", ".fuzz")
# Headers that stand in for a third party's own, which name nothing that the
# check could follow.
THIRD_PARTY = ROOT / "third_party"

# Options that describe the object file and the dependency file of the
# command a header borrows, each followed by its value.
OUTPUT_OPTIONS = {"-o", "-MF", "-MT", "-MQ"}
# The build's own choices about which compiler warnings are errors. A header
# read alone draws warnings that it does not draw when a source file includes
# it, and this check is not about them.
WARNING_POLICY_PREFIXES = ("-Werror", "-Wno-error")


def configured_clang_tidy(build: Path) -> str:
    """The clang-tidy that the build runs on its source files, if it runs one."""
    cache = build / "CMakeCache.txt"
    if cache.is_file():
        for line in cache.read_text().splitlines():
            if line.startswith("BN_CLANG_TIDY_EXE:"):
                return line.split("=", 1)[1]
    return ""


def find_clang_tidy(build: Path) -> str:
    major = (ROOT / "tools" / "llvm-version").read_text().strip()
    candidates = [
        os.environ.get("CLANG_TIDY", ""),
        configured_clang_tidy(build),
        f"clang-tidy-{major}",
        f"/opt/homebrew/opt/llvm@{major}/bin/clang-tidy",
        "/opt/homebrew/opt/llvm/bin/clang-tidy",
        f"/usr/local/opt/llvm@{major}/bin/clang-tidy",
        "clang-tidy",
    ]
    found = []
    for candidate in candidates:
        path = shutil.which(candidate) if candidate else None
        if path is None:
            continue
        version = subprocess.run([path, "--version"], capture_output=True, text=True, check=False).stdout
        match = re.search(r"version (\d+)\.", version)
        if match and match.group(1) == major:
            return path
        found.append(f"{candidate} ({match.group(1) if match else 'unknown version'})")
    detail = f" Found: {', '.join(found)}." if found else ""
    sys.exit(f"error: clang-tidy {major} is required (tools/llvm-version).{detail}")


def part_of(path: Path) -> str:
    """The part of the repository that a file in it is in: its top folder, such as core or tests."""
    return path.relative_to(ROOT).parts[0]


def is_ours(path: Path) -> bool:
    if not path.is_relative_to(ROOT) or path.is_relative_to(THIRD_PARTY):
        return False
    return part_of(path) not in NOT_OURS


def headers_read(build: Path) -> dict[Path, list[Path]]:
    """Each object file of the build, with the project's headers that its source file read."""
    listing = subprocess.run(["ninja", "-C", str(build), "-t", "deps"], capture_output=True, text=True, check=False)
    if listing.returncode != 0:
        sys.exit(f"error: ninja could not list what {build} read:\n{listing.stderr.strip()}")
    read: dict[Path, list[Path]] = {}
    headers: list[Path] = []
    for line in listing.stdout.splitlines():
        if not line.strip():
            continue
        if not line.startswith(" "):
            headers = read.setdefault((build / line.split(": #deps")[0]).resolve(), [])
        elif line.endswith(".h"):
            path = Path(line.strip())
            path = (path if path.is_absolute() else build / path).resolve()
            if is_ours(path):
                headers.append(path)
    return read


def command_for(header: Path, entry: dict) -> dict:
    """The command of a source file that reads the header, changed to compile the header alone."""
    arguments = entry["arguments"] if "arguments" in entry else shlex.split(entry["command"])
    source = Path(entry["file"])
    kept = []
    skip = False
    for argument in arguments:
        if skip:
            skip = False
        elif argument in OUTPUT_OPTIONS:
            skip = True
        elif argument == "-MD" or argument.startswith(WARNING_POLICY_PREFIXES):
            pass
        elif not argument.startswith("-") and Path(entry["directory"], argument).resolve() == source.resolve():
            pass
        else:
            kept.append(argument)
    # -w: no warning of the compiler's is a finding here, such as the one
    # about `#pragma once` in a file that is not included.
    return {"directory": entry["directory"], "file": str(header), "arguments": [*kept, "-w", "-xc++", str(header)]}


def tracked_headers() -> list[Path]:
    listing = subprocess.run(["git", "-C", str(ROOT), "ls-files", "*.h"], capture_output=True, text=True, check=False)
    return [ROOT / line for line in listing.stdout.splitlines() if is_ours(ROOT / line)]


def main() -> int:
    parser = argparse.ArgumentParser(description="Reports the includes that a header of the project does not use.")
    parser.add_argument("build", nargs="?", type=Path, default=DEFAULT_BUILD, help="a host build that has been built")
    parser.add_argument("-j", "--jobs", type=int, default=os.cpu_count() or 1, help="the number of headers to check in parallel")
    options = parser.parse_args()
    # One heavy check runs at a time on a machine: this script waits for its
    # turn (tools/queued explains how), and starts again from the top when it
    # gets it.
    if "heavy" not in os.environ.get("BN_QUEUE_HELD", "").split(":"):
        here = Path(__file__).resolve()
        os.execv(sys.executable, [sys.executable, str(here.parent / "queued"), sys.executable, str(here), *sys.argv[1:]])

    build = options.build.resolve()
    database = build / "compile_commands.json"
    if not database.is_file():
        sys.exit(
            f"error: {database} does not exist. Give the directory of a host build that has been built and that "
            "writes compile commands: the host, window or tidy preset's build."
        )
    clang_tidy = find_clang_tidy(build)

    # Each object file of the build, with the command that compiles it.
    entries = {Path(entry["directory"], entry["output"]).resolve(): entry for entry in json.loads(database.read_text())}
    # Each header, with the source files that read it.
    readers: dict[Path, list[dict]] = {}
    for output, headers in headers_read(build).items():
        entry = entries.get(output)
        if entry is None or not is_ours(Path(entry["file"]).resolve()):
            continue
        for header in headers:
            readers.setdefault(header, []).append(entry)
    if not readers:
        sys.exit(f"error: nothing in {build} has read a header of the project. Has it been built?")

    def nearest(header: Path) -> dict:
        # A public header is in <part>/include/<part>/ and its part's source
        # files are in <part>/src/, so most headers have no source file in
        # their own folder, and the next best is one of their own part.
        def distance(entry: dict) -> tuple[bool, bool, str]:
            source = Path(entry["file"]).resolve()
            return (source.parent != header.parent, part_of(source) != part_of(header), entry["file"])

        return min(readers[header], key=distance)

    commands = [command_for(header, nearest(header)) for header in sorted(readers)]
    unread = sorted(header for header in tracked_headers() if header.resolve() not in readers)

    with tempfile.TemporaryDirectory(prefix="bn-header-includes-") as directory:
        (Path(directory) / "compile_commands.json").write_text(json.dumps(commands))

        def check(entry: dict) -> tuple[int, str]:
            # The option adds to the checks that .clang-tidy lists: it turns
            # them all off, and this one on again.
            command = [clang_tidy, "-p", directory, "--quiet", "--checks=-*,misc-include-cleaner", entry["file"]]
            result = subprocess.run(command, capture_output=True, text=True, check=False)
            # Findings go to standard output; standard error holds only counts,
            # unless clang-tidy could not read the file at all.
            output = result.stdout if result.stdout.strip() else (result.stderr if result.returncode != 0 else "")
            return result.returncode, output

        failed = 0
        with concurrent.futures.ThreadPoolExecutor(max_workers=max(options.jobs, 1)) as pool:
            for status, output in pool.map(check, commands):
                if status != 0 or output.strip():
                    failed += 1
                    print(output.replace(str(ROOT) + os.sep, "").rstrip())

    if unread:
        folders: dict[Path, int] = {}
        for header in unread:
            folders[header.parent.relative_to(ROOT)] = folders.get(header.parent.relative_to(ROOT), 0) + 1
        print(f"{len(unread)} headers not checked, because no source file of this build reads them:")
        for folder, count in sorted(folders.items()):
            print(f"  {folder} ({count})")
    if failed:
        # Standard output is buffered when it goes to a pipe, as in CI: what
        # it holds goes out first, so that this line follows the findings.
        sys.stdout.flush()
        print(f"\nclang-tidy found problems in {failed} of the {len(commands)} headers.", file=sys.stderr)
        return 1
    print(f"{len(commands)} headers checked by clang-tidy, no findings.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
