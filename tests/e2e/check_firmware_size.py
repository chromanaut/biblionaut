#!/usr/bin/env python3
"""End-to-end check of tools/check-firmware-size.py, run by CTest.

tools/check-firmware-size.py fails a firmware build that needs more flash
or RAM than its limits allow. This test passes it builds, size reports and
limits that the test writes in the forms that CMake, ESP-IDF and the
repository write them, and checks what the tool promises:

  - a build within its limits passes, and prints its figures and limits,
    reading the RAM from an ESP32-S3's report as from an ESP32-C3's;
  - a build over a limit, of either figure, fails, and the tool names the
    figure, its size and its limit, and gives the line that would raise
    the limit;
  - a build's switches decide which limits are its own: the settings in
    its CMakeCache.txt whose value differs from what its CMakeLists.txt
    declares, a BOOL however CMake writes it, and never the path of a file
    or a folder, or a setting that nothing declares;
  - a build with switches and no limits of its own passes and reports that
    it has none; the firmware with no switches fails if either figure has
    no limit;
  - with --require-limits, any build that has no limit for a figure fails,
    whether nobody gave it one, its limit names its switch wrongly, or a
    setting's default has changed, and a build within its limits passes;
  - a report that the tool cannot read, a limits file that it cannot read
    (one with two limits on adjacent lines among them) and a build
    directory with no build fail, and the tool reports why.

  check_firmware_size.py TOOLS_FOLDER WORK_FOLDER
"""

from __future__ import annotations

import json
import shutil
import subprocess
import sys
from pathlib import Path

# The declarations of a firmware's CMakeLists.txt, written as
# app/firmware's are: a switch's default is the declared value, or OFF
# where none is declared.
DECLARATIONS = """\
option(BN_BOOK_CHECK "Read every book on the SD card at start and at each press of Power" OFF)
option(BN_BOOK_VIEWER "Show the books in the bundles on the SD card set in the fonts partition's faces" OFF)
set(BN_CRASH_TEST "" CACHE STRING
    "Crash on purpose after ten seconds: fault, abort, oom, stack or hang. Empty: never.")
set(BN_FONTS_IMAGE "" CACHE FILEPATH "The fonts image that the target fonts-flash writes to the fonts partition")
set(BN_POWER_CHECK_STOP_MV "3400" CACHE STRING
    "With BN_POWER_CHECK: the battery voltage, in millivolts, under which the device is switched off.")
"""

# A CMakeCache.txt as an ESP-IDF build writes it, with no switches.
CACHE = """\
# This is the CMakeCache file.
//With BN_POWER_CHECK: the battery voltage, in millivolts, under which the device is switched off.
BN_BOOK_CHECK:BOOL=OFF
BN_BOOK_VIEWER:BOOL=OFF
BN_CRASH_TEST:STRING=
BN_DOWNLOADS:PATH=/somewhere/.downloads
BN_FONTS_IMAGE:FILEPATH=/somewhere/fonts.bnfn
BN_POWER_CHECK_STOP_MV:STRING=3400
BN_TRACE_LEVEL:STRING=
BN_CRASH_TEST-STRINGS:INTERNAL=;fault;abort;oom;stack;hang
IDF_TARGET:STRING=esp32c3
PYTHON:UNINITIALIZED=/somewhere/python
CMAKE_HOME_DIRECTORY:INTERNAL={project}
"""

LIMITS = """\
# The firmware with no switches.
image 393216

dram 75776

# With the book viewer.
image 589824 -DBN_BOOK_VIEWER=ON
# A limit's line may end in a comment.
dram 75776 -DBN_BOOK_VIEWER=ON  # as the other
"""


def report(image: int, dram: int) -> str:
    """A report as idf.py size --format json2 writes one for an ESP32-C3."""
    return json.dumps(
        {
            "version": "1.2",
            "total_size": image,
            "layout": [
                {"name": "Flash Code", "total": 0, "used": 222420, "free": 0, "parts": {".text": {"size": 222420}}},
                {
                    "name": "DRAM",
                    "total": 321296,
                    "used": dram,
                    "free": 321296 - dram,
                    "parts": {".text": {"size": 44688}, ".bss": {"size": 17768}, ".data": {"size": dram - 62456}},
                },
                {"name": "RTC SLOW", "total": 8192, "used": 1976, "free": 6216, "parts": {".rtc_noinit": {"size": 1896}}},
            ],
        },
        indent=4,
    )


def main() -> int:
    if len(sys.argv) != 3:
        print("usage: check_firmware_size.py TOOLS_FOLDER WORK_FOLDER", file=sys.stderr)
        return 2
    tools = Path(sys.argv[1])
    work = Path(sys.argv[2])
    shutil.rmtree(work, ignore_errors=True)
    project = work / "project"
    project.mkdir(parents=True)
    (project / "CMakeLists.txt").write_text(DECLARATIONS, encoding="utf-8")
    plain = CACHE.format(project=project)
    viewer = plain.replace("BN_BOOK_VIEWER:BOOL=OFF", "BN_BOOK_VIEWER:BOOL=ON")
    failures = []
    count = 0

    def expect(
        what: str,
        passes: bool,
        says: list[str],
        *,
        size: str = report(338185, 73305),
        cache: str | None = plain,
        limits: str = LIMITS,
        options: tuple[str, ...] = (),
    ) -> None:
        nonlocal count
        count += 1
        case = work / f"case{count}"
        build = case / "build"
        build.mkdir(parents=True)
        if cache is not None:
            (build / "CMakeCache.txt").write_text(cache, encoding="utf-8")
        (case / "size.json").write_text(size, encoding="utf-8")
        (case / "size-limits").write_text(limits, encoding="utf-8")
        result = subprocess.run(
            [
                sys.executable,
                str(tools / "check-firmware-size.py"),
                *options,
                "--limits",
                str(case / "size-limits"),
                "--report",
                str(case / "size.json"),
                str(build),
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        if (result.returncode == 0) != passes:
            failures.append(f"{what}: exit status {result.returncode}\n{result.stdout}{result.stderr}")
            return
        said = result.stdout if passes else result.stderr
        if passes and result.stderr:
            failures.append(f"{what}: passed, but printed errors\n{result.stderr}")
        for words in says:
            if words not in said:
                failures.append(f"{what}: does not say {words!r}\n{said}")

    expect(
        "within its limits",
        True,
        ["The firmware is within its limits", "image  338185 bytes, of 393216", "dram    73305 bytes, of 75776"],
    )
    expect(
        "at its limits exactly",
        True,
        ["The firmware is within its limits"],
        size=report(393216, 75776),
    )
    expect(
        "the image over its limit",
        False,
        [
            "The firmware is over its limit for image in",
            "image  400000 bytes, over its limit of 393216 (line 2) by 6784",
            "dram    73305 bytes, of 75776",
            "raise the limit",
            "32768 bytes for image",
            "  image 458752\n",
        ],
        size=report(400000, 73305),
    )
    expect(
        "the RAM over its limit",
        False,
        ["dram    76000 bytes, over its limit of 75776 (line 4) by 224", "2048 bytes for dram", "  dram 79872\n"],
        size=report(338185, 76000),
    )
    expect(
        "both over their limits",
        False,
        [
            "The firmware is over its limits for image and dram in",
            "(32768 bytes for image and 2048 bytes for dram)",
            "  image 458752\n  dram 79872\n",
        ],
        size=report(400000, 76000),
    )
    expect(
        "the book viewer within its own limits, past the other firmware's",
        True,
        [
            "The firmware built with -DBN_BOOK_VIEWER=ON is within its limits",
            "image  545071 bytes, of 589824",
            "dram    73509 bytes, of 75776",
        ],
        size=report(545071, 73509),
        cache=viewer,
    )
    expect(
        "the book viewer over its own limit",
        False,
        [
            "The firmware built with -DBN_BOOK_VIEWER=ON is over its limit for image in",
            "image  600000 bytes, over its limit of 589824 (line 7) by 10176",
            "  image 655360 -DBN_BOOK_VIEWER=ON\n",
        ],
        size=report(600000, 73509),
        cache=viewer,
    )
    expect(
        "a BOOL switch written as CMake may write it",
        True,
        ["The firmware built with -DBN_BOOK_VIEWER=ON is within its limits"],
        size=report(545071, 73509),
        cache=plain.replace("BN_BOOK_VIEWER:BOOL=OFF", "BN_BOOK_VIEWER:BOOL=TRUE"),
    )
    expect(
        "a limit naming its switch as CMake may write it",
        True,
        ["The firmware built with -DBN_BOOK_VIEWER=ON is within its limits", "image  545071 bytes, of 589824"],
        size=report(545071, 73509),
        cache=viewer,
        limits=LIMITS.replace("image 589824 -DBN_BOOK_VIEWER=ON", "image 589824 -DBN_BOOK_VIEWER=1"),
    )
    expect(
        "settings at their defaults however CMake writes them, and one declared nowhere",
        True,
        ["The firmware is within its limits"],
        cache=plain.replace("BN_BOOK_CHECK:BOOL=OFF", "BN_BOOK_CHECK:BOOL=NO") + "BN_UNUSED:UNINITIALIZED=ON\n",
    )
    expect(
        "a build with no limits of its own",
        True,
        [
            "The firmware built with -DBN_BOOK_CHECK=ON -DBN_CRASH_TEST=abort has no limits of its own",
            "and is not checked",
            "image  700000 bytes\n",
            "dram    80000 bytes\n",
        ],
        size=report(700000, 80000),
        cache=plain.replace("BN_BOOK_CHECK:BOOL=OFF", "BN_BOOK_CHECK:BOOL=ON").replace(
            "BN_CRASH_TEST:STRING=\n", "BN_CRASH_TEST:STRING=abort\n"
        ),
    )
    expect(
        "a setting other than its declared default, and one declared nowhere",
        True,
        ["The firmware built with -DBN_POWER_CHECK_STOP_MV=3300 -DBN_TRACE_LEVEL=1 has no limits of its own"],
        cache=plain.replace("STOP_MV:STRING=3400", "STOP_MV:STRING=3300").replace(
            "BN_TRACE_LEVEL:STRING=\n", "BN_TRACE_LEVEL:STRING=1\n"
        ),
    )
    expect(
        "the firmware with no switches without a limit for a figure",
        False,
        ["The firmware has no limit for dram", "dram    73305 bytes, with no limit", "Give it one there", "  dram 75776\n"],
        limits=LIMITS.replace("dram 75776\n", ""),
    )
    expect(
        "a build with switches with a limit for one figure",
        True,
        ["is within its limits", "image  545071 bytes, of 589824", "dram    73509 bytes, with no limit"],
        size=report(545071, 73509),
        cache=viewer,
        limits=LIMITS.replace("dram 75776 -DBN_BOOK_VIEWER=ON  # as the other\n", ""),
    )
    # With --require-limits, as CI runs the script.
    require = ("--require-limits",)
    expect(
        "the book viewer within its limits, which it must have",
        True,
        ["The firmware built with -DBN_BOOK_VIEWER=ON is within its limits", "dram    73509 bytes, of 75776"],
        size=report(545071, 73509),
        cache=viewer,
        options=require,
    )
    expect(
        "a build that must have limits and has none",
        False,
        [
            "The firmware built with -DBN_BOOK_CHECK=ON has no limit for image or dram in",
            "image 3000000 bytes, with no limit",
            "Give it one there, or, if a limit there is meant for this build, correct the switches that its line names",
            "  image 3047424 -DBN_BOOK_CHECK=ON\n  dram 79872 -DBN_BOOK_CHECK=ON\n",
        ],
        size=report(3000000, 76000),
        cache=plain.replace("BN_BOOK_CHECK:BOOL=OFF", "BN_BOOK_CHECK:BOOL=ON"),
        options=require,
    )
    expect(
        "a build that must have limits, whose limits misspell its switch",
        False,
        ["The firmware built with -DBN_BOOK_VIEWER=ON has no limit for image or dram in"],
        size=report(545071, 73509),
        cache=viewer,
        limits=LIMITS.replace("-DBN_BOOK_VIEWER=ON", "-DBN_BOOK_VIEW=ON"),
        options=require,
    )
    expect(
        "a build that must have limits, with one limit's switch misspelled",
        False,
        ["The firmware built with -DBN_BOOK_VIEWER=ON has no limit for dram in", "image  545071 bytes, of 589824"],
        size=report(545071, 73509),
        cache=viewer,
        limits=LIMITS.replace("dram 75776 -DBN_BOOK_VIEWER=ON", "dram 75776 -DBN_BOOK_VIEW=ON"),
        options=require,
    )
    expect(
        "a build that must have limits, with a setting whose default has changed",
        False,
        ["The firmware built with -DBN_TRACE_LEVEL=2 has no limit for image or dram in"],
        cache=plain.replace("BN_TRACE_LEVEL:STRING=\n", "BN_TRACE_LEVEL:STRING=2\n"),
        options=require,
    )

    expect("a report that is not JSON", False, ["is not a report of idf.py size --format json2", "it is not JSON"], size="{")
    expect(
        "a report of another version",
        False,
        ["its version is not 1"],
        size=report(338185, 73305).replace('"1.2"', '"2.0"'),
    )
    expect(
        "an ESP32-S3's report, whose DRAM is DIRAM",
        True,
        ["The firmware is within its limits", "dram    73305 bytes, of 75776"],
        size=report(338185, 73305).replace('"DRAM"', '"DIRAM"'),
    )
    expect(
        "a report with no DRAM",
        False,
        ["it has no DRAM used"],
        size=report(338185, 73305).replace('"DRAM"', '"IRAM"'),
    )
    expect(
        "a report with no image size",
        False,
        ["it has no total_size"],
        size=report(338185, 73305).replace('"total_size"', '"image_size"'),
    )
    expect(
        "two limits on lines next to each other",
        False,
        ["line 3 is a limit on the line after another limit", "two pull requests that raise different limits would conflict"],
        limits=LIMITS.replace("393216\n\n", "393216\n"),
    )
    expect(
        "a line that is not a limit",
        False,
        ["line 2 is not a limit"],
        limits=LIMITS.replace("image 393216", "flash 393216"),
    )
    expect(
        "a switch not written as one",
        False,
        ["line 7: BN_BOOK_VIEWER=ON is not a switch"],
        limits=LIMITS.replace("image 589824 -DBN_BOOK_VIEWER=ON", "image 589824 BN_BOOK_VIEWER=ON"),
    )
    expect(
        "two limits for one figure of one build",
        False,
        ["line 9 gives dram a second limit, after line 4"],
        limits=LIMITS.replace("-DBN_BOOK_VIEWER=ON  # as the other", ""),
    )
    expect("a build directory with no build", False, ["has no CMakeCache.txt"], cache=None)
    expect(
        "a build that does not say what it was configured from",
        False,
        ["does not name the directory it was configured from"],
        cache=plain.replace(f"CMAKE_HOME_DIRECTORY:INTERNAL={project}\n", ""),
    )

    if failures:
        print("\n\n".join(failures), file=sys.stderr)
        return 1
    print(f"check-firmware-size.py: {count} cases passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
