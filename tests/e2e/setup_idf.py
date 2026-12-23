#!/usr/bin/env python3
"""End-to-end check of tools/setup-idf.sh, run by CTest.

tools/setup-idf.sh installs the pinned ESP-IDF: a release, and the commit
that the release's tag named when the pin was made. This test downloads
nothing. It gives git a repository that the test makes in place of
ESP-IDF's, with a submodule, a tag of the pinned release's name and an
install.sh that only records that it ran, and it runs a copy of the script
in a folder of its own. It checks what the script promises:

  - when the release's tag names another commit than the pinned one, the
    script fails, says both commits, runs nothing from the clone, and
    leaves no ESP-IDF where tools/idf looks for one;
  - when the tag names the pinned commit, the script puts that commit in
    .esp/esp-idf with its submodules, and runs its install.sh for the
    chips the firmwares are built for;
  - an ESP-IDF that is already there at the pinned commit is installed
    from again, and one at any other commit is refused and left as it is;
  - what an interrupted run left behind does not get in the way.

  setup_idf.py TOOLS_FOLDER WORK_DIR
"""

from __future__ import annotations

import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

URL = "https://github.com/espressif/esp-idf.git"
INSTALL = """\
#!/bin/sh
echo "$*" >> "$(dirname "$0")/../installed"
"""

failures = 0


def check(condition: bool, what: str) -> None:
    global failures
    if not condition:
        failures += 1
        print(f"FAILED: {what}")


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    script = Path(sys.argv[1]).resolve() / "setup-idf.sh"
    work = Path(sys.argv[2]).resolve()
    if work.exists():
        shutil.rmtree(work)
    work.mkdir(parents=True)
    text = script.read_text(encoding="utf-8")
    version = re.search(r'^IDF_VERSION="([^"]+)"$', text, re.MULTILINE)
    commit = re.search(r'^IDF_COMMIT="([0-9a-f]{40})"$', text, re.MULTILINE)
    check(version is not None and commit is not None, "the script states a release and a whole commit")
    if version is None or commit is None:
        return 1

    # git reads nobody's settings, and takes the test's repository for
    # ESP-IDF's. It may clone a submodule from a file, which it refuses by
    # default.
    upstream, part = work / "upstream", work / "part"
    settings = {
        f"url.file://{upstream}.insteadOf": URL,
        "protocol.file.allow": "always",
        "user.name": "A test",
        "user.email": "test@example.invalid",
        "init.defaultBranch": "main",
        "commit.gpgsign": "false",
        "tag.gpgsign": "false",
    }
    environment = {**os.environ, "GIT_CONFIG_GLOBAL": os.devnull, "GIT_CONFIG_NOSYSTEM": "1", "GIT_CONFIG_COUNT": str(len(settings))}
    for number, (key, value) in enumerate(settings.items()):
        environment[f"GIT_CONFIG_KEY_{number}"] = key
        environment[f"GIT_CONFIG_VALUE_{number}"] = value
    environment.pop("IDF_TOOLS_PATH", None)

    def git(where: Path, *arguments: str) -> str:
        return subprocess.run(["git", "-C", str(where), *arguments], env=environment, capture_output=True, text=True, check=True).stdout.strip()

    for repository in (part, upstream):
        repository.mkdir()
        git(repository, "init", "--quiet")
    (part / "part.txt").write_text("a part\n")
    git(part, "add", "part.txt")
    git(part, "commit", "--quiet", "-m", "A part")
    (upstream / "install.sh").write_text(INSTALL)
    (upstream / "install.sh").chmod(0o755)
    git(upstream, "add", "install.sh")
    git(upstream, "submodule", "--quiet", "add", f"file://{part}", "components/part")
    git(upstream, "commit", "--quiet", "-m", "A stand-in for ESP-IDF")
    # An annotated tag, as ESP-IDF's releases have: the tag is not the commit.
    git(upstream, "tag", "-a", version.group(1), "-m", "A release")
    made = git(upstream, "rev-parse", "HEAD")

    def root(name: str, pinned: str) -> Path:
        """A folder that stands for a checkout, with the script in its
        tools/, pinned to a commit."""
        there = work / name
        (there / "tools").mkdir(parents=True)
        copy = there / "tools" / "setup-idf.sh"
        copy.write_text(text.replace(commit.group(0), f'IDF_COMMIT="{pinned}"'))
        copy.chmod(0o755)
        return there

    def run(there: Path) -> subprocess.CompletedProcess[str]:
        return subprocess.run([str(there / "tools" / "setup-idf.sh")], env=environment, capture_output=True, text=True, check=False)

    def installed(there: Path) -> list[str]:
        try:
            return (there / ".esp" / "installed").read_text().splitlines()
        except OSError:
            return []

    # The script as it is: the tag in the test's repository names another commit than its pin.
    moved = root("moved", commit.group(1))
    done = run(moved)
    check(done.returncode != 0, "the script fails when the release's tag names another commit than the pinned one")
    check(made in done.stderr and commit.group(1) in done.stderr, f"it says the commit that the tag names and the pinned one ({done.stderr.strip()!r})")
    check(not (moved / ".esp" / "esp-idf").exists() and not (moved / ".esp" / "esp-idf.arriving").exists(),
          f"it leaves no ESP-IDF behind ({sorted(path.name for path in (moved / '.esp').iterdir())})")
    check(installed(moved) == [], "it runs nothing from the clone")

    # Pinned to the commit that the tag names, with what an interrupted run left.
    pinned = root("pinned", made)
    (pinned / ".esp" / "esp-idf.arriving").mkdir(parents=True)
    (pinned / ".esp" / "esp-idf.arriving" / "half").write_text("half a clone\n")
    done = run(pinned)
    idf = pinned / ".esp" / "esp-idf"
    check(done.returncode == 0, f"the script succeeds when the tag names the pinned commit ({done.stderr.strip()[-300:]!r})")
    check(idf.is_dir() and git(idf, "rev-parse", "HEAD") == made, "it puts the pinned commit in .esp/esp-idf")
    check((idf / "components" / "part" / "part.txt").is_file(), "with its submodules")
    check(not (pinned / ".esp" / "esp-idf.arriving").exists() and not (idf / "half").exists(), "what an interrupted run left is gone")
    check(installed(pinned) == ["esp32c3,esp32s3,esp32s31"], f"it runs the clone's install.sh for the firmwares' chips ({installed(pinned)})")
    check(git(idf, "status", "--porcelain", "--ignore-submodules=none") == "", "the clone works where the script moved it")

    done = run(pinned)
    check(done.returncode == 0 and "already cloned" in done.stdout, f"a second run finds the ESP-IDF that is there ({done.returncode})")
    check(installed(pinned) == ["esp32c3,esp32s3,esp32s31"] * 2, f"and installs from it again ({installed(pinned)})")

    # An ESP-IDF that is there at another commit than the pinned one.
    (pinned / "tools" / "setup-idf.sh").write_text(text)
    done = run(pinned)
    check(done.returncode != 0 and made in done.stderr and commit.group(1) in done.stderr,
          f"the script refuses an ESP-IDF that is at another commit, and says both ({done.returncode}, {done.stderr.strip()!r})")
    check(idf.is_dir() and git(idf, "rev-parse", "HEAD") == made and len(installed(pinned)) == 2, "and leaves it as it is, with nothing run from it")

    if failures == 0:
        print("ok")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
