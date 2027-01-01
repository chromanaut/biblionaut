#!/usr/bin/env python3
"""Writes the seed inputs of the fuzz targets, into inputs/<target>/seed-*.

A seed is an input from which the fuzzing engine starts, such as a valid
stream, a small book, or a drawing that uses a little of everything
(docs/fuzzing.md, Seeds and kept inputs). The script generates every seed from
text written for the purpose, so no seed contains anything from a book.

Run the script, and commit what it writes, after a change to how a target reads
its input or to the version of a format. It does not change the files named
found-*, which are inputs that found a fault.

For each target in targets.txt, the script calls make() in seeds/<target>.py,
which adds the target's seeds to SEEDS in seeds/registry.py. The modules share
the code in seeds/builders.py and seeds/texts.py. The comment at the top of each
target's source file describes the layout of its input.

With --check, the script writes nothing, and fails if a kept seed is missing or
has other bytes, or if the script does not generate it. CTest runs this check
as e2e.FuzzSeeds. The script must therefore generate the same bytes on every
system and with every version of Python. Do not let a byte depend on the last
bit of a floating-point number, on the order of a set, or on a clock.

Python's zlib, which compresses some seeds, is the exception, because another
implementation, such as zlib-ng, compresses the same data to other bytes. The
script compresses a few samples to recognize another implementation. It then
does not write the seeds of any target that has a compressed seed, and exits
with 1. With --check, it compares only the names of those seeds.

Usage: tests/fuzz/make_seeds.py [--check] [--inputs FOLDER]
  --inputs names the folder of the kept inputs (default: inputs/ beside this
  script).
"""

from __future__ import annotations

import argparse
import importlib
import sys
import zlib
from pathlib import Path

# Keeps Python from writing compiled copies beside the modules in seeds/ and
# beside the modules of the end-to-end tests that some of them import.
sys.dont_write_bytecode = True

# Makes the package `seeds` importable. tests/e2e/fuzz_seeds.py runs this script
# with runpy.run_path(), which does not add the script's folder to the path.
sys.path.insert(0, str(Path(__file__).resolve().parent))

from seeds import registry  # noqa: E402  (found through the path set just above)

INPUTS = Path(__file__).resolve().parent / "inputs"

# The names of the targets, in the order of targets.txt, which is the order in
# which the script generates their seeds.
TARGETS = [line.split()[0] for line in (INPUTS.parent / "targets.txt").read_text(encoding="utf-8").splitlines()
           if line.strip() and not line.startswith("#")]


def differences(folder: Path, names_only: set[str]) -> list[str]:
    """Returns one line for each difference between the kept seeds in `folder` and the generated ones. For the targets
    in `names_only`, compares only the names."""
    found = []
    kept = {path.relative_to(folder).as_posix(): path for path in folder.glob("*/seed-*")}
    for target, seeds in sorted(registry.SEEDS.items()):
        for name, data in sorted(seeds.items()):
            path = kept.pop(f"{target}/seed-{name}", None)
            if path is None:
                found.append(f"{target}/seed-{name} is missing")
            elif target not in names_only and path.read_bytes() != data:
                found.append(f"{target}/seed-{name} has other bytes")
    found += [f"{name} is no longer made" for name in sorted(kept)]
    return found


def main() -> int:
    parser = argparse.ArgumentParser(description="Writes the seed inputs of the fuzz targets.")
    parser.add_argument("--check", action="store_true", help="write nothing, and fail if the kept seeds are not these")
    parser.add_argument("--inputs", type=Path, default=INPUTS, help="the folder of the kept inputs")
    options = parser.parse_args()
    other_zlib = registry.sample_streams() != registry.SAMPLE
    for target in TARGETS:
        registry.usesZlib = False
        importlib.import_module(f"seeds.{target}").make()
    not_compared = registry.COMPRESSED if other_zlib else set()
    if other_zlib:
        print(f"This Python's zlib ({zlib.ZLIB_RUNTIME_VERSION}) does not compress as the one that the kept seeds were "
              f"made with. {'Compared only by name' if options.check else 'Not written'}: {', '.join(sorted(not_compared))}.")
    if options.check:
        found = differences(options.inputs, not_compared)
        if found:
            print(f"The kept seeds in {options.inputs} are not the ones that tests/fuzz/make_seeds.py makes. Run it, and "
                  "commit what it writes:", file=sys.stderr)
            for line in found:
                print(f"  {line}", file=sys.stderr)
            return 1
        print(f"{sum(map(len, registry.SEEDS.values()))} seeds of {len(registry.SEEDS)} targets are as "
              "tests/fuzz/make_seeds.py makes them.")
        return 0
    for old in options.inputs.glob("*/seed-*"):
        if old.parent.name not in not_compared:
            old.unlink()
    for target, seeds in sorted(registry.SEEDS.items()):
        if target in not_compared:
            continue
        directory = options.inputs / target
        directory.mkdir(parents=True, exist_ok=True)
        for name, data in seeds.items():
            (directory / f"seed-{name}").write_bytes(data)
        print(f"{target}: {len(seeds)} seeds, {sum(map(len, seeds.values()))} bytes")
    # The kept seeds of a target that the script skipped may be out of date.
    return 1 if not_compared else 0


if __name__ == "__main__":
    sys.exit(main())
