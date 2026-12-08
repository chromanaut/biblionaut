#!/usr/bin/env python3
"""Fails if a firmware build's ESP-IDF settings are not what its defaults say.

ESP-IDF generates a build's settings, its sdkconfig, from the defaults files
the first time it builds in a directory, and keeps them after that. It
ignores a change to the defaults, or another version of ESP-IDF, until
someone deletes the file, and nothing else reports the difference. A
firmware built with a sdkconfig kept from before the fonts partition had no
fonts partition, and 13 KB less heap.

So the firmware's build runs this script once ESP-IDF has generated its
settings, and stops if the script fails. Every setting that a defaults file
names must have that file's value in sdkconfig. Where several files name a
setting, the last one wins, as in ESP-IDF, which writes a setting given as
`n` as `# CONFIG_X is not set` in sdkconfig. And sdkconfig must come from
the version of ESP-IDF that is building.

Usage: tools/check-sdkconfig.py SDKCONFIG IDF_VERSION DEFAULTS...

Prints nothing if they agree. If not, prints what disagrees and exits 1.
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

SETTING = re.compile(r"^(CONFIG_[A-Za-z0-9_]+)=(.*)$")
NOT_SET = re.compile(r"^# (CONFIG_[A-Za-z0-9_]+) is not set$")


def settings(path: Path) -> dict[str, str]:
    """The settings that a file gives, with `n` for a setting that is not set."""
    found: dict[str, str] = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if match := SETTING.match(line):
            found[match[1]] = match[2]
        elif match := NOT_SET.match(line):
            found[match[1]] = "n"
    return found


def main(argv: list[str]) -> int:
    if len(argv) < 4:
        print(__doc__.split("Usage: ")[1].splitlines()[0], file=sys.stderr)
        return 2
    sdkconfig = Path(argv[1])
    version = argv[2]
    has = settings(sdkconfig)

    # What the defaults ask for, and which file asked for it last.
    wanted: dict[str, tuple[str, str]] = {}
    for name in argv[3:]:
        defaults = Path(name)
        for setting, value in settings(defaults).items():
            wanted[setting] = (value, defaults.name)

    wrong = []
    for setting, (value, source) in wanted.items():
        if setting not in has:
            wrong.append(f"{setting}: {source} says {value}, and it does not have it")
        elif has[setting] != value:
            wrong.append(f"{setting}: {source} says {value}, and it says {has[setting]}")
    made_by = has.get("CONFIG_IDF_INIT_VERSION", "").strip('"')
    if made_by != version:
        wrong.append(f"made by ESP-IDF {made_by or 'of a version it does not say'}, and {version} is building")

    if not wrong:
        return 0
    print(f"{sdkconfig} is not what the defaults say:", file=sys.stderr)
    for line in wrong:
        print(f"  {line}", file=sys.stderr)
    print(
        "ESP-IDF made it from them the first time it built here, and keeps it whatever they say later. "
        "Delete it, and the next build makes it again from them.",
        file=sys.stderr,
    )
    return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
