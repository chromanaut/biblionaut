#!/usr/bin/env python3
"""End-to-end check of cmake/write_version.cmake, run by CTest.

The script writes the version header. This test runs it on a temporary Git
repository after a commit, a second build of that commit, an edit, a second
commit and an untracked file. It checks the header each time, and checks that
the script rewrites the file only when the version changes, because every
rewrite makes the build recompile whatever includes it.

usage: write_version.py CMAKE GIT SCRIPT WORK_DIR
"""

from __future__ import annotations

import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.dont_write_bytecode = True  # Or Python leaves compiled copies of the tests' scripts beside them.

from support import Failure, expect  # noqa: E402  (found through the path set just above)

RELEASE = "1.2.3-dev"
# Ignore the user's Git settings and the repository around the build.
QUIET = {name: value for name, value in os.environ.items() if not name.startswith("GIT_")} | {
    "GIT_CONFIG_NOSYSTEM": "1",
    "GIT_AUTHOR_NAME": "A", "GIT_AUTHOR_EMAIL": "a@example.com",
    "GIT_COMMITTER_NAME": "A", "GIT_COMMITTER_EMAIL": "a@example.com"}


def main() -> int:
    cmake, git, script, work = sys.argv[1], sys.argv[2], Path(sys.argv[3]), Path(sys.argv[4])
    shutil.rmtree(work, ignore_errors=True)
    tree, header = work / "tree", work / "made" / "build_version.h"
    tree.mkdir(parents=True)
    settings = work / "gitconfig"
    settings.write_text("", encoding="utf-8")
    QUIET["GIT_CONFIG_GLOBAL"] = str(settings)

    def run(*command: str) -> str:
        ran = subprocess.run(command, cwd=tree, env=QUIET, capture_output=True, text=True, check=False)
        expect(ran.returncode == 0, f"{' '.join(command)} exits with {ran.returncode}: {ran.stdout}{ran.stderr}")
        return ran.stdout.strip()

    def commit() -> str:
        run(git, "add", "source.cpp")
        run(git, "commit", "-q", "-m", "A commit")
        return run(git, "rev-parse", "--short", "HEAD")

    def written(root: Path = tree, with_git: str = git) -> dict[str, str]:
        run(cmake, f"-DBN_ROOT={root}", f"-DBN_GIT={with_git}", f"-DBN_RELEASE={RELEASE}", f"-DBN_HEADER={header}",
            "-P", str(script))
        return dict(re.findall(r'kBuild(\w+) = "([^"]*)";', header.read_text(encoding="utf-8")))

    def check(found: dict[str, str], commit_is: str, changed: bool, when: str) -> None:
        wanted = {"Version": f"{RELEASE}+{commit_is}" + (".changed" if changed else ""), "Release": RELEASE,
                  "Commit": commit_is + (", with changes" if changed else "")}
        expect(found == wanted, f"{when}, the header has {found}, not {wanted}")

    try:
        run(git, "init", "-q")
        (tree / "source.cpp").write_text("int one;\n", encoding="utf-8")
        first = commit()
        check(written(), first, False, "after a commit")

        # A fake time, to detect a rewrite.
        os.utime(header, (1, 1))
        check(written(), first, False, "at a second build of the same commit")
        expect(header.stat().st_mtime == 1, "the script rewrote an unchanged header")

        (tree / "source.cpp").write_text("int two;\n", encoding="utf-8")
        check(written(), first, True, "after an edit")
        expect(header.stat().st_mtime != 1, "the header changed but its time did not")
        run(git, "add", "source.cpp")
        check(written(), first, True, "after staging the edit")

        second = commit()
        expect(second != first, "the two commits have the same hash")
        check(written(), second, False, "after committing the edit")

        (tree / "notes.txt").write_text("Not in the build.\n", encoding="utf-8")
        check(written(), second, False, "with an untracked file")

        check(written(with_git=""), "unknown", False, "without Git")
        # The work folder is inside this project's repository, so stop Git from finding that one.
        QUIET["GIT_CEILING_DIRECTORIES"] = str(work)
        outside = work / "outside"
        outside.mkdir()
        check(written(outside), "unknown", False, "outside a Git checkout")
    except Failure as failure:
        print(f"FAILED: {failure}", file=sys.stderr)
        return 1
    print("ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
