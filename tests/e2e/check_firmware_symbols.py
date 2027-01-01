#!/usr/bin/env python3
"""Tests tools/check-firmware-symbols.sh. CTest runs it.

tools/check-firmware-symbols.sh reads the libraries of the portable parts in a
firmware build, and fails if one of them calls something that can throw. It also
fails if a part has no library, or if an ordinary book viewer does not link the
three font libraries. This script writes build directories whose libraries are
text files, and a program in place of nm that prints that text. CI runs the tool
on the firmwares that it builds.

  check_firmware_symbols.py TOOLS_FOLDER WORK_FOLDER
"""

from __future__ import annotations

import shutil
import subprocess
import sys
from pathlib import Path

# The library that the firmware build makes for each part.
LIBRARIES = {
    "core": "libbn_core.a",
    "epub": "libbn_epub.a",
    "draw": "libbn_draw.a",
    "layout": "libbn_layout.a",
    "third_party/unicode": "libbn_unicode.a",
    "third_party/hyph-en-us": "libbn_hyph_en_us.a",
}

# Prints the lines of each library after the library's name, as nm -A does.
NM = """\
#!{python}
import pathlib, sys
for name in sys.argv[1:]:
    if name.startswith("-"):
        continue
    text = pathlib.Path(name).read_text(encoding="utf-8")
    if "not a library" in text:
        sys.exit(f"nm: {{name}}: file format not recognized")
    for line in text.splitlines():
        print(f"{{name}}:{{line}}")
"""

SOUND = "one.cpp.obj:         U memcpy\none.cpp.obj:         U operator delete(void*)\n"
THROWS = "two.cpp.obj:         U std::__throw_out_of_range_fmt(char const*, ...)\n"


def write_build(build: Path, nm: Path) -> None:
    """Writes a build directory in which every part has a library, and no
    library calls anything that can throw.
    """
    shutil.rmtree(build, ignore_errors=True)
    for part, name in LIBRARIES.items():
        (build / "bn" / part).mkdir(parents=True)
        (build / "bn" / part / name).write_text(SOUND, encoding="utf-8")
    (build / "CMakeCache.txt").write_text(f"CMAKE_NM:FILEPATH={nm}\n", encoding="utf-8")


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    script = Path(sys.argv[1]) / "check-firmware-symbols.sh"
    work = Path(sys.argv[2]).resolve()
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    nm = work / "nm"
    nm.write_text(NM.format(python=sys.executable), encoding="utf-8")
    nm.chmod(0o755)
    build = work / "build"
    failures: list[str] = []
    count = 0

    def expect(what: str, passes: bool, says: list[str]) -> None:
        nonlocal count
        count += 1
        ran = subprocess.run([str(script), str(build)], capture_output=True, text=True, check=False)
        said = ran.stdout if passes else ran.stderr
        if (ran.returncode == 0) != passes or not all(words in said for words in says):
            failures.append(f"{what}: exit status {ran.returncode}, and it should {'pass' if passes else 'fail'} and say "
                            f"{says}\n{ran.stdout}{ran.stderr}")

    write_build(build, nm)
    expect("a build that calls nothing that can throw", True, ["libraries checked: 6", *LIBRARIES])
    cache = build / "CMakeCache.txt"
    cache.write_text(cache.read_text(encoding="utf-8") + "BN_BOOK_VIEWER:BOOL=ON\n", encoding="utf-8")
    elf = build / "biblionaut.elf"
    entries = ["FT_New_Memory_Face", "hb_shape_full", "SBAlgorithmCreate"]
    elf.write_text("".join(f"00000000 T {entry}\n" for entry in entries), encoding="utf-8")
    expect("an ordinary viewer", True, ["FreeType, HarfBuzz, and SheenBidi"])
    with elf.open("a", encoding="utf-8") as symbols:
        symbols.write("00000000 T bn::font_tool::BuildImage(bn::font_tool::Preset const&)\n")
    expect("a viewer with host font tools", False, ["links host font tools"])
    for missing in entries:
        elf.write_text("".join(f"00000000 T {entry}\n" for entry in entries if entry != missing), encoding="utf-8")
        expect(f"a viewer missing {missing}", False, [f"does not link {missing}"])
    for trial in ("GLYPH_TRIAL", "LIVE_FONTS"):
        cache.write_text(f"CMAKE_NM:FILEPATH={nm}\nBN_BOOK_VIEWER:BOOL=ON\nBN_{trial}:BOOL=ON\n", encoding="utf-8")
        expect(f"isolated {trial}", True, ["libraries checked: 6"])
    for part, name in LIBRARIES.items():
        write_build(build, nm)
        (build / "bn" / part / name).write_text(SOUND + THROWS, encoding="utf-8")
        expect(f"a call that can throw in {part}", False, [f"bn/{part}/{name}:two.cpp.obj", "std::__throw_out_of_range_fmt"])
        write_build(build, nm)
        (build / "bn" / part / name).unlink()
        expect(f"a build with no library for {part}", False, [f"no library under {build}/bn for: {part}.", "Nothing was checked"])
    write_build(build, nm)
    for part in list(LIBRARIES)[1:]:
        shutil.rmtree(build / "bn" / part)
    expect("a build with a library for core alone", False,
           ["for: epub draw layout third_party/unicode third_party/hyph-en-us."])
    write_build(build, nm)
    (build / "bn" / "draw" / LIBRARIES["draw"]).write_text("not a library\n", encoding="utf-8")
    expect("a library that nm cannot read", False, ["could not read the libraries"])
    shutil.rmtree(build)
    expect("a directory with no build", False, [])

    for failure in failures:
        print(f"FAILED: {failure}", file=sys.stderr)
    if failures:
        return 1
    print(f"check-firmware-symbols.sh: {count} cases passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
