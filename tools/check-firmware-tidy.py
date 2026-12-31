#!/usr/bin/env python3
"""Runs clang-tidy on the project's code as the firmware build compiles it.

The host build's clang-tidy run (`cmake --build --preset tidy`) covers the
portable parts, the desktop port, the tools and the tests, compiled for the
machine it runs on. This script covers what that run leaves out, with the
same rules (.clang-tidy):

  - the device code, which only the firmware build compiles: hw/esp32, the
    per-device directories next to it, and the firmware's entry point under
    app/firmware/main;
  - the portable parts once more, this time as the firmware compiles them:
    for a 32-bit processor, with the device's C and C++ libraries.

A build switch adds some files of app/firmware/main to the build. The
script examines those that OPTIONAL_SOURCES lists whether the build has
them or not. Its last lines name every other file there that the build does
not compile, since nothing examined those: run the script on a build with
their switch.

Builds for one chip compile the portable parts with the same options, so
CI examines those parts in one build for each chip, and only the device
code in the others (--device-only). With that option, the script fails if
the build compiles a portable file with a definition that the chip's other
builds may not have.

It needs a configured firmware build, for its list of the command that
compiles each file, and the clang-tidy version that tools/llvm-version
names:

    tools/idf build && tools/check-firmware-tidy.py
    tools/idf --board t5 build && tools/check-firmware-tidy.py app/firmware/build-t5

GCC compiles the firmware, for RISC-V (the X4 and the X3, and the Metalio
E-Ink 4 Plus) or for Xtensa (the T5 and the PaperS3), and clang-tidy is
clang. So the script first translates each compile command: it drops the
options that only GCC knows and the processor extensions of Espressif's own
that GCC names, tells clang the processor (from the name of the build's
compiler), and points clang at the C and C++ library headers that GCC uses
(it asks GCC where they are). It
marks ESP-IDF's and the toolchain's headers as system headers, so that
clang-tidy reports findings only for the project's own code.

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
# Where the code that only the firmware build compiles lives.
DEVICE_SOURCE_DIRS = (ROOT / "hw", FIRMWARE_MAIN)
# The desktop port is under hw/ too, but the host build compiles and checks it.
HOST_ONLY_DIRS = (ROOT / "hw" / "desktop",)

# Sources that an ordinary firmware build leaves out, and the definitions
# that a build that includes them compiles them with. The script checks them
# as if the build included them, with the options of a neighboring file.
# The files that need FreeType's headers are not here (font_stream.cpp,
# glyph_trial.cpp, reader_fonts.cpp, paragraph_check.cpp and render_check.cpp),
# because only the builds with their switches download it.
OPTIONAL_SOURCES = {
    FIRMWARE_MAIN / "clock_check.cpp": ["-DBN_CLOCK_CHECK=1"],
    FIRMWARE_MAIN / "crash_test.cpp": ["-DBN_CRASH_TEST=0", '-DBN_CRASH_TEST_NAME="fault"'],
    FIRMWARE_MAIN / "gray_check.cpp": ["-DBN_GRAY_CHECK=1"],
    FIRMWARE_MAIN / "partition_check.cpp": ["-DBN_PARTITION_CHECK=1"],
    # A synthetic responsiveness build uses its own test paths even if
    # the neighbouring file came from one of the isolated reader trials.
    FIRMWARE_MAIN / "responsiveness.cpp": [
        "-DBN_BOOK_VIEWER=1", "-DBN_BOOK_RESPONSIVENESS=1", "-UBN_GLYPH_TRIAL", "-UBN_LIVE_FONTS"
    ],
    FIRMWARE_MAIN / "tour_command.cpp": ["-DBN_BOOK_VIEWER=1", "-DBN_BOOK_TOUR=1"],
    FIRMWARE_MAIN / "window_check.cpp": ["-DBN_WINDOW_CHECK=1"],
}

# The project's definitions that every firmware build compiles the portable
# parts with alike. A definition that depends on the board or on a switch
# does not belong here: it makes the portable parts differ between builds
# for one chip, and --device-only would then leave the difference out.
SAME_IN_EVERY_BUILD = ("BN_COMMIT_TIME", "BN_UNICODE_VERSION")

# Options GCC accepts and clang does not.
GCC_ONLY_OPTIONS = {"-fno-shrink-wrap", "-fstrict-volatile-bitfields", "-fno-tree-switch-conversion"}
GCC_ONLY_PREFIXES = (
    "-specs=",
    "--specs=",
    "-mtune=",
    "-mlongcalls",
    "-mdisable-hardware-atomics",
    "-mno-cm-popret",
)
# The firmware build's own choices about which compiler warnings are errors.
# clang-tidy's rules decide that here.
WARNING_POLICY_PREFIXES = ("-Werror", "-Wno-error")

# Rules that do not suit device code, which the script turns off for device
# code only (the portable parts keep them).
#
# bugprone-invalid-enum-default-initialization: ESP-IDF's configuration
# structures are designed to be zero-initialized and then filled in. A zero
# field means "use the default", including for enumerations that have no
# member equal to zero, which is exactly what this rule objects to.
#
# misc-include-cleaner: the rule reports an include that a file does not use
# in the build it is checked in. Device code is compiled for five boards and
# under build switches that CI does not build, and an include that only
# another of those needs reads as unused here; so does a header that ESP-IDF
# requires before others (freertos/FreeRTOS.h) and the header of a setting
# that a build leaves undefined (sdkconfig.h).
DEVICE_CODE_EXEMPTIONS = "-bugprone-invalid-enum-default-initialization,-misc-include-cleaner"

# clang reads this before each source file, so that it accepts the C
# library's headers. Those headers define __noreturn as [[noreturn]] for C++
# and then use it after a function's parameters, where GCC accepts it and
# clang reports an error. The attribute's other spelling means the same and
# is valid in either place.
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
    """The compile command of one entry, with any @file of options read in."""
    arguments = entry["arguments"] if "arguments" in entry else shlex.split(entry["command"])
    expanded = []
    for argument in arguments:
        if argument.startswith("@"):
            expanded.extend(shlex.split(Path(argument[1:]).read_text()))
        else:
            expanded.append(argument)
    return expanded


def library_include_dirs(compiler: str, arguments: list[str], cache: dict) -> list[str]:
    """Where GCC finds the C and C++ library headers, for the options a file is compiled with."""
    # Only these options change the answer.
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
                # Leave out GCC's own built-in headers: clang has its own.
                if "/lib/gcc/" not in path and path not in dirs:
                    dirs.append(path)
        if not dirs:
            sys.exit(f"error: {compiler} did not report where its library headers are:\n{result.stderr}")
        cache[key] = dirs
    return cache[key]


def translate(entry: dict, build: Path, cache: dict, extra: list[str] | None = None, source: Path | None = None) -> dict:
    """One compile command, as clang-tidy can use it."""
    arguments = arguments_of(entry)
    compiler = arguments[0]
    original_source = entry["file"]
    # Without -nostdinc++, clang would add the C++ library it was installed
    # with; the firmware uses GCC's, which this function adds below.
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
            # Headers that are not ours (ESP-IDF's, and what the build
            # generated) become system headers.
            include = Path(argument[2:])
            translated.extend([argument] if is_ours(include, build) else ["-isystem", str(include)])
        elif source is not None and argument == original_source:
            translated.append(str(source))
        else:
            translated.append(argument)
    for include in library_include_dirs(compiler, arguments, cache):
        translated.extend(["-isystem", include])
    # The remaining warning options name some warnings that clang does not
    # have.
    translated.extend(["-Wno-unknown-warning-option", "-Wno-unused-command-line-argument"])
    translated.extend(extra or [])
    return {"directory": entry["directory"], "file": str(source or original_source), "arguments": translated}


def standard_architecture(argument: str) -> str:
    """A RISC-V -march= option without the vendor's own extensions, which clang does not know.

    The ESP32-S31's compiler names Espressif's extensions (xesploop, xespv) among the standard ones; an
    extension whose name begins with x is a vendor's.
    """
    name, value = argument.split("=", 1)
    parts = value.split("_")
    return name + "=" + "_".join([parts[0]] + [part for part in parts[1:] if not part.startswith("x")])


def is_ours(path: Path, build: Path) -> bool:
    """Whether a file or directory is this project's own: in the repository, and neither ESP-IDF nor build output."""
    return path.is_relative_to(ROOT) and not path.is_relative_to(ROOT / ".esp") and not path.is_relative_to(build)


def is_device_source(path: Path) -> bool:
    return any(path.is_relative_to(d) for d in DEVICE_SOURCE_DIRS) and not any(
        path.is_relative_to(d) for d in HOST_ONLY_DIRS
    )


def own_definitions(entry: dict) -> set[str]:
    """The project's definitions that a compile command has and that builds for the same chip may not share."""
    names = {argument[2:].split("=", 1)[0] for argument in arguments_of(entry) if argument.startswith("-D")}
    return {name for name in names if name.startswith("BN_") and name not in SAME_IN_EVERY_BUILD}


def main() -> int:
    parser = argparse.ArgumentParser(description="Runs clang-tidy on the project's code as the firmware build compiles it.")
    parser.add_argument("build", nargs="?", type=Path, default=DEFAULT_BUILD, help="the firmware build directory")
    parser.add_argument("-j", "--jobs", type=int, default=os.cpu_count() or 1, help="the number of files to check in parallel")
    parser.add_argument("--device-only", action="store_true", help="leave out the portable parts, which the script examines in "
                        "another build for the same chip")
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
        sys.exit(f"error: {database} does not exist. Run tools/idf build first.")
    clang_tidy = find_clang_tidy()

    entries = {Path(entry["file"]).resolve(): entry for entry in json.loads(database.read_text())}
    cache: dict = {}
    # Every source file of the project that goes into the firmware.
    ours = {path: entry for path, entry in sorted(entries.items()) if is_ours(path, build)}
    # Only the viewer and font checks build the runtime font library. Check it
    # with the full portable rules even under --device-only.
    portable = {path: entry for path, entry in ours.items()
                if not is_device_source(path) and not path.is_relative_to(ROOT / "fonts")
                and not path.is_relative_to(ROOT / "tools" / "font")}
    if options.device_only:
        for path, entry in portable.items():
            if own := own_definitions(entry):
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
        # A standalone check may have no app_main.cpp. font_stream.cpp
        # belongs to FreeType and its command lacks the platform headers.
        neighbour = next((entry for entry in neighbours if "-DESP_PLATFORM" in arguments_of(entry)), neighbours[0])
        translated.append(translate(neighbour, build, cache, definitions, source))
    device_count = sum(1 for entry in translated if is_device_source(Path(entry["file"])))
    if device_count == 0:
        sys.exit(f"error: {database} lists no device sources. Is it the firmware's build directory?")
    examined = {Path(entry["file"]).resolve() for entry in translated}
    left_out = sorted(source.name for source in FIRMWARE_MAIN.glob("*.cpp") if source not in examined)

    with tempfile.TemporaryDirectory(prefix="bn-firmware-tidy-") as directory:
        # clang finds the prelude through a system include directory, so
        # clang-tidy reports nothing in it.
        (Path(directory) / PRELUDE_NAME).write_text(PRELUDE)
        for entry in translated:
            entry["arguments"].extend(["-isystem", directory, "-include", PRELUDE_NAME])
        (Path(directory) / "compile_commands.json").write_text(json.dumps(translated))

        def check(entry: dict) -> tuple[str, int, str]:
            command = [clang_tidy, "-p", directory, "--quiet"]
            if is_device_source(Path(entry["file"])):
                command.append(f"--checks={DEVICE_CODE_EXEMPTIONS}")
            result = subprocess.run([*command, entry["file"]], capture_output=True, text=True, check=False)
            # Findings go to standard output; standard error holds only counts,
            # unless clang-tidy could not read the file at all.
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
