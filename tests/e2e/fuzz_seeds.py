#!/usr/bin/env python3
"""Checks the seeds that the repository keeps for the fuzz targets, and tests
the script that makes them. CTest runs it.

`tests/fuzz/make_seeds.py --check` compares the seeds in tests/fuzz/inputs/ with
those that it would write. They differ if someone changed what a target reads,
or a version that the seeds carry, and did not run the script again. This test
runs the check on the repository's seeds. It then damages a copy of them, and
checks that the script reports and repairs the damage, and leaves found-* inputs
alone.

It also checks tests/fuzz/targets.txt. The list must name every target, and may
name only dictionaries that exist. No input in the repository may be longer than
the list allows for its target, because the engine would read only its start.

Some versions of zlib compress differently. With such a version, the script
compares the seeds of each target that has compressed seeds only by name, and
does not write them. This test also runs the script with a simulated zlib of
that kind. If this Python's own zlib is one, the test exits with 77 after it
passes, and CTest lists it as skipped. CTest hides what a passing test prints,
so nobody would otherwise see that the seeds were not compared.

  fuzz_seeds.py FUZZ_FOLDER FUZZ_TOOL WORK_FOLDER
"""

from __future__ import annotations

import runpy
import shutil
import subprocess
import sys
from pathlib import Path

# Runs the script with a zlib that finds fewer repeats than the script requests,
# and so compresses differently.
OTHER_ZLIB = """\
import runpy, sys, zlib
real = zlib.compressobj
zlib.compressobj = lambda level, method, window, memory, strategy: real(min(level, 1), method, window, 1, strategy)
sys.argv = sys.argv[1:]
runpy.run_path(sys.argv[0], run_name="__main__")
"""

# The exit status that CTest treats as a skipped test (SKIP_RETURN_CODE in
# tests/CMakeLists.txt).
SKIPPED = 77

# A target with compressed seeds, and a target without.
COMPRESSED = "zip"
PLAIN = "list_marker"


def unlisted_or_too_long(fuzz: Path, tool: Path) -> list[str]:
    """Returns the faults in the list of the targets in `fuzz`, as `tool` reads
    it: a target that the list omits, a dictionary that does not exist, and an
    input that is longer than the list allows.
    """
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

    # The repository's own seeds. If they are out of date, the other checks
    # prove nothing.
    result = run("--check")
    if result.returncode != 0:
        print("\n\n".join([f"{result.stdout}{result.stderr}", *failures]), file=sys.stderr)
        return 1
    print(result.stdout, end="")
    # Whether this Python's zlib compresses as the script expects.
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
        """Changes a target's first seed, removes its second, and adds one.
        Returns what the check must report for them.
        """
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
