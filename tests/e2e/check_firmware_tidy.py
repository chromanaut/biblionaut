#!/usr/bin/env python3
"""Tests tools/check-firmware-tidy.py. CTest runs it.

tools/check-firmware-tidy.py runs clang-tidy on the project's code with the
compile commands of a firmware build. This script writes a small project, its
compile commands, and two programs in place of the compiler and clang-tidy. The
clang-tidy program records the files that it receives, which shows what the tool
examines. CI runs the tool with the real programs after it builds each firmware.

  check_firmware_tidy.py TOOLS_FOLDER WORK_FOLDER
"""

from __future__ import annotations

import json
import shutil
import subprocess
import sys
from pathlib import Path

sys.dont_write_bytecode = True  # Keeps Python from writing compiled copies of the tests' modules.

from support import Failure, environment_with, expect  # noqa: E402

COMPILER = """\
#!{python}
import sys
print('''#include <...> search starts here:
 /toolchain/include/c++
End of search list.''', file=sys.stderr)
"""

CLANG_TIDY = """\
#!{python}
import json, pathlib, sys
if "--version" in sys.argv:
    print("LLVM version {major}.1.0")
    sys.exit()
source = sys.argv[-1]
commands = json.loads((pathlib.Path(sys.argv[sys.argv.index("-p") + 1]) / "compile_commands.json").read_text())
arguments = next(entry["arguments"] for entry in commands if entry["file"] == source)
with open({log!r}, "a", encoding="utf-8") as log:
    log.write(json.dumps([source, arguments]) + "\\n")
if "FINDING" in pathlib.Path(source).read_text(encoding="utf-8"):
    print(source + ":1:1: error: a finding")
    sys.exit(1)
"""

# OPTIONAL has files of app/firmware/main that the tool examines in every build,
# each with the definition of the switch that adds it to a build. The tool
# examines the files in OTHERS only if the build compiles them.
OPTIONAL = {"crash_test.cpp": "-DBN_CRASH_TEST=0", "gray_check.cpp": "-DBN_GRAY_CHECK=1",
            "partition_check.cpp": "-DBN_PARTITION_CHECK=1", "responsiveness.cpp": "-DBN_BOOK_RESPONSIVENESS=1",
            "tour_command.cpp": "-DBN_BOOK_TOUR=1", "window_check.cpp": "-DBN_WINDOW_CHECK=1"}
OTHERS = ("font_stream.cpp", "glyph_trial.cpp", "paragraph_check.cpp", "reader_fonts.cpp", "render_check.cpp")


class Project:
    """A project with a firmware build, and a record of the files that the tool
    examined in it.
    """

    def __init__(self, tools: Path, work: Path) -> None:
        self.root = work / "project"
        self.main = self.root / "app" / "firmware" / "main"
        self.build = self.root / "app" / "firmware" / "build"
        self.log = work / "examined"
        for folder in (self.root / "tools", self.root / "core", self.root / "hw", self.root / ".esp", self.main, self.build):
            folder.mkdir(parents=True)
        for name in ("check-firmware-tidy.py", "clang_tidy.py", "llvm-version"):
            shutil.copy(tools / name, self.root / "tools" / name)
        self.compiler = self.program(work / "riscv32-esp-elf-g++", COMPILER.format(python=sys.executable))
        major = (tools / "llvm-version").read_text().strip()
        self.clang_tidy = self.program(work / "clang-tidy", CLANG_TIDY.format(python=sys.executable, major=major, log=str(self.log)))
        self.compiled = [self.root / "core" / "clock.cpp", self.root / "hw" / "display.cpp", self.main / "app_main.cpp"]
        for source in (*self.compiled, self.root / ".esp" / "idf.cpp", *(self.main / name for name in (*OPTIONAL, *OTHERS))):
            source.write_text("int one = 1;\n", encoding="utf-8")

    @staticmethod
    def program(path: Path, text: str) -> Path:
        path.write_text(text, encoding="utf-8")
        path.chmod(0o755)
        return path

    def examine(self, *more: Path, options: tuple[str, ...] = (), portable: tuple[str, ...] = ()) -> tuple[subprocess.CompletedProcess[str], dict[Path, list[str]]]:
        """Runs the tool, with `options`, on a build that compiles a file of
        ESP-IDF, the files in `compiled`, and the files in `more`.

        The build compiles the portable file with the options in `portable`.
        Returns the run, and the options that clang-tidy received for each file.
        """
        entries = [{"directory": str(self.build), "file": str(source),
                    "arguments": [str(self.compiler), *(portable if source == self.compiled[0] else ()),
                                  *(["-DESP_PLATFORM"] if source.name == "shaping_check.cpp" else []), "-c", str(source)]}
                   for source in (self.root / ".esp" / "idf.cpp", *self.compiled, *more)]
        (self.build / "compile_commands.json").write_text(json.dumps(entries), encoding="utf-8")
        self.log.write_text("", encoding="utf-8")
        ran = subprocess.run([sys.executable, str(self.root / "tools" / "check-firmware-tidy.py"), str(self.build), *options],
                             capture_output=True, text=True, check=False,
                             env=environment_with({"CLANG_TIDY": self.clang_tidy, "BN_QUEUE_HELD": "heavy"}))
        lines = [json.loads(line) for line in self.log.read_text(encoding="utf-8").splitlines()]
        examined = {Path(source): arguments for source, arguments in lines}
        expect(len(examined) == len(lines), f"the script examines a file twice: {sorted(source for source, _ in lines)}")
        return ran, examined


def named(ran: subprocess.CompletedProcess[str]) -> list[str]:
    """Returns the files that the tool reports as not examined."""
    lines = [line for line in ran.stdout.splitlines() if line.startswith("Not examined")]
    expect(len(lines) <= 1, f"the script has several lists of files that it did not examine: {lines}")
    return lines[0].split(": ", 1)[1].removesuffix(" in app/firmware/main.").split(", ") if lines else []


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    work = Path(sys.argv[2]).resolve()
    shutil.rmtree(work, ignore_errors=True)
    try:
        project = Project(Path(sys.argv[1]).resolve(), work)
        usual = {*project.compiled, *(project.main / name for name in OPTIONAL)}

        ran, examined = project.examine()
        expect(ran.returncode == 0, f"a build with nothing to find exits with {ran.returncode}: {ran.stdout}{ran.stderr}")
        expect(set(examined) == usual, f"the script examines {sorted(map(str, examined))}, and the build and its table hold "
               f"{sorted(map(str, usual))}")
        for name, definition in OPTIONAL.items():
            expect(definition in examined[project.main / name], f"the script examines {name} without {definition}")
        response = examined[project.main / "responsiveness.cpp"]
        expect("-UBN_LIVE_FONTS" in response and "-UBN_GLYPH_TRIAL" in response,
               f"the responsiveness check can inherit the reader trial's card paths: {response}")
        expect(named(ran) == list(OTHERS), f"the script names {named(ran)} as not examined, and not {OTHERS}")

        # The build of the standalone shaping check has no app_main.cpp, and it
        # compiles font_stream.cpp with FreeType's options. The tool must not
        # give those options to the optional files.
        shaping = project.main / "shaping_check.cpp"
        shaping.write_text("int shaping = 1;\n", encoding="utf-8")
        main_source = project.compiled[-1]
        project.compiled[-1] = shaping
        ran, examined = project.examine(project.main / "font_stream.cpp")
        project.compiled[-1] = main_source
        shaping.unlink()
        expect(ran.returncode == 0 and "-DESP_PLATFORM" in examined[project.main / "gray_check.cpp"],
               "optional sources inherited FreeType flags instead of ESP-IDF headers")

        # This build compiles a file that the tool lists as optional, and a file
        # that it does not list.
        ran, examined = project.examine(project.main / "window_check.cpp", project.main / "render_check.cpp")
        expect(ran.returncode == 0 and set(examined) == usual | {project.main / "render_check.cpp"},
               f"the script does not examine what the build compiles: {sorted(map(str, examined))}")
        expect(named(ran) == ["font_stream.cpp", "glyph_trial.cpp", "paragraph_check.cpp", "reader_fonts.cpp"], f"the script names {named(ran)} as not examined, in a "
               "build that compiles render_check.cpp")

        # With --device-only, the tool leaves the portable file out. It fails if
        # the build compiles that file with a BN_ definition that other builds
        # for the chip may not have.
        shared = ("-DBN_COMMIT_TIME=1", "-DBN_UNICODE_VERSION=\"17\"", "-DOTHER=1")
        ran, examined = project.examine(options=("--device-only",), portable=shared)
        expect(ran.returncode == 0 and set(examined) == usual - {project.compiled[0]}, f"with --device-only the script "
               f"examines {sorted(map(str, examined))}, and exits with {ran.returncode}: {ran.stdout}{ran.stderr}")
        expect("--device-only: the 1 source files of the portable parts" in ran.stdout, f"with --device-only the script does "
               f"not say that it left the portable parts out: {ran.stdout}")
        font = project.root / "fonts" / "src" / "glyph.cpp"
        font.parent.mkdir(parents=True)
        font.write_text("int glyph = 1;\n", encoding="utf-8")
        ran, examined = project.examine(font, options=("--device-only",), portable=shared)
        expect(ran.returncode == 0 and font in examined, f"viewer-only font code skipped: {ran.stdout}{ran.stderr}")
        ran, examined = project.examine(options=("--device-only",), portable=(*shared, "-DBN_BOARD_T5"))
        expect(ran.returncode == 1 and not examined and "core/clock.cpp with BN_BOARD_T5," in ran.stderr, f"with --device-only "
               f"the script passes a build with a definition of its own: {ran.returncode} {ran.stdout}{ran.stderr}")
        ran, examined = project.examine(portable=(*shared, "-DBN_BOARD_T5"))
        expect(ran.returncode == 0 and set(examined) == usual and "device-only" not in ran.stdout, f"without --device-only "
               f"the script does not examine a build with a definition of its own: {ran.stdout}{ran.stderr}")

        # The T5 covers the portable code of the other ESP32-S3 viewers
        # with both jobs. It does not cover a viewer with just one job.
        cache = project.build / "CMakeCache.txt"
        viewer = "IDF_TARGET:STRING=esp32s3\nBN_BOOK_VIEWER:BOOL=ON\nBN_PICTURE_JOBS:BOOL=ON\n"
        jobs = ("-DBN_PICTURE_JOBS=1", "-DBN_IMPORT_JOBS=1")
        cache.write_text(viewer, encoding="utf-8")
        ran, examined = project.examine(options=("--device-only",), portable=jobs[:1])
        expect(ran.returncode == 1 and not examined and "BN_PICTURE_JOBS" in ran.stderr, "a viewer with one job passed")
        both = viewer + "BN_IMPORT_JOBS:BOOL=ON\n"
        cache.write_text(both.replace("esp32s3", "esp32c3"), encoding="utf-8")
        ran, examined = project.examine(options=("--device-only",), portable=jobs)
        expect(ran.returncode == 1 and not examined and "BN_IMPORT_JOBS" in ran.stderr, "T5 coverage applied to another chip")
        cache.write_text(both, encoding="utf-8")
        for flags in (jobs, jobs[:1], jobs[1:]):
            ran, examined = project.examine(options=("--device-only",), portable=flags)
            expect(ran.returncode == 0 and set(examined) == usual - {project.compiled[0]}, f"{flags}: {ran.stdout}{ran.stderr}")
        ran, examined = project.examine(options=("--device-only",), portable=(*jobs, "-DBN_BOARD_PAPERS3"))
        expect(ran.returncode == 1 and not examined and "BN_BOARD_PAPERS3" in ran.stderr, "jobs hid a board definition")
        ran, examined = project.examine(options=("--device-only",), portable=("-DBN_IMPORT_JOBS=0",))
        expect(ran.returncode == 1 and not examined and "BN_IMPORT_JOBS" in ran.stderr, "a different value passed")
        cache.unlink()

        # A file that the tool does not list must appear as not examined, even
        # if clang-tidy has a finding in another file.
        (project.main / "another_check.cpp").write_text("int two = 2;\n", encoding="utf-8")
        (project.main / "gray_check.cpp").write_text("int one = 1;  // FINDING\n", encoding="utf-8")
        ran, _ = project.examine()
        expect(ran.returncode == 1 and "gray_check.cpp:1:1: error: a finding" in ran.stdout, f"the script passes with a "
               f"finding: {ran.returncode} {ran.stdout}")
        expect(named(ran) == ["another_check.cpp", *OTHERS], f"the script names {named(ran)} as not examined, and not the "
               "file that it does not list")
    except Failure as failure:
        print(f"FAILED: {failure}", file=sys.stderr)
        return 1
    print("ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
