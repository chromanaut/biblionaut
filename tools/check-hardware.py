#!/usr/bin/env python3
"""Check which hardware headers each part may include, even in inactive #if branches."""

from __future__ import annotations

import os
import posixpath
import re
import sys
from pathlib import Path

# Tests deliberately exercise private ports. Build output and dependencies
# under app/firmware are not sources of the project.
PORTABLE = {"books", "checks", "core", "draw", "epub", "layout", "library", "reader", "settings", "trials", "ui"}
SHARED = {"esp32", "panel", "parts", "s3panel"}
INCLUDE = re.compile(r'^\s*#\s*include\s*[<"]([^">]+)[">]')
SUFFIXES = {".h", ".hpp", ".c", ".cc", ".cpp", ".inc"}


def hardware_header(source: Path, include: str, private: set[str]) -> str | None:
    """Return a path relative to hw, accounting for the two include roots."""
    name = posixpath.normpath(include.replace("\\", "/"))
    if name.startswith("../"):
        # A quoted include can start beside the source or climb out of
        # the public include directory supplied by the build.
        for base in (source.parent.as_posix(), "hw/include"):
            path = posixpath.normpath(f"{base}/{name}")
            if path.startswith("hw/"):
                return path[3:]
        return None
    if name.startswith("hw/"):
        name = name[3:]
        if name.startswith("include/") or name.split("/")[0] in private:
            return name
        return "include/hw/" + name
    if name.split("/")[0] in private:
        return name
    return None


def violation(source: Path, header: str) -> str | None:
    part, owner = source.parts[:2]
    target = header.split("/")[0]
    if part in PORTABLE:
        return "use the interfaces in core"
    if target == "include":
        return None
    if part == "tools" and (
        (owner == "pages" and header in {"desktop/device_profile.h", "desktop/folder_storage.h", "desktop/sim_display.h"})
        or (source.as_posix() == "tools/support/one_file.h" and header == "desktop/host_files.h")
    ):
        return None
    if part != "hw" or owner == "include":
        return "use a public hardware header"
    if header == "devices.h":
        if source.as_posix() == "hw/desktop/device_profile.cpp" or (
            owner not in SHARED and source.name == "platform.cpp" and owner != "desktop"
        ):
            return None
        return "only port selection and simulator profiles may name device configurations"
    if "/" not in header or target in SHARED or target == owner:
        return None
    # The Xteink firmware selects one of these ports at startup.
    if "xteink" in (owner, target) and {owner, target} <= {"xteink", "x3", "x4"}:
        return None
    return f"hw/{target} is private to its port"


def part_sources(root: Path, part: str) -> list[Path]:
    """The project's own source files in a part's folder, in order."""
    sources = []
    for folder, dirs, files in os.walk(root / part):
        if Path(folder) == root / "app/firmware":
            dirs[:] = [d for d in dirs if d not in {"managed_components", "build"} and not d.startswith("build-")]
        dirs.sort()
        sources += [Path(folder) / name for name in sorted(files) if Path(name).suffix in SUFFIXES]
    return sources


def main() -> int:
    root = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).resolve().parents[1]
    sources: list[Path] = []
    for part in sorted(PORTABLE | {"app", "hw", "tools"}):
        found = part_sources(root, part)
        if not found:
            # A wrong folder, or a part that has moved: the script would check less than it claims to.
            print(f"error: no source files in {root / part}", file=sys.stderr)
            return 2
        sources += found
    # New port directories are private unless explicitly shared.
    private = {p.name for p in (root / "hw").iterdir() if p.name != "include"}
    failed = False
    for path in sources:
        source = path.relative_to(root)
        for number, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
            if match := INCLUDE.match(line):
                header = hardware_header(source, match[1], private)
                if header and (why := violation(source, header)):
                    print(f"{source.as_posix()}:{number}: {match[1]}: {why}")
                    failed = True
    if not failed:
        print(f"{len(sources)} files checked, every hardware include is allowed.")
    return int(failed)


if __name__ == "__main__":
    sys.exit(main())
