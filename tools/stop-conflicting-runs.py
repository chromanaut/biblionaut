#!/usr/bin/env python3
"""Cancels the unfinished runs of each open pull request that conflicts with
main.

A pull request's run tests the merge of the pull request into main as main
was when the run started. When a push to main makes the pull request
conflict, GitHub tells that run nothing, and the run goes on to the end, on
the project's Mac among other runners. The pull request cannot merge until
someone pushes to it again, and that push starts a new run, so the old run
only holds runners. A workflow runs this script on every push to main
(.github/workflows/conflicts.yml).

GitHub works out whether a pull request conflicts only when something asks,
and answers "unknown" until it has. The script asks about every open pull
request into main, then asks again every few seconds about each one that
GitHub has not answered, for about two minutes, and leaves alone a pull
request that is still unanswered then. It counts a pull request as merging
cleanly only when GitHub made its test merge with main's newest commit: just
after a push, GitHub can still give the answer it worked out for the older
main. It takes an answer that a pull request conflicts as it is.

For each pull request that conflicts, the script cancels every run that the
pull request's newest commit started, of any workflow, that has not
finished. GitHub refuses to cancel a run that has just finished, and the
script reports that and goes on.

Usage: tools/stop-conflicting-runs.py [--dry-run] [--repository OWNER/NAME]
  --dry-run reports what the script would cancel, and cancels nothing.
  --repository names the repository; by default the script takes
  GITHUB_REPOSITORY, which GitHub's runners set, or the repository that the
  checkout's origin names.
  The script needs a token in GITHUB_TOKEN or GH_TOKEN (`gh auth token`
  prints one); to cancel runs, the token needs permission to write actions.

It prints a line for each pull request, and exits with 1 if a request to
GitHub fails.
"""

from __future__ import annotations

import json
import os
import re
import subprocess
import sys
import time
import urllib.error
import urllib.request
from pathlib import Path
from typing import Iterator, NamedTuple, Protocol

ROOT = Path(__file__).resolve().parent.parent
BASE = "main"
ROUNDS = 20  # How many times the script asks about a pull request that GitHub has not answered,
WAIT = 6.0  # with this many seconds between rounds: about two minutes in all.


class GitHubError(RuntimeError):
    pass


class Pull(NamedTuple):
    number: int
    state: str  # "open" or "closed".
    head: str  # The SHA of the pull request's newest commit.
    mergeable: bool | None  # None while GitHub has not worked it out.
    merge: str | None  # The SHA of GitHub's test merge of the pull request into main.


class Run(NamedTuple):
    id: int
    name: str  # The workflow's name.
    finished: bool


class Repository(Protocol):
    def newest(self) -> str: ...
    def open_pulls(self) -> list[int]: ...
    def pull(self, number: int) -> Pull: ...
    def parents(self, commit: str) -> list[str]: ...
    def runs(self, head: str) -> list[Run]: ...
    def cancel(self, run: int) -> bool: ...


class GitHub:
    """One repository, through GitHub's REST API."""

    def __init__(self, repository: str, token: str) -> None:
        self.base = f"https://api.github.com/repos/{repository}"
        self.token = token

    def request(self, method: str, path: str, *, refused: tuple[int, ...] = ()) -> tuple[int, object]:
        request = urllib.request.Request(self.base + path, method=method, headers={
            "Accept": "application/vnd.github+json",
            "Authorization": f"Bearer {self.token}",
            "User-Agent": "biblionaut-stop-conflicting-runs",
        })
        try:
            with urllib.request.urlopen(request, timeout=30) as answer:
                body = answer.read()
                return answer.status, json.loads(body) if body else None
        except urllib.error.HTTPError as error:
            if error.code in refused:
                return error.code, None
            raise GitHubError(f"{method} {path}: {error.code} {error.reason}") from None
        except (urllib.error.URLError, OSError, ValueError) as error:
            raise GitHubError(f"{method} {path}: {error}") from None

    def get(self, path: str) -> object:
        return self.request("GET", path)[1]

    def newest(self) -> str:
        return self.get(f"/branches/{BASE}")["commit"]["sha"]

    def open_pulls(self) -> list[int]:
        numbers = []
        for page in range(1, 11):
            listed = self.get(f"/pulls?state=open&base={BASE}&per_page=100&page={page}")
            numbers += [pull["number"] for pull in listed]
            if len(listed) < 100:
                break
        return numbers

    def pull(self, number: int) -> Pull:
        pull = self.get(f"/pulls/{number}")
        return Pull(number, pull["state"], pull["head"]["sha"], pull.get("mergeable"), pull.get("merge_commit_sha"))

    def parents(self, commit: str) -> list[str]:
        return [parent["sha"] for parent in self.get(f"/git/commits/{commit}")["parents"]]

    def runs(self, head: str) -> list[Run]:
        listed = self.get(f"/actions/runs?event=pull_request&head_sha={head}&per_page=100")["workflow_runs"]
        return [Run(run["id"], run["name"], run["status"] == "completed") for run in listed]

    def cancel(self, run: int) -> bool:
        """Whether GitHub accepted the cancel; it refuses one for a run that has finished."""
        return self.request("POST", f"/actions/runs/{run}/cancel", refused=(409,))[0] != 409


def answer(repository: Repository, number: int, newest: str) -> tuple[str | None, Pull]:
    """"conflicts", "merges" or "closed"; None while GitHub has not worked it
    out against main's newest commit."""
    pull = repository.pull(number)
    if pull.state != "open":
        return "closed", pull
    if pull.mergeable is False:
        return "conflicts", pull
    if pull.mergeable and pull.merge and newest in repository.parents(pull.merge):
        return "merges", pull
    return None, pull


def stop(repository: Repository, *, dry_run: bool, rounds: int = ROUNDS, wait: float = WAIT,
         sleep=time.sleep) -> Iterator[str]:
    """Cancels the unfinished runs of each open pull request that conflicts,
    and yields a line for each pull request as it deals with it."""
    newest = repository.newest()
    waiting = sorted(repository.open_pulls())
    if not waiting:
        yield f"No pull request into {BASE} is open."
        return
    answered: dict[int, tuple[str, Pull]] = {}
    for turn in range(rounds):
        if turn:
            sleep(wait)
        for number in waiting:
            said, pull = answer(repository, number, newest)
            if said:
                answered[number] = (said, pull)
        waiting = [number for number in waiting if number not in answered]
        if not waiting:
            break

    for number, (said, pull) in sorted(answered.items()):
        if said == "merges":
            yield f"#{number}: merges cleanly with {BASE} at {newest[:8]}."
            continue
        if said == "closed":
            yield f"#{number}: was closed while the script ran."
            continue
        unfinished = [run for run in repository.runs(pull.head) if not run.finished]
        if not unfinished:
            yield f"#{number}: conflicts with {BASE}, and has no unfinished run."
            continue
        done = []
        for run in unfinished:
            if dry_run:
                done.append(f"would cancel {run.name} {run.id}")
            elif repository.cancel(run.id):
                done.append(f"cancelled {run.name} {run.id}")
            else:
                done.append(f"{run.name} {run.id} had finished")
        yield f"#{number}: conflicts with {BASE}; " + "; ".join(done) + "."
    for number in waiting:
        yield f"#{number}: GitHub had not said whether it conflicts after {rounds} questions; left alone."


def origin_repository() -> str | None:
    """OWNER/NAME of the GitHub repository that the checkout's origin names."""
    try:
        url = subprocess.run(["git", "-C", str(ROOT), "remote", "get-url", "origin"], capture_output=True,
                             text=True, check=True).stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        return None
    found = re.search(r"github\.com[:/]([^/]+/[^/]+?)(?:\.git)?$", url)
    return found.group(1) if found else None


def main(arguments: list[str]) -> int:
    dry_run = False
    repository = os.environ.get("GITHUB_REPOSITORY")
    while arguments:
        option = arguments.pop(0)
        if option == "--dry-run":
            dry_run = True
        elif option == "--repository" and arguments:
            repository = arguments.pop(0)
        elif option in ("-h", "--help"):
            print(__doc__.strip())
            return 0
        else:
            print(f"stop-conflicting-runs: unknown argument {option}; --help lists the arguments", file=sys.stderr)
            return 2
    repository = repository or origin_repository()
    if not repository:
        print("stop-conflicting-runs: name the repository with --repository OWNER/NAME", file=sys.stderr)
        return 2
    token = os.environ.get("GITHUB_TOKEN") or os.environ.get("GH_TOKEN")
    if not token:
        print("stop-conflicting-runs: set GITHUB_TOKEN or GH_TOKEN to a token (`gh auth token` prints one)",
              file=sys.stderr)
        return 2
    try:
        for line in stop(GitHub(repository, token), dry_run=dry_run):
            print(line, flush=True)
    except GitHubError as error:
        print(f"stop-conflicting-runs: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
