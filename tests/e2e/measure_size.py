#!/usr/bin/env python3
"""End-to-end check of tools/measure-size.py, run by CTest.

tools/measure-size.py measures a type, or a source file's code, with the
compiler of a configured firmware build. This test runs it in a project
that the test writes, with a build whose compiler, nm and readelf are
programs that the test writes too: the compiler records how it was run, and
the others print what the toolchain's own would, for sizes that the test
chooses. CI runs the tool with the real compilers after each firmware it
builds. The test checks what the tool promises:

  - it finds the header that defines a type, by the type's name and
    namespace: not one that only declares it, nor one that defines another
    type of that name elsewhere;
  - it compiles with the options that the build compiles the type's own part
    with, those in a file of options among them, and with its own output in
    place of the build's;
  - it adds up a source file's sections as flash and RAM, and counts the
    ones that go in both in both, and no debugging information;
  - what it cannot measure fails, and it reports why, and still measures
    the rest.

  measure_size.py TOOLS_FOLDER WORK_FOLDER
"""

from __future__ import annotations

import json
import shutil
import subprocess
import sys
from pathlib import Path

COMPILER = """\
#!{python}
import pathlib, sys
arguments = sys.argv[1:]
source = pathlib.Path(arguments[arguments.index("-c") + 1])
with open({log!r}, "a", encoding="utf-8") as log:
    log.write(" ".join(arguments) + "\\n")
text = source.read_text(encoding="utf-8")
if "Rejected" in text:
    sys.exit("probe.cpp: error: the compiler's own words")
pathlib.Path(arguments[arguments.index("-o") + 1]).write_text(text, encoding="utf-8")
"""

# The object that the compiler above writes is the source's text, so this
# finds what the source measures. A Pager is 632 bytes, and any other type 12.
NM = """\
#!{python}
import pathlib, sys
text = pathlib.Path(sys.argv[-1]).read_text(encoding="utf-8")
print("_ZN2bn5otherE U         ")
print("bn_measured_alignment B 00000278 00000004")
print("bn_measured_size B 00000000 " + ("00000278" if "Pager)]" in text else "0000000c"))
"""

# Sections as readelf lists them, of each kind that the firmware's objects
# have. For two of the sources it prints what the script cannot read: a list
# with one line in another form, and no list.
READELF = """\
#!{python}
import pathlib, sys
text = pathlib.Path(sys.argv[-1]).read_text(encoding="utf-8")
if "OneLineDiffers" in text:
    print("  [ 1] .text             PROGBITS        00000000 000040 000100 00  AX  0   0  2")
    print("  [ 2] .rodata           PROGBITS        0x40 bytes")
    sys.exit()
if "NoList" in text:
    sys.exit()
print('''There are 16 section headers, starting at offset 0x1234:

Section Headers:
  [Nr] Name              Type            Addr     Off    Size   ES Flg Lk Inf Al
  [ 0]                   NULL            00000000 000000 000000 00      0   0  0
  [ 1] .group            GROUP           00000000 000034 00000c 04     12  14  4
  [ 2] .text             PROGBITS        00000000 000040 000000 00  AX  0   0  2
  [ 3] .text._ZN2bn1aEv  PROGBITS        00000000 000040 000100 00  AX  0   0  2
  [ 4] .rela.text._ZN2bn1aEv RELA        00000000 000140 000030 0c   I 11   3  4
  [ 5] .text._ZN2bn1bEv  PROGBITS        00000000 000170 000020 00 AXG  0   0  2
  [ 6] .rodata.names     PROGBITS        00000000 000190 000040 00   A  0   0  4
  [ 7] .srodata.cst4     PROGBITS        00000000 0001d0 000004 04  AM  0   0  4
  [ 8] .data.table       PROGBITS        00000000 0001d4 000008 00  WA  0   0  4
  [ 9] .bss.buffer       NOBITS          00000000 0001dc 001000 00  WA  0   0  4
  [10] .iram1.0          PROGBITS        00000000 0001dc 000010 00  AX  0   0  2
  [11] .debug_info       PROGBITS        00000000 0001ec 009999 00      0   0  1
  [12] .comment          PROGBITS        00000000 009b85 000030 01  MS  0   0  1
  [13] .riscv.attributes RISCV_ATTRIBUTES 00000000 009bb5 000044 00      0   0  1
  [14] .ctors            PROGBITS        00000000 009bfc 000004 00  WA  0   0  4
  [15] .rtc_noinit.3     PROGBITS        00000000 009c00 000020 00  WA  0   0  4
Key to Flags:
  W (write), A (alloc), X (execute), M (merge), S (strings), I (info),''')
"""

FILES = {
    "layout/include/layout/pager.h": """\
#pragma once
namespace bn::layout {
// Lays out a class Pager {
class Pager final : public Base<int> {
  struct Entry {
  };
};
enum class [[nodiscard]] Status : unsigned char { kOk };
using Line = int;
class Rejected {
};
}  // namespace bn::layout
""",
    # Declares the type, and uses it.
    "layout/include/layout/chooser.h": """\
#pragma once
namespace bn::layout {
class Pager;
struct Chooser {
  Pager* pager;
};
struct Twice {
};
}  // namespace bn::layout
""",
    "layout/include/layout/other.h": "namespace bn::layout {\nstruct Twice {\n};\n}  // namespace bn::layout\n",
    # Another type of the same name, in another namespace.
    "reader/include/reader/pager.h": "namespace bn::reader {\nclass Pager {\n};\nclass Screen {\n};\n}  // namespace bn::reader\n",
    # Neither of these is the firmware's code.
    "tests/support/pager.h": "namespace bn::layout {\nclass Pager {\n};\n}  // namespace bn::layout\n",
    "app/firmware/build-t5/CMakeCache.txt": "",
    "app/firmware/build-t5/copied/pager.h": "namespace bn::layout {\nclass Pager {\n};\n}  // namespace bn::layout\n",
    "layout/src/pager.cpp": "int a;\n",
    "layout/src/rejected.cpp": "Rejected\n",
    "layout/src/unlisted.cpp": "int b;\n",
    "layout/src/one_line_differs.cpp": "OneLineDiffers\n",
    "layout/src/no_list.cpp": "NoList\n",
    "reader/src/screen.cpp": "int c;\n",
    "hw/x4/display.h": "namespace bn::hw {\nclass Display {\n};\n}  // namespace bn::hw\n",
}


def main() -> int:
    if len(sys.argv) != 3:
        print("usage: measure_size.py TOOLS_FOLDER WORK_FOLDER", file=sys.stderr)
        return 2
    work = Path(sys.argv[2]).resolve()
    shutil.rmtree(work, ignore_errors=True)
    project = work / "project"
    build = project / "build" / "fw"
    for name, text in FILES.items():
        path = project / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")
    (project / "tools").mkdir()
    # The tool measures the project that it is in.
    tool = project / "tools" / "measure-size.py"
    shutil.copy(Path(sys.argv[1]) / "measure-size.py", tool)

    toolchain = work / "toolchain"
    toolchain.mkdir()
    log = work / "compiled.txt"
    for name, text in {"g++": COMPILER, "nm": NM, "readelf": READELF}.items():
        program = toolchain / f"riscv32-esp-elf-{name}"
        program.write_text(text.format(python=sys.executable, log=str(log)), encoding="utf-8")
        program.chmod(0o755)
    compiler = str(toolchain / "riscv32-esp-elf-g++")
    build.mkdir(parents=True)
    (build / "flags").write_text('-march=rv32imc_zicsr "-DNAME=a b"\n', encoding="utf-8")

    def entry(source: str, part: str) -> dict:
        path = str(project / source)
        return {
            "directory": str(build),
            "command": f"{compiler} -DPART={part} @flags -MD -MT x.obj -MF x.obj.d -o x.obj -c {path}",
            "file": path,
        }

    def write_database(entries: list[dict]) -> None:
        (build / "compile_commands.json").write_text(json.dumps(entries), encoding="utf-8")

    ours = [
        entry("reader/src/screen.cpp", "reader"),
        entry("layout/src/pager.cpp", "layout"),
        entry("layout/src/rejected.cpp", "layout"),
        entry("layout/src/one_line_differs.cpp", "layout"),
        entry("layout/src/no_list.cpp", "layout"),
    ]
    write_database([entry("../esp-idf/heap.cpp", "idf"), *ours])

    failures: list[str] = []
    count = 0

    def expect(what: str, arguments: list[str], prints: list[str], errors: list[str] | None = None, compiled: list[str] | None = None) -> None:
        """Runs the tool. `prints` is all it prints; `errors` are words among its errors, with none when it passes."""
        nonlocal count
        count += 1
        log.write_text("", encoding="utf-8")
        result = subprocess.run(
            [sys.executable, str(tool), "--build", "build/fw", *arguments], cwd=project, capture_output=True, text=True, check=False
        )
        if result.returncode != (1 if errors else 0):
            failures.append(f"{what}: exit status {result.returncode}\n{result.stdout}{result.stderr}")
        if result.stdout.splitlines() != prints:
            failures.append(f"{what}: prints\n{result.stdout}not\n" + "\n".join(prints))
        if not errors and result.stderr:
            failures.append(f"{what}: passed, but printed errors\n{result.stderr}")
        for words in errors or []:
            if words not in result.stderr:
                failures.append(f"{what}: does not say {words!r}\n{result.stderr}")
        for words in compiled or []:
            if words not in log.read_text(encoding="utf-8"):
                failures.append(f"{what}: did not compile with {words!r}\n{log.read_text(encoding='utf-8')}")

    pager = "632 bytes, aligned to 4 (layout/include/layout/pager.h)"
    other = "12 bytes, aligned to 4 (layout/include/layout/pager.h)"
    expect(
        "a class",
        ["layout::Pager"],
        [f"layout::Pager: {pager}"],
        compiled=["-DPART=layout -march=rv32imc_zicsr -DNAME=a b -fdiagnostics-color=never -fno-access-control -w -c "],
    )
    for built in ("x.obj", "-MD", "pager.cpp"):
        if built in log.read_text(encoding="utf-8"):
            failures.append(f"a class: compiled with the build's own {built}\n{log.read_text(encoding='utf-8')}")
    expect("the whole name", ["bn::layout::Pager"], [f"bn::layout::Pager: {pager}"])
    expect("a type inside a class", ["layout::Pager::Entry"], [f"layout::Pager::Entry: {other}"])
    expect("an enum, and an alias", ["layout::Status", "layout::Line"], [f"layout::Status: {other}", f"layout::Line: {other}"])
    expect(
        "a type of the same name in another namespace",
        ["reader::Pager"],
        ["reader::Pager: 632 bytes, aligned to 4 (reader/include/reader/pager.h)"],
        compiled=["-DPART=reader"],
    )
    expect(
        "a file that the request names",
        ["--in", "layout/src/pager.cpp", "std::string"],
        ["std::string: 12 bytes, aligned to 4 (layout/src/pager.cpp)"],
    )
    expect("no namespace", ["Screen"], [], ["no header defines it in namespace bn. Did you mean reader::Screen?"])
    expect("the wrong namespace", ["layout::Screen"], [], ["Did you mean reader::Screen?"])
    expect("a type that nothing defines", ["layout::Nothing"], [], ["no header defines it in namespace bn::layout. Name the file"])
    expect("a type that two headers define", ["layout::Twice"], [], ["layout/include/layout/chooser.h, layout/include/layout/other.h"])
    expect("a name with no type in it", ["layout::size"], [], ["it names no type"])
    expect("a folder that the build compiles nothing in", ["hw::Display"], [], ["compiles nothing in hw/"])
    expect("a file that is not there", ["--in", "layout/none.h", "layout::Pager"], [], ["is not a file of the firmware's code"])

    expect(
        "a source file",
        ["layout/src/pager.cpp"],
        [
            "layout/src/pager.cpp:",
            # 0x100 + 0x20; 0x40 + 4 + 4; 0x10; 8.
            "  flash 384 bytes: 288 of code, 72 of constants, 16 of code that runs from RAM, 8 of initial values",
            # 0x10 + 8 + 0x1000.
            "  RAM   4,120 bytes",
            "  RTC   32 bytes of the memory that a restart leaves as it is",
            "  32 bytes of the flash are inline functions and templates, which other files may hold too",
        ],
        compiled=["-DPART=layout -march=rv32imc_zicsr -DNAME=a b -fdiagnostics-color=never -c "],
    )
    expect(
        "a section in a form that the script cannot read",
        ["layout/src/one_line_differs.cpp"],
        [],
        ["error: layout/src/one_line_differs.cpp: readelf lists a section in a form that this script cannot read:", "[ 2] .rodata"],
    )
    expect("no list of sections", ["layout/src/no_list.cpp"], [], ["readelf lists no section that this script can read"])
    expect("a source file that is not there", ["layout/src/none.cpp"], [], ["layout/src/none.cpp: there is no such file"])
    expect("a source file that the build does not compile", ["layout/src/unlisted.cpp"], [], ["build/fw does not compile it"])
    expect(
        "one that does not compile, and one that does",
        ["layout/src/rejected.cpp", "layout::Pager"],
        [f"layout::Pager: {pager}"],
        ["error: layout/src/rejected.cpp: the firmware's compiler rejected it:", "the compiler's own words"],
    )

    write_database([entry("../esp-idf/heap.cpp", "idf")])
    expect("a build of something else", ["layout::Pager"], [], ["lists none of the project's sources"])
    (toolchain / "riscv32-esp-elf-g++").unlink()
    write_database(ours)
    expect("a compiler that is gone", ["layout::Pager"], [], ["riscv32-esp-elf-g++, does not exist"])
    (build / "compile_commands.json").unlink()
    expect("no build", ["layout::Pager"], [], ["build/fw/compile_commands.json does not exist", "tools/idf reconfigure"])

    if failures:
        print("\n\n".join(failures), file=sys.stderr)
        return 1
    print(f"measure-size.py: {count} cases passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
