#!/usr/bin/env python3
"""Reports which pinned dependencies have a newer release than the pinned
one, and fails if any does.

The file that downloads each dependency pins it by version and by the
SHA-256 of the download (cmake/BnDownload.cmake), and no service that
watches for new releases reads that file. expat matters most: the firmware
parses every book's XML with it, and its releases fix faults that a file
can trigger. A workflow runs this script every day
(.github/workflows/deps.yml).

The script takes the newest release to be the highest version among a
project's releases (or, for FreeType, its tags) that are neither drafts nor
pre-releases, not the one GitHub calls latest: ESP-IDF, for one, publishes
releases of an older line after those of a newer one.

Update a pin by hand, in the file that the script names: change the
version and the hash together, and update the dependency's entry in
THIRD_PARTY.md.

Usage: tools/check-deps.py [--newest NAME=VERSION ...]
  --newest sets the newest version of the project that it names, and the
  script does not query GitHub for that project; it queries GitHub for
  every other project. If GITHUB_TOKEN or GH_TOKEN is set, the script
  sends it with its requests, and GitHub then allows more requests.
"""

from __future__ import annotations

import json
import os
import re
import sys
import urllib.error
import urllib.request
from pathlib import Path
from typing import NamedTuple

ROOT = Path(__file__).resolve().parent.parent


class Dependency(NamedTuple):
    name: str
    file: str  # The file that pins it, relative to the top of the checkout.
    pinned: str  # A pattern whose first group is the pinned version.
    repository: str  # Its project on GitHub.
    tags: bool  # Whether its versions are tags, because it has no releases.
    version: str  # A pattern whose first group is the version in a release's tag.


DEPENDENCIES = [
    Dependency("expat", "third_party/expat/CMakeLists.txt", r"set\(bn_expat_version ([0-9.]+)\)", "libexpat/libexpat", False, r"^R_(\d+_\d+_\d+)$"),
    Dependency("FreeType", "third_party/freetype/version.cmake", r"set\(bn_freetype_version ([0-9.]+)\)", "freetype/freetype", True, r"^VER-(\d+-\d+-\d+)$"),
    Dependency("SDL", "third_party/sdl/CMakeLists.txt", r"set\(bn_sdl_version ([0-9.]+)\)", "libsdl-org/SDL", False, r"^release-(3\.\d+\.\d+)$"),
    Dependency("zlib", "third_party/zlib/CMakeLists.txt", r"set\(bn_zlib_version ([0-9.]+)\)", "madler/zlib", False, r"^v(\d+\.\d+(?:\.\d+)*)$"),
    Dependency("GoogleTest", "tests/CMakeLists.txt", r"googletest/releases/download/v([0-9.]+)/", "google/googletest", False, r"^v(\d+\.\d+\.\d+)$"),
    Dependency("ESP-IDF", "tools/setup-idf.sh", r'IDF_VERSION="v([0-9.]+)"', "espressif/esp-idf", False, r"^v(\d+\.\d+(?:\.\d+)?)$"),
    Dependency("ccache", ".github/workflows/ci.yml", r"\$ccacheVersion = '([0-9.]+)'", "ccache/ccache", False, r"^v(\d+\.\d+(?:\.\d+)?)$"),
    Dependency("GSLX680", "app/firmware/gslx680.cmake", r'set\(gsl_version "v([0-9.]+)"\)', "chromanaut/gslx680-lab", False, r"^v(\d+\.\d+\.\d+)$"),
]


def numbers(version: str) -> tuple[int, ...]:
    """A version as numbers, whatever separates them, with no zeros at the end."""
    parts = [int(part) for part in re.split(r"[._-]", version)]
    while len(parts) > 1 and parts[-1] == 0:
        parts.pop()
    return tuple(parts)


def pinned(dependency: Dependency) -> str:
    text = (ROOT / dependency.file).read_text(encoding="utf-8")
    found = re.search(dependency.pinned, text)
    if not found:
        raise RuntimeError(f"{dependency.file} pins no version of {dependency.name} that the script can read")
    return found.group(1)


def ask(url: str) -> object:
    request = urllib.request.Request(url, headers={"Accept": "application/vnd.github+json", "User-Agent": "biblionaut-check-deps"})
    token = os.environ.get("GITHUB_TOKEN") or os.environ.get("GH_TOKEN")
    if token:
        request.add_header("Authorization", f"Bearer {token}")
    with urllib.request.urlopen(request, timeout=30) as answer:
        return json.load(answer)


def newest(dependency: Dependency) -> str:
    """The highest version among the project's last hundred releases or tags."""
    kind = "tags" if dependency.tags else "releases"
    listed = ask(f"https://api.github.com/repos/{dependency.repository}/{kind}?per_page=100")
    versions = []
    for entry in listed:
        if not dependency.tags and (entry.get("draft") or entry.get("prerelease")):
            continue
        found = re.match(dependency.version, entry["name"] if dependency.tags else entry["tag_name"])
        if found:
            versions.append(found.group(1).replace("_", ".").replace("-", "."))
    if not versions:
        raise RuntimeError(f"found no release of {dependency.name} among {dependency.repository}'s {kind}")
    return max(versions, key=numbers)


def main(arguments: list[str]) -> int:
    given: dict[str, str] = {}
    while arguments:
        option = arguments.pop(0)
        if option == "--newest" and arguments and "=" in arguments[0]:
            name, version = arguments.pop(0).split("=", 1)
            given[name] = version
        elif option in ("-h", "--help"):
            print(__doc__.strip())
            return 0
        else:
            print(f"check-deps: unknown argument {option}; --help lists the arguments", file=sys.stderr)
            return 2
    unknown = set(given) - {d.name for d in DEPENDENCIES}
    if unknown:
        print(f"check-deps: no dependency is named {', '.join(sorted(unknown))}", file=sys.stderr)
        return 2

    behind = []
    unanswered = []
    width = max(len(d.name) for d in DEPENDENCIES)
    for dependency in DEPENDENCIES:
        have = pinned(dependency)
        try:
            latest = given.get(dependency.name) or newest(dependency)
        except (OSError, urllib.error.URLError, RuntimeError, ValueError) as error:
            print(f"{dependency.name:<{width}}  {have:<10}  newest version unknown: {error}")
            unanswered.append(dependency)
            continue
        if numbers(latest) > numbers(have):
            behind.append(dependency)
            said = f"{latest} is available: update the pin in {dependency.file}"
        else:
            said = "up to date"
        print(f"{dependency.name:<{width}}  {have:<10}  {said}")
    if behind:
        have_newer = "dependency has" if len(behind) == 1 else "dependencies have"
        print(f"check-deps: {len(behind)} {have_newer} a newer release; update each pin's version and hash together, "
              "and its dependency's entry in THIRD_PARTY.md")
    return 1 if behind or unanswered else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
