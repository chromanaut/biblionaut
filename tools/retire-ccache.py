#!/usr/bin/env python3
"""Retires the compiler caches replaced by one successful upload on main.

.github/actions/save-ccache passes the exact key it submitted to GitHub.
A cache save can return success without storing anything, so check for the
new entry before deleting any old one. A missing entry costs space until the
next build, which checks all older copies again.
"""

from __future__ import annotations

import json
import os
import re
import subprocess
import sys
import time
from datetime import datetime

MAIN = "refs/heads/main"


def target(key: str) -> str | None:
    """Returns the platform, chip and board or host preset, without the run or date."""
    match = re.fullmatch(r"(.+)-(?:main-\d+-\d+|\d{4}-\d{2}-\d{2})", key)
    if not match:
        return None
    name = match[1]
    # Before the board builds shared one cache, each configuration had
    # its own, and the Xteink's key used the name of the X4.
    if re.search(r"-esp32(?:c3|s3|s31)-", name):
        name = re.sub(r"-(?:default|viewer|jobs)$", "-all", name)
        name = name.replace("-esp32c3-x4-all", "-esp32c3-xteink-all")
    return name


def created(entry: dict) -> datetime:
    return datetime.fromisoformat(entry["created_at"].replace("Z", "+00:00"))


def replaced(entries: list[dict], key: str) -> list[int] | None:
    """Returns IDs safe to delete, or None if the new cache is not confirmed."""
    matches = [entry for entry in entries if entry["ref"] == MAIN and entry["key"] == key]
    if len(matches) != 1:
        return None
    new = matches[0]
    if not new["version"] or new["size_in_bytes"] <= 0:
        return None
    name = target(key)
    if not name:
        return None
    return [
        int(old["id"]) for old in entries
        if old["ref"] == MAIN and old["version"] == new["version"] and old["id"] != new["id"]
        and target(old["key"]) == name and created(old) < created(new)
    ]


def main(key: str) -> int:
    env = os.environ
    if env["GITHUB_EVENT_NAME"] != "push" or env["GITHUB_REF"] != MAIN:
        sys.exit("Only a push to main can retire caches.")
    prefix = f"ccache-v2-{env['RUNNER_OS']}-{env['RUNNER_ARCH']}-"
    suffix = f"-main-{env['GITHUB_RUN_ID']}-{env['GITHUB_RUN_ATTEMPT']}"
    if not key.startswith(prefix) or not key.endswith(suffix):
        sys.exit("The cache key does not belong to this runner and run attempt.")

    path = f"repos/{env['GITHUB_REPOSITORY']}/actions/caches"
    # GitHub may take a moment to list a new upload. Read all pages before
    # deleting anything, because deletions can change the page boundaries.
    for delay in (0, 1, 2, 4):
        if delay:
            time.sleep(delay)
        pages = subprocess.check_output(["gh", "api", "--paginate", "--slurp", "--method", "GET", path,
                                         "-f", f"ref={MAIN}", "-f", f"key={prefix}", "-F", "per_page=100"], timeout=20)
        entries = [entry for page in json.loads(pages) for entry in page["actions_caches"]]
        ids = replaced(entries, key)
        if ids is not None:
            break
    else:
        print(f"::warning::Could not confirm {key}. Kept the previous caches.")
        return 0

    print(f"Confirmed {key}. Retiring {len(ids)} older caches.")
    for cache_id in ids:
        print(f"Deleting cache {cache_id}")
        subprocess.run(["gh", "api", "--method", "DELETE", f"{path}/{cache_id}"], check=True, timeout=20)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))
