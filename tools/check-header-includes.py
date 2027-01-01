#!/usr/bin/env python3
"""Reports the unused includes of the project's headers.

clang-tidy's check for unused includes (misc-include-cleaner, in
.clang-tidy) reports them only in the source file that it compiles, not in
the headers that the file includes. So this script runs the check on each
header alone.

It needs the clang-tidy version that tools/llvm-version names, and a
finished host build, for the commands that compile the source files
(compile_commands.json) and for Ninja's record of the headers that each
source file includes. tools/check-tidy.sh runs it on the build of the tidy
preset. You can also run it on a build of the host or window preset:

    tools/check-tidy.sh
    cmake --build --preset host && tools/check-header-includes.py build/host

The script checks every header of the project that a source file of the
build includes, with the options of one of those source files. It prefers a
source file in the header's folder, then one in the header's part (core,
epub, reader, and so on), and then the first by name. It does not check the
other headers, such as those of the device code, which only the firmware
build compiles, and it prints their folders.

The script also reports a header that compiles only if another header comes
before it.

It uses the clang-tidy from the build's configuration (BN_CLANG_TIDY_EXE), if
there is one. Set CLANG_TIDY to use another.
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

# The folders in the repository that the builds make or download, whose headers
# are not the project's.
NOT_OURS = ("build", ".downloads", ".esp", ".fuzz")
# The headers in this folder replace a third party's own headers, and name
# nothing that the check could look for.
THIRD_PARTY = ROOT / "third_party"

# Options of a compile command that name its object file and its dependency
# file. A value follows each.
OUTPUT_OPTIONS = {"-o", "-MF", "-MT", "-MQ"}
# Options that decide which compiler warnings are errors. The script removes
# them, because a header alone causes warnings that it does not cause when a
# source file includes it.
WARNING_POLICY_PREFIXES = ("-Werror", "-Wno-error")


def configured_clang_tidy(build: Path) -> str:
    """Returns the clang-tidy that the build runs on its source files, or an empty string if it runs none."""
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
    """Returns the top folder of the repository that a file is in, such as core or tests."""
    return path.relative_to(ROOT).parts[0]


def is_ours(path: Path) -> bool:
    if not path.is_relative_to(ROOT) or path.is_relative_to(THIRD_PARTY):
        return False
    return part_of(path) not in NOT_OURS


def headers_read(build: Path) -> dict[Path, list[Path]]:
    """Returns the project's headers that the source file of each object file includes."""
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
    """Changes the command of a source file that includes the header, to compile the header alone."""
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
    # -w turns off the compiler's warnings, such as the one for `#pragma once`
    # in a main file.
    return {"directory": entry["directory"], "file": str(header), "arguments": [*kept, "-w", "-xc++", str(header)]}


def tracked_headers() -> list[Path]:
    listing = subprocess.run(["git", "-C", str(ROOT), "ls-files", "*.h"], capture_output=True, text=True, check=False)
    return [ROOT / line for line in listing.stdout.splitlines() if is_ours(ROOT / line)]


def main() -> int:
    parser = argparse.ArgumentParser(description="Reports the includes that a header of the project does not use.")
    parser.add_argument("build", nargs="?", type=Path, default=DEFAULT_BUILD, help="a host build that has been built")
    parser.add_argument("-j", "--jobs", type=int, default=os.cpu_count() or 1, help="the number of headers to check in parallel")
    options = parser.parse_args()
    # Wait for a turn among the machine's heavy checks (docs/checks.md). The
    # script starts again from the top when it gets one.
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

    # The command that compiles each object file of the build.
    entries = {Path(entry["directory"], entry["output"]).resolve(): entry for entry in json.loads(database.read_text())}
    # The commands of the source files that include each header.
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
        # Most headers have no source file in their folder: a public header is
        # in <part>/include/<part>/, and the source files are in <part>/src/.
        def distance(entry: dict) -> tuple[bool, bool, str]:
            source = Path(entry["file"]).resolve()
            return (source.parent != header.parent, part_of(source) != part_of(header), entry["file"])

        return min(readers[header], key=distance)

    commands = [command_for(header, nearest(header)) for header in sorted(readers)]
    unread = sorted(header for header in tracked_headers() if header.resolve() not in readers)

    with tempfile.TemporaryDirectory(prefix="bn-header-includes-") as directory:
        (Path(directory) / "compile_commands.json").write_text(json.dumps(commands))

        def check(entry: dict) -> tuple[int, str]:
            # Turn off every check that .clang-tidy lists, except this one.
            command = [clang_tidy, "-p", directory, "--quiet", "--checks=-*,misc-include-cleaner", entry["file"]]
            result = subprocess.run(command, capture_output=True, text=True, check=False)
            # clang-tidy prints findings to standard output. Standard error has
            # only counts, unless clang-tidy could not read the file.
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
        # Python buffers standard output when it is a pipe, as in CI. Write the
        # findings out first, so that the next line comes after them.
        sys.stdout.flush()
        print(f"\nclang-tidy found problems in {failed} of the {len(commands)} headers.", file=sys.stderr)
        return 1
    print(f"{len(commands)} headers checked by clang-tidy, no findings.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
