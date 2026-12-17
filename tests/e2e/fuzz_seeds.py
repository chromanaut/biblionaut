#!/usr/bin/env python3
"""Checks the fuzz targets' kept seeds, and the check itself, run by CTest.

tests/fuzz/make_seeds.py makes every seed in tests/fuzz/inputs/, and with
--check compares the kept ones with the ones it makes. A change to what a
target reads, or to a version that the seeds carry, is complete only once
someone has run the script and committed what it wrote. This test runs the
check on the repository's seeds, and then on a copy of them, to see that
the script does what it promises:

  - the check fails for a seed that is missing, one with other bytes, and
    one that the script no longer makes, and names each;
  - the script puts all three right, and touches no found-* input;
  - with a zlib that compresses in another way, the check still compares
    every target without compressed seeds, and the names of the rest, and
    the script writes only the targets without compressed seeds.

It also checks the list of the targets, tests/fuzz/targets.txt, as
tools/fuzz.py reads it: it has every target that has a source file or kept
inputs, and names only dictionaries that exist. And no kept input, seed or
found-*, is longer than the list lets the engine make for its target: the
engine would read only the start of it.

Where this Python's own zlib compresses in another way, so that the check
compared some of the repository's seeds only by name, and nothing failed,
the exit status is 77. CTest then lists the test as skipped: it hides what a
test that passes prints, so nobody would see that seeds were not compared.

  fuzz_seeds.py FUZZ_FOLDER FUZZ_TOOL WORK_FOLDER
"""

from __future__ import annotations

import runpy
import shutil
import subprocess
import sys
from pathlib import Path

# Runs the script with a zlib that finds fewer repeats than it was asked to.
OTHER_ZLIB = """\
import runpy, sys, zlib
real = zlib.compressobj
zlib.compressobj = lambda level, method, window, memory, strategy: real(min(level, 1), method, window, 1, strategy)
sys.argv = sys.argv[1:]
runpy.run_path(sys.argv[0], run_name="__main__")
"""

# The exit status that CTest takes for a skipped test (SKIP_RETURN_CODE in
# tests/CMakeLists.txt).
SKIPPED = 77

# A target whose seeds zlib compresses, and one whose seeds it does not.
COMPRESSED = "zip"
PLAIN = "list_marker"


def unlisted_or_too_long(fuzz: Path, tool: Path) -> list[str]:
    """What is wrong with the list of the targets in `fuzz`, as `tool` reads it: each target with a source file or
    kept inputs that it leaves out, each dictionary that does not exist, and each kept input that is longer than the
    list lets the engine make."""
    listed = runpy.run_path(str(tool))
    lengths = listed["TARGETS"]
    folders = sorted(path for path in (fuzz / "inputs").iterdir() if path.is_dir())
    targets = {path.name.removesuffix("_fuzz.cpp") for path in fuzz.glob("*_fuzz.cpp")} | {path.name for path in folders}
    wrong = [f"tests/fuzz/targets.txt does not list {target}" for target in sorted(targets - lengths.keys())]
    wrong += [f"{target}: tests/fuzz/targets.txt names {path.name}, which does not exist"
              for target, path in sorted(listed["DICTIONARIES"].items()) if not path.is_file()]
    for folder in folders:
        if folder.name not in lengths:
            continue
        for path in sorted(folder.iterdir()):
            size = path.stat().st_size
            if path.is_file() and not path.name.startswith(".") and size > lengths[folder.name]:
                wrong.append(f"{folder.name}/{path.name} has {size} bytes, more than the {lengths[folder.name]} that "
                             "tests/fuzz/targets.txt lets the engine make for its target, so the engine reads only "
                             "its start")
    return wrong


def main() -> int:
    if len(sys.argv) != 4:
        print("usage: fuzz_seeds.py FUZZ_FOLDER FUZZ_TOOL WORK_FOLDER", file=sys.stderr)
        return 2
    script = Path(sys.argv[1]) / "make_seeds.py"
    kept = Path(sys.argv[1]) / "inputs"
    tool = Path(sys.argv[2])
    work = Path(sys.argv[3])
    shutil.rmtree(work, ignore_errors=True)
    inputs = work / "inputs"
    failures = unlisted_or_too_long(Path(sys.argv[1]), tool)

    def run(*arguments: str, other_zlib: bool = False) -> subprocess.CompletedProcess:
        start = [sys.executable, "-c", OTHER_ZLIB] if other_zlib else [sys.executable]
        return subprocess.run([*start, str(script), *arguments], capture_output=True, text=True, check=False)

    # The repository's own seeds. Nothing else is worth checking if they are
    # out of date.
    result = run("--check")
    if result.returncode != 0:
        print("\n\n".join([f"{result.stdout}{result.stderr}", *failures]), file=sys.stderr)
        return 1
    print(result.stdout, end="")
    # Whether this Python's zlib compresses as the one the seeds were made
    # with.
    same_zlib = "Compared only by name" not in result.stdout

    def expect(what: str, says: list[str], *arguments: str, passes: bool = False, other_zlib: bool = False) -> None:
        result = run(*arguments, "--inputs", str(inputs), other_zlib=other_zlib)
        said = result.stdout + result.stderr
        if (result.returncode == 0) != passes:
            failures.append(f"{what}: exit status {result.returncode}\n{said}")
        for words in says:
            if words not in said:
                failures.append(f"{what}: does not say {words!r}\n{said}")

    def files(folder: Path) -> dict[str, bytes]:
        return {path.relative_to(folder).as_posix(): path.read_bytes() for path in folder.glob("*/*")}

    def spoil(target: str) -> list[str]:
        """Changes a target's first seed, removes its second and adds one. Returns what the check says of them."""
        first, second = sorted((inputs / target).glob("seed-*"))[:2]
        first.write_bytes(first.read_bytes() + b"more")
        second.unlink()
        (inputs / target / "seed-of-old").write_bytes(b"old")
        return [f"{target}/{first.name} has other bytes", f"{target}/{second.name} is missing",
                f"{target}/seed-of-old is no longer made"]

    shutil.copytree(kept, inputs)
    (inputs / PLAIN / "found-a-fault").write_bytes(b"fault")
    whole = files(inputs)
    expect("the seeds as they are kept", [], "--check", passes=True)
    wrong = spoil(PLAIN)
    (inputs / "gone").mkdir()
    (inputs / "gone" / "seed-of-old").write_bytes(b"old")
    expect("seeds out of date", [*wrong, "gone/seed-of-old is no longer made"], "--check")
    expect("the script run again", [], passes=same_zlib)
    if files(inputs) != whole:
        failures.append("the script did not put the seeds right, or changed something else")
    if same_zlib:
        expect("a compressed seed out of date", spoil(COMPRESSED), "--check")
        expect("the script run again", [], passes=True)
        if files(inputs) != whole:
            failures.append("the script did not put the compressed seeds right, or changed something else")

    expect("the seeds, with another zlib", ["Compared only by name", COMPRESSED], "--check", passes=True, other_zlib=True)
    wrong = spoil(PLAIN)
    of_compressed = spoil(COMPRESSED)
    expect("seeds out of date, with another zlib", [*wrong, *of_compressed[1:]], "--check", other_zlib=True)
    spoiled = files(inputs)
    expect("the script run with another zlib", ["Not written", COMPRESSED], other_zlib=True)
    now = files(inputs)
    if {name: data for name, data in now.items() if name.startswith(f"{PLAIN}/")} != {
        name: data for name, data in whole.items() if name.startswith(f"{PLAIN}/")
    }:
        failures.append("with another zlib, the script did not put right the seeds that it does not compress")
    if {name: data for name, data in now.items() if name.startswith(f"{COMPRESSED}/")} != {
        name: data for name, data in spoiled.items() if name.startswith(f"{COMPRESSED}/")
    }:
        failures.append("with another zlib, the script changed compressed seeds")

    if failures:
        print("\n\n".join(failures), file=sys.stderr)
        return 1
    return 0 if same_zlib else SKIPPED


if __name__ == "__main__":
    sys.exit(main())
