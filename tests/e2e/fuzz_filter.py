#!/usr/bin/env python3
"""Compares the path filter of the fuzz workflow with the files that the fuzz
targets are built from. CTest runs it.

.github/workflows/fuzz.yml runs for a pull request only if the pull request
changes a path in the workflow's filter. If the filter omits a file of a fuzz
target, the workflow does not run for a pull request that changes only that
file, and nothing reports it.

For each target, the script starts at tests/fuzz/<target>_fuzz.cpp and follows
every include of a file in the repository. From a part's header, it continues to
the source file of the same name. The filter must cover every file that the
script finds, and may not name a path that does not exist, or a source file or
header that no target uses.

The script then tests its own comparison with filters that each lack one path or
have one path too many.

  fuzz_filter.py REPOSITORY
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

INCLUDE = re.compile(r'^[ \t]*#[ \t]*include[ \t]*"([^"]+)"', re.MULTILINE)
PATH = re.compile(r'^ +- "([^"]+)"$')
CODE = (".h", ".cpp")


class Unreadable(Exception):
    """A file that the test cannot follow or read. The message describes it."""


class Repository:
    """The repository's sources, and the files that each one leads to."""

    def __init__(self, root: Path) -> None:
        self.root = root
        # The folders in which an include can find a file: those of the parts,
        # the third-party code, and the tests' support.
        self.folders = sorted(root.glob("*/include")) + sorted(root.glob("third_party/*/include"))
        self.folders.append(root / "tests" / "support")
        # The result of leads_to() for each file.
        self.known: dict[Path, list[Path]] = {}

    def leads_to(self, file: Path) -> list[Path]:
        """Returns the files that a file includes and, for a part's header, the
        source file of the same name.
        """
        if file in self.known:
            return self.known[file]
        found = []
        for name in INCLUDE.findall(file.read_text(encoding="utf-8")):
            places = [folder / name for folder in (file.parent, *self.folders)]
            there = next((place for place in places if place.is_file()), None)
            if there is None:
                raise Unreadable(f"{self.named(file)} includes \"{name}\", which is in no folder that this test knows")
            found.append(there.resolve())
        inside = file.relative_to(self.root).parts
        if len(inside) > 3 and inside[1] == "include" and file.suffix == ".h":
            source = self.root.joinpath(inside[0], "src", *inside[3:]).with_suffix(".cpp")
            if source.is_file():
                found.append(source)
        self.known[file] = found
        return found

    def named(self, file: Path) -> str:
        return file.relative_to(self.root).as_posix()

    def built_from(self, target: str) -> set[str]:
        """Returns the files of the repository that a target is built from."""
        waiting = [self.root / "tests" / "fuzz" / f"{target}_fuzz.cpp"]
        found: set[Path] = set()
        while waiting:
            file = waiting.pop()
            if file not in found:
                found.add(file)
                waiting += self.leads_to(file)
        return {self.named(file) for file in found}


def targets_of(root: Path) -> list[str]:
    lines = (root / "tests" / "fuzz" / "targets.txt").read_text(encoding="utf-8").splitlines()
    return [line.split()[0] for line in lines if line.strip() and not line.startswith("#")]


def filter_of(workflow: str) -> list[str]:
    """Returns the paths of the workflow's filter, which are the list under its
    only `paths:` line.
    """
    lines = workflow.splitlines()
    begin = [number for number, line in enumerate(lines) if line.strip() == "paths:"]
    if len(begin) != 1:
        raise Unreadable(f"the workflow has {len(begin)} lines `paths:`, and this test expects one")
    indent = len(lines[begin[0]]) - len(lines[begin[0]].lstrip())
    paths = []
    for line in lines[begin[0] + 1:]:
        if line.strip().startswith("#"):
            continue
        if len(line) - len(line.lstrip()) <= indent:
            break
        match = PATH.match(line)
        if match is None:
            raise Unreadable(f"the filter has a line that is not a path in quotes: {line}")
        paths.append(match[1])
    return paths


def covers(path: str, file: str) -> bool:
    """Returns whether a path of the filter covers a file. The filter uses two
    of the forms that GitHub allows: a folder with everything below it, and a
    single file.
    """
    return file.startswith(path[:-2]) if path.endswith("/**") else path == file


def problems_of(root: Path, paths: list[str], built_from: dict[str, set[str]]) -> list[str]:
    """Returns the differences between the filter and the files that the targets
    are built from.
    """
    problems = []
    for path in paths:
        alone = path.removesuffix("/**")
        if "*" in alone or alone.startswith("!"):
            problems.append(f"the filter has {path}, a form of path that this test does not compare")
        elif not (root / alone).exists():
            problems.append(f"the filter has {path}, and there is no such path")
    used = set().union(*built_from.values())
    for file in sorted(used):
        if not any(covers(path, file) for path in paths):
            targets = [target for target, files in built_from.items() if file in files]
            problems.append(f"the filter leaves out {file}, which {' and '.join(targets[:3])} "
                            f"{'is' if len(targets) == 1 else 'are'} built from")
    problems += [f"the filter has {path}, which no target is built from"
                 for path in paths if path.endswith(CODE) and path not in used and (root / path).exists()]
    return problems


def unnoticed(root: Path, paths: list[str], built_from: dict[str, set[str]]) -> list[str]:
    """Makes a correct filter wrong in one way at a time, and returns the faults
    that problems_of() does not find.
    """

    def notices(changed: list[str], words: str) -> bool:
        return any(words in problem for problem in problems_of(root, changed, built_from))

    missed = []
    for path in paths:
        if any(covers(path, file) for files in built_from.values() for file in files) and \
                not notices([other for other in paths if other != path], "leaves out"):
            missed.append(f"without {path}, the comparison finds nothing left out")
    if not notices([*paths, "app/src/app.cpp"], "no target is built from"):
        missed.append("with app/src/app.cpp, the comparison finds nothing that no target is built from")
    if not notices([*paths, "reader/src/gone.cpp"], "no such path"):
        missed.append("with a path that does not exist, the comparison finds nothing")
    return missed


def main() -> int:
    if len(sys.argv) != 2:
        print(__doc__, file=sys.stderr)
        return 2
    root = Path(sys.argv[1]).resolve()
    try:
        repository = Repository(root)
        paths = filter_of((root / ".github" / "workflows" / "fuzz.yml").read_text(encoding="utf-8"))
        built_from = {target: repository.built_from(target) for target in targets_of(root)}
    except Unreadable as error:
        print(f"FAILED: {error}", file=sys.stderr)
        return 1
    # Tests the comparison only if the filter itself is correct.
    failures = problems_of(root, paths, built_from)
    failures = failures or unnoticed(root, paths, built_from)
    for failure in failures:
        print(f"FAILED: {failure}", file=sys.stderr)
    if failures:
        return 1
    print(f"The filter covers all {len(set().union(*built_from.values()))} files that {len(built_from)} targets are "
          "built from.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
