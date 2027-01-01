#!/usr/bin/env python3
"""Runs clang-tidy on the project's code as the firmware build compiles it.

The host build's clang-tidy run (tools/check-tidy.sh) covers the portable
parts, the desktop port, the tools, and the tests, compiled for the computer
that runs it. This script uses the same rules (.clang-tidy), and covers the
rest:

  - the device code, which only the firmware build compiles: hw/esp32, the
    directories beside it for each device, and the firmware's entry point in
    app/firmware/main;
  - the portable parts again, compiled for the device's 32-bit processor with
    its C and C++ libraries.

Some files in app/firmware/main are only in a build with a switch. The
script examines the files that OPTIONAL_SOURCES lists in every build. At its
end it names each other file there that the build does not compile. To
examine such a file, run the script on a build with the file's switch.

CI examines the portable parts once per chip, and again with both jobs on
each dual-core chip. The other builds use --device-only. With that option,
the script rejects definitions in portable code that the corresponding
build for the same chip may not have.

The script needs the clang-tidy version that tools/llvm-version names, and a
firmware build, which lists the command that compiles each file:

    tools/idf build && tools/check-firmware-tidy.py
    tools/idf --board t5 build && tools/check-firmware-tidy.py app/firmware/build-t5

GCC compiles the firmware, for RISC-V or for Xtensa, but clang-tidy reads
code as clang does. So the script first translates each compile command. It
removes the options and the names of processor extensions that clang does
not accept, and adds the processor, which it finds from the name of the
build's compiler. It also adds the folders of the C and C++ library headers,
which it gets from GCC. It marks those headers and ESP-IDF's as system
headers, so that clang-tidy reports findings only for the project's own code.

Set CLANG_TIDY to use a specific clang-tidy.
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
DEFAULT_BUILD = ROOT / "app" / "firmware" / "build"

FIRMWARE_MAIN = ROOT / "app" / "firmware" / "main"
# The folders of the code that only the firmware build compiles.
DEVICE_SOURCE_DIRS = (ROOT / "hw", FIRMWARE_MAIN)
# The desktop port, which is in hw/ too, but which the host build checks.
HOST_ONLY_DIRS = (ROOT / "hw" / "desktop",)

# Source files that only a build with a switch compiles, and the definitions
# that such a build gives them. The script checks them in every build, with the
# options of another file in their folder. The files that need FreeType's
# headers are not here (font_stream.cpp, glyph_trial.cpp, reader_fonts.cpp,
# paragraph_check.cpp, and render_check.cpp), because only the builds with
# their switches download FreeType.
OPTIONAL_SOURCES = {
    FIRMWARE_MAIN / "clock_check.cpp": ["-DBN_CLOCK_CHECK=1"],
    FIRMWARE_MAIN / "crash_test.cpp": ["-DBN_CRASH_TEST=0", '-DBN_CRASH_TEST_NAME="fault"'],
    FIRMWARE_MAIN / "gray_check.cpp": ["-DBN_GRAY_CHECK=1"],
    FIRMWARE_MAIN / "partition_check.cpp": ["-DBN_PARTITION_CHECK=1"],
    # A responsiveness build never has the definitions of the font trials. The
    # command that the script borrows from another file may have them.
    FIRMWARE_MAIN / "responsiveness.cpp": [
        "-DBN_BOOK_VIEWER=1", "-DBN_BOOK_RESPONSIVENESS=1", "-UBN_GLYPH_TRIAL", "-UBN_LIVE_FONTS"
    ],
    FIRMWARE_MAIN / "tour_command.cpp": ["-DBN_BOOK_VIEWER=1", "-DBN_BOOK_TOUR=1"],
    FIRMWARE_MAIN / "window_check.cpp": ["-DBN_WINDOW_CHECK=1"],
}

# The project's definitions that are the same in every firmware build of the
# portable parts. Do not add a definition that depends on the board or on a
# switch: the portable parts would then differ between builds for one chip, and
# --device-only would hide the difference.
SAME_IN_EVERY_BUILD = ("BN_COMMIT_TIME", "BN_UNICODE_VERSION")

# Options that GCC accepts and clang does not.
GCC_ONLY_OPTIONS = {"-fno-shrink-wrap", "-fstrict-volatile-bitfields", "-fno-tree-switch-conversion"}
GCC_ONLY_PREFIXES = (
    "-specs=",
    "--specs=",
    "-mtune=",
    "-mlongcalls",
    "-mdisable-hardware-atomics",
    "-mno-cm-popret",
)
# Options that decide which compiler warnings are errors in the firmware's
# build. The script removes them, because .clang-tidy decides which findings
# are errors.
WARNING_POLICY_PREFIXES = ("-Werror", "-Wno-error")

# Rules that the script turns off for device code only.
#
# bugprone-invalid-enum-default-initialization: code zero-initializes ESP-IDF's
# configuration structures and then fills them in, as ESP-IDF intends. A zero
# field selects the default, even if its enumeration has no member equal to
# zero, which this rule reports.
#
# misc-include-cleaner: the rule reports an include that a file does not use in
# the build that the script checks. In device code, the build for another board
# or with another switch may need the include. The rule also reports a header
# that ESP-IDF requires before others (freertos/FreeRTOS.h), and sdkconfig.h
# where the build leaves a setting undefined.
DEVICE_CODE_EXEMPTIONS = "-bugprone-invalid-enum-default-initialization,-misc-include-cleaner"

# A header that clang reads before each source file, so that it accepts the C
# library's headers. For C++, those headers define __noreturn as [[noreturn]],
# and use it after a function's parameters, where clang rejects it and GCC does
# not. The attribute's other spelling is valid in both places.
PRELUDE_NAME = "bn_firmware_tidy_prelude.h"
PRELUDE = """\
#include <sys/cdefs.h>
#undef __noreturn
#define __noreturn __attribute__((__noreturn__))
"""


def find_clang_tidy() -> str:
    major = (ROOT / "tools" / "llvm-version").read_text().strip()
    candidates = [
        os.environ.get("CLANG_TIDY", ""),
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


def arguments_of(entry: dict) -> list[str]:
    """Returns the compile command of an entry, with the options from any @file in place of its name."""
    arguments = entry["arguments"] if "arguments" in entry else shlex.split(entry["command"])
    expanded = []
    for argument in arguments:
        if argument.startswith("@"):
            expanded.extend(shlex.split(Path(argument[1:]).read_text()))
        else:
            expanded.append(argument)
    return expanded


def library_include_dirs(compiler: str, arguments: list[str], cache: dict) -> list[str]:
    """Returns the folders where GCC finds the C and C++ library headers for the options of a compile command."""
    # Only these options affect the folders.
    relevant = tuple(a for a in arguments if a.startswith(("-march=", "-mabi=", "-specs=", "--specs=", "-fno-rtti")))
    key = (compiler, relevant)
    if key not in cache:
        result = subprocess.run(
            [compiler, *relevant, "-E", "-x", "c++", "-v", os.devnull], capture_output=True, text=True, check=False
        )
        dirs: list[str] = []
        listing = False
        for line in result.stderr.splitlines():
            if "search starts here" in line:
                listing = True
            elif "End of search list" in line:
                break
            elif listing and line.startswith(" "):
                path = os.path.normpath(line.strip())
                # Leave out GCC's built-in headers, because clang has others.
                if "/lib/gcc/" not in path and path not in dirs:
                    dirs.append(path)
        if not dirs:
            sys.exit(f"error: {compiler} did not report where its library headers are:\n{result.stderr}")
        cache[key] = dirs
    return cache[key]


def translate(entry: dict, build: Path, cache: dict, extra: list[str] | None = None, source: Path | None = None) -> dict:
    """Translates a compile command for clang-tidy. Given `source` and `extra`, makes the command for that file
    instead, with those options added."""
    arguments = arguments_of(entry)
    compiler = arguments[0]
    original_source = entry["file"]
    # Without -nostdinc++, clang would use the C++ library of its own
    # installation. This function adds GCC's below.
    target = "xtensa" if "xtensa" in Path(compiler).name else "riscv32-esp-elf"
    translated = ["clang++", f"--target={target}", "-nostdinc++"]
    skip_next = False
    for argument in arguments[1:]:
        if skip_next:
            skip_next = False
        elif argument == "-o":
            skip_next = True
        elif argument in GCC_ONLY_OPTIONS or argument.startswith(GCC_ONLY_PREFIXES + WARNING_POLICY_PREFIXES):
            pass
        elif argument.startswith("-march="):
            translated.append(standard_architecture(argument))
        elif argument.startswith("-I"):
            # Make ESP-IDF's headers and the generated ones system headers.
            include = Path(argument[2:])
            translated.extend([argument] if is_ours(include, build) else ["-isystem", str(include)])
        elif source is not None and argument == original_source:
            translated.append(str(source))
        else:
            translated.append(argument)
    for include in library_include_dirs(compiler, arguments, cache):
        translated.extend(["-isystem", include])
    # Some of the other warning options are for warnings that clang does not
    # have.
    translated.extend(["-Wno-unknown-warning-option", "-Wno-unused-command-line-argument"])
    translated.extend(extra or [])
    return {"directory": entry["directory"], "file": str(source or original_source), "arguments": translated}


def standard_architecture(argument: str) -> str:
    """Removes the vendor's extensions from a RISC-V -march= option, because clang does not accept them.

    Their names begin with x, such as Espressif's xesploop and xespv, which
    the ESP32-S31's commands have.
    """
    name, value = argument.split("=", 1)
    parts = value.split("_")
    return name + "=" + "_".join([parts[0]] + [part for part in parts[1:] if not part.startswith("x")])


def is_ours(path: Path, build: Path) -> bool:
    """Returns whether a file or a directory is the project's own: in the repository, and not ESP-IDF's or made by
    the build."""
    return path.is_relative_to(ROOT) and not path.is_relative_to(ROOT / ".esp") and not path.is_relative_to(build)


def is_device_source(path: Path) -> bool:
    return any(path.is_relative_to(d) for d in DEVICE_SOURCE_DIRS) and not any(
        path.is_relative_to(d) for d in HOST_ONLY_DIRS
    )


def covered_by_t5_jobs(build: Path) -> bool:
    """CI checks the portable code of the ESP32-S3 viewer with both jobs on the T5."""
    cache = build / "CMakeCache.txt"
    if not cache.is_file():
        return False
    settings = set(cache.read_text(encoding="utf-8").splitlines())
    return {"IDF_TARGET:STRING=esp32s3", "BN_BOOK_VIEWER:BOOL=ON",
            "BN_PICTURE_JOBS:BOOL=ON", "BN_IMPORT_JOBS:BOOL=ON"} <= settings


def own_definitions(entry: dict, jobs: bool) -> set[str]:
    """Returns the project's definitions that the build checking the portable code may not have."""
    # A file may belong to a library that uses only one of the two workers.
    covered = {"-DBN_PICTURE_JOBS=1", "-DBN_IMPORT_JOBS=1"} if jobs else set()
    names = {argument[2:].split("=", 1)[0] for argument in arguments_of(entry)
             if argument.startswith("-D") and argument not in covered}
    return {name for name in names if name.startswith("BN_") and name not in SAME_IN_EVERY_BUILD}


def main() -> int:
    parser = argparse.ArgumentParser(description="Runs clang-tidy on the project's code as the firmware build compiles it.")
    parser.add_argument("build", nargs="?", type=Path, default=DEFAULT_BUILD, help="the firmware build directory")
    parser.add_argument("-j", "--jobs", type=int, default=os.cpu_count() or 1, help="the number of files to check in parallel")
    parser.add_argument("--device-only", action="store_true", help="leave out the portable parts, which the script examines in "
                        "another build for the same chip")
    options = parser.parse_args()
    # Wait for a turn among the machine's heavy checks (docs/checks.md). The
    # script starts again from the top when it gets one.
    if "heavy" not in os.environ.get("BN_QUEUE_HELD", "").split(":"):
        here = Path(__file__).resolve()
        os.execv(sys.executable, [sys.executable, str(here.parent / "queued"), sys.executable, str(here), *sys.argv[1:]])

    build = options.build.resolve()
    database = build / "compile_commands.json"
    if not database.is_file():
        sys.exit(f"error: {database} does not exist. Run tools/idf build first.")
    clang_tidy = find_clang_tidy()

    entries = {Path(entry["file"]).resolve(): entry for entry in json.loads(database.read_text())}
    cache: dict = {}
    # Every source file of the project that the build compiles.
    ours = {path: entry for path, entry in sorted(entries.items()) if is_ours(path, build)}
    # The runtime font library is not in `portable`, so the script checks it
    # even with --device-only: the build that examines the portable parts may
    # not have it. It gets all the rules.
    portable = {path: entry for path, entry in ours.items()
                if not is_device_source(path) and not path.is_relative_to(ROOT / "fonts")
                and not path.is_relative_to(ROOT / "tools" / "font")}
    if options.device_only:
        jobs = covered_by_t5_jobs(build)
        for path, entry in portable.items():
            if own := own_definitions(entry, jobs):
                sys.exit(f"error: this build compiles {path.relative_to(ROOT)} with {', '.join(sorted(own))}, which another build for "
                         "its chip may not have. Run the script without --device-only, or add a definition that is the same in "
                         "every build to SAME_IN_EVERY_BUILD.")
        ours = {path: entry for path, entry in ours.items() if path not in portable}
    translated = [translate(entry, build, cache) for entry in ours.values()]
    for source, definitions in OPTIONAL_SOURCES.items():
        if source in entries or not source.is_file():
            continue
        neighbours = [entry for path, entry in sorted(entries.items()) if path.parent == source.parent]
        if not neighbours:
            sys.exit(f"error: {database} compiles no file in {source.parent}, so the script has no options to check {source.name} with")
        # Choose a command that has ESP-IDF's headers. font_stream.cpp is part
        # of FreeType's library, and its command does not have them.
        neighbour = next((entry for entry in neighbours if "-DESP_PLATFORM" in arguments_of(entry)), neighbours[0])
        translated.append(translate(neighbour, build, cache, definitions, source))
    device_count = sum(1 for entry in translated if is_device_source(Path(entry["file"])))
    if device_count == 0:
        sys.exit(f"error: {database} lists no device sources. Is it the firmware's build directory?")
    examined = {Path(entry["file"]).resolve() for entry in translated}
    left_out = sorted(source.name for source in FIRMWARE_MAIN.glob("*.cpp") if source not in examined)

    with tempfile.TemporaryDirectory(prefix="bn-firmware-tidy-") as directory:
        # Put the prelude in a system include directory, so that clang-tidy
        # reports nothing about it.
        (Path(directory) / PRELUDE_NAME).write_text(PRELUDE)
        for entry in translated:
            entry["arguments"].extend(["-isystem", directory, "-include", PRELUDE_NAME])
        (Path(directory) / "compile_commands.json").write_text(json.dumps(translated))

        def check(entry: dict) -> tuple[str, int, str]:
            command = [clang_tidy, "-p", directory, "--quiet"]
            if is_device_source(Path(entry["file"])):
                command.append(f"--checks={DEVICE_CODE_EXEMPTIONS}")
            result = subprocess.run([*command, entry["file"]], capture_output=True, text=True, check=False)
            # clang-tidy prints findings to standard output. Standard error has
            # only counts, unless clang-tidy could not read the file.
            output = result.stdout if result.stdout.strip() else (result.stderr if result.returncode != 0 else "")
            return entry["file"], result.returncode, output

        failed = 0
        with concurrent.futures.ThreadPoolExecutor(max_workers=max(options.jobs, 1)) as pool:
            for source, status, output in pool.map(check, translated):
                if status != 0 or output.strip():
                    failed += 1
                    print(output.replace(str(ROOT) + os.sep, "").rstrip())

    if left_out:
        print(f"Not examined, because only a build with their switch compiles them: {', '.join(left_out)} "
              f"in {FIRMWARE_MAIN.relative_to(ROOT)}.")
    if options.device_only:
        print(f"Not examined, because of --device-only: the {len(portable)} source files of the portable parts.")
    summary = f"{len(translated)} firmware source files ({device_count} of them device code)"
    if failed:
        print(f"\nclang-tidy found problems in {failed} of the {summary}.", file=sys.stderr)
        return 1
    print(f"{summary} checked by clang-tidy, no findings.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
