#!/usr/bin/env python3
"""Writes the seed inputs of the fuzz targets, into inputs/<target>/seed-*.

A seed is an input that is known to take its target somewhere worth
starting from: a sound stream, a sound book, a table of contents with
entries in it, a language's hyphenation table and words for it, a drawing
that uses a little of everything. The fuzzing engine generates new inputs
by mutating the ones it has, so the code that the seeds reach is where it
begins. The program that runs through the kept inputs (see
tests/fuzz/CMakeLists.txt) runs the seeds too.

This script generates every seed from text written for the purpose: no
seed contains anything from a book. Each target's file describes the
layout of its input. The first byte or two hold the target's choices, and
the target's module in seeds/ puts them there.

Run it after changing how a target reads its input, or a version that the
seeds carry, and commit what it writes. The files named found-* beside the
seeds are inputs that once found a fault: this script leaves them alone.

With --check it writes nothing, and fails if the kept seeds are not the ones
it would write: a seed missing, one that it no longer makes, or one with
other bytes. CTest runs that as e2e.FuzzSeeds. So the script must make the
same bytes on every system and with every version of Python: use no floating
point whose last bit can decide a byte, no order of a set, and no clock.

Python's zlib, which compresses some seeds, is the exception: another
implementation of it, such as zlib-ng, writes other streams for the same
data. The script recognizes one by a sample. It then leaves the targets with
compressed seeds as they are, and with --check compares only the names of
their seeds.

The function make() of the module named after the target, in seeds/ beside
this script, makes the target's seeds, and the module describes the layout
of the target's input. The module writes the seeds with seeds/registry.py,
which also holds the zlib that compresses some of them, and takes what more
than one target's seeds hold from seeds/builders.py and seeds/texts.py. A
new target needs its module and a line in TARGETS below.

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

# Or Python leaves compiled copies of the modules in seeds/, and of the
# end-to-end tests' scripts that some of them import, beside them.
sys.dont_write_bytecode = True

# The package of the targets' modules beside this script. Running the script
# with runpy.run_path(), as tests/e2e/fuzz_seeds.py does, puts no folder of
# it on the path.
sys.path.insert(0, str(Path(__file__).resolve().parent))

from seeds import registry  # noqa: E402  (found through the path set just above)

INPUTS = Path(__file__).resolve().parent / "inputs"

# The targets whose seeds the script makes, each by its module in seeds/, in
# this order: some make their target's seeds from an earlier target's, and
# some reseed Python's random numbers, which the targets after them draw.
TARGETS = (
    "font",
    "outline",
    "inflate",
    "zip",
    "xml",
    "package",
    "toc",
    "region_heap",
    "hyphenator",
    "css",
    "svg_sheet",
    "css_rules",
    "document_sheets",
    "chapter_import",
    "mark_composer",
    "text_caser",
    "svg_tags",
    "svg_values",
    "svg_path",
    "svg",
    "paragraph",
    "face_measure",
    "face_setting",
    "line_placer",
    "list_marker",
    "png",
    "gif",
    "jpeg",
    "picture_size",
    "scale",
    "picture_cache",
    "picture_maker",
    "bundle",
    "book_bundle",
    "place_file",
    "settings_file",
    "segment",
    "chapter_pager",
)


def differences(folder: Path, names_only: set[str]) -> list[str]:
    """How the kept seeds differ from the ones made, one line for each seed, or for the targets in `names_only`
    only how their names differ."""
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
    # A target whose seeds were not written leaves the kept ones out of date.
    return 1 if not_compared else 0


if __name__ == "__main__":
    sys.exit(main())
