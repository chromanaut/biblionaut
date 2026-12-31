#!/usr/bin/env python3
"""End-to-end check of tools/check-firmware-tidy.py, run by CTest.

tools/check-firmware-tidy.py runs clang-tidy on the project's code with the
compile commands of a firmware build. This test runs it in a project that
the test writes, with a build whose compiler is a program that the test
writes, and with a stand-in for clang-tidy that records the files it is
given. CI runs the script with the real ones after each firmware it builds.
The test checks which files the script examines, and what it reports:

  - it examines every file of the project that the build compiles, and none
    of ESP-IDF's;
  - it examines the files of app/firmware/main that it lists as optional,
    with the definitions of their switches, whether the build compiles them
    or not, and each of them once;
  - it names every other file of app/firmware/main that the build does not
    compile, whether or not clang-tidy finds anything;
  - with --device-only it examines the device code alone, reports that it
    left the portable parts out, and fails if the build compiles one of
    them with a definition that the chip's other builds may not have;
  - a finding makes it fail.

  check_firmware_tidy.py TOOLS_FOLDER WORK_FOLDER
"""

from __future__ import annotations

import json
import shutil
import subprocess
import sys
from pathlib import Path

sys.dont_write_bytecode = True  # Or Python leaves compiled copies of the tests' scripts beside them.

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

# The files of app/firmware/main that a switch adds to a build and that the script examines in every build, each with
# the definition of its switch; and the files that it examines only in a build that compiles them.
OPTIONAL = {"crash_test.cpp": "-DBN_CRASH_TEST=0", "gray_check.cpp": "-DBN_GRAY_CHECK=1",
            "partition_check.cpp": "-DBN_PARTITION_CHECK=1", "responsiveness.cpp": "-DBN_BOOK_RESPONSIVENESS=1",
            "tour_command.cpp": "-DBN_BOOK_TOUR=1", "window_check.cpp": "-DBN_WINDOW_CHECK=1"}
OTHERS = ("font_stream.cpp", "glyph_trial.cpp", "paragraph_check.cpp", "reader_fonts.cpp", "render_check.cpp")


class Project:
    """A project with a firmware build, and what the script did in it."""

    def __init__(self, tools: Path, work: Path) -> None:
        self.root = work / "project"
        self.main = self.root / "app" / "firmware" / "main"
        self.build = self.root / "app" / "firmware" / "build"
        self.log = work / "examined"
        for folder in (self.root / "tools", self.root / "core", self.root / "hw", self.root / ".esp", self.main, self.build):
            folder.mkdir(parents=True)
        for name in ("check-firmware-tidy.py", "llvm-version"):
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
        """Runs the script, with `options`, on a build that compiles ESP-IDF's file, the usual ones and `more`, and the
        portable one with the options in `portable`. Returns the run, and the options that clang-tidy received for each
        file of the project."""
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
    """The files that the script says it did not examine."""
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

        # The standalone shaping build compiles FreeType's font_stream.cpp first.
        shaping = project.main / "shaping_check.cpp"
        shaping.write_text("int shaping = 1;\n", encoding="utf-8")
        main_source = project.compiled[-1]
        project.compiled[-1] = shaping
        ran, examined = project.examine(project.main / "font_stream.cpp")
        project.compiled[-1] = main_source
        shaping.unlink()
        expect(ran.returncode == 0 and "-DESP_PLATFORM" in examined[project.main / "gray_check.cpp"],
               "optional sources inherited FreeType flags instead of ESP-IDF headers")

        # A build that compiles two of them itself, one that the script lists and one that it does not.
        ran, examined = project.examine(project.main / "window_check.cpp", project.main / "render_check.cpp")
        expect(ran.returncode == 0 and set(examined) == usual | {project.main / "render_check.cpp"},
               f"the script does not examine what the build compiles: {sorted(map(str, examined))}")
        expect(named(ran) == ["font_stream.cpp", "glyph_trial.cpp", "paragraph_check.cpp", "reader_fonts.cpp"], f"the script names {named(ran)} as not examined, in a "
               "build that compiles render_check.cpp")

        # The device code alone, in a build whose definitions the chip's other builds share, and in one that has its own.
        shared = ("-DBN_COMMIT_TIME=1", "-DBN_UNICODE_VERSION=\"17\"", "-DOTHER=1")
        ran, examined = project.examine(options=("--device-only",), portable=shared)
        expect(ran.returncode == 0 and set(examined) == usual - {project.compiled[0]}, f"with --device-only the script "
               f"examines {sorted(map(str, examined))}, and exits with {ran.returncode}: {ran.stdout}{ran.stderr}")
        expect("--device-only: the 1 source files of the portable parts" in ran.stdout, f"with --device-only the script does "
               f"not say that it left the portable parts out: {ran.stdout}")
        font = project.root / "tools" / "font" / "glyph.cpp"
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

        # A file that a new switch adds, which nobody has listed; and a finding, beside it.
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
