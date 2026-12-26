#!/usr/bin/env python3
"""End-to-end check of which changes the fuzz workflow fuzzes, run by CTest.

.github/workflows/fuzz.yml runs for a pull request that changes a path in
its filter. A file that a fuzz target is built from and that the filter
leaves out can change without any target running, and nothing would say so.
This test compares the two:

  - the filter covers every file that a target is built from. The test
    starts at the target's own source (tests/fuzz/<target>_fuzz.cpp) and
    follows each include of a file of the repository, and, from a part's
    header, goes on to the source of the same name, which defines what the
    header declares. It leaves out the sources in NOT_RUN, which no target
    runs, and fails when a target uses what one of them defines;
  - every path that the filter names exists;
  - every source or header that the filter names by itself is one that a
    target is built from, so that the list does not grow stale.

Then it takes each path out of a copy of the filter, one at a time, and
adds a path that no target uses, and checks that the comparison notices.

  fuzz_filter.py REPOSITORY
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

INCLUDE = re.compile(r'^[ \t]*#[ \t]*include[ \t]*"([^"]+)"', re.MULTILINE)
PATH = re.compile(r'^ +- "([^"]+)"$')
CODE = (".h", ".cpp")
# Sources that the headers lead to and that no target runs, each with the name of what it defines.
NOT_RUN = {
    # Adds up the sizes of everything that shares the reader's workspace, and so includes all of it. A target makes
    # what it tests on the heap, without a workspace.
    "reader/src/workspace.cpp": "ReaderWorkspace",
}


class Unreadable(Exception):
    """What the test could not follow or read, described in a sentence."""


class Repository:
    """The repository's sources, as the fuzz targets include them."""

    def __init__(self, root: Path) -> None:
        self.root = root
        # The folders that an include names a file from: each part's own, the
        # third-party code's, and the tests' support.
        self.folders = sorted(root.glob("*/include")) + sorted(root.glob("third_party/*/include"))
        self.folders.append(root / "tests" / "support")
        # What each file leads to, by its path, worked out once.
        self.known: dict[Path, list[Path]] = {}

    def leads_to(self, file: Path) -> list[Path]:
        """The files that a file includes and, for a part's header, the source of the same name."""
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
            if source.is_file() and self.named(source) not in NOT_RUN:
                found.append(source)
        self.known[file] = found
        return found

    def named(self, file: Path) -> str:
        return file.relative_to(self.root).as_posix()

    def built_from(self, target: str) -> set[str]:
        """The files of the repository that a target is built from."""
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
    """The paths of the workflow's filter: the list under the one line `paths:`."""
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
    """Whether a path of the filter covers a file. The filter uses two of the forms that GitHub allows: a folder with
    everything below it, and one file."""
    return file.startswith(path[:-2]) if path.endswith("/**") else path == file


def problems_of(root: Path, paths: list[str], built_from: dict[str, set[str]]) -> list[str]:
    """Where the filter and the files that the targets are built from disagree."""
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


def run_after_all(root: Path, built_from: dict[str, set[str]]) -> list[str]:
    """The sources in NOT_RUN that a target may run, because the target's own code, or the tests' code that it uses,
    names what the source defines."""
    ours = {file for files in built_from.values() for file in files if file.startswith("tests/")}
    return [f"{file} names {name}, so {source} does not belong in this test's NOT_RUN"
            for source, name in NOT_RUN.items() for file in sorted(ours)
            if re.search(rf"\b{name}\b", (root / file).read_text(encoding="utf-8"))]


def unnoticed(root: Path, paths: list[str], built_from: dict[str, set[str]]) -> list[str]:
    """What problems_of() does not notice about a right filter that is then made wrong, in one way at a time."""

    def notices(changed: list[str], words: str) -> bool:
        return any(words in problem for problem in problems_of(root, changed, built_from))

    missed = []
    for path in paths:
        if any(covers(path, file) for files in built_from.values() for file in files) and \
                not notices([other for other in paths if other != path], "leaves out"):
            missed.append(f"without {path}, the comparison finds nothing left out")
    if not notices([*paths, "reader/src/app.cpp"], "no target is built from"):
        missed.append("with reader/src/app.cpp, the comparison finds nothing that no target is built from")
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
    # The trials mean nothing while the filter itself is wrong.
    failures = run_after_all(root, built_from) + problems_of(root, paths, built_from)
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
