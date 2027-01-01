# Checks

## Run checks locally

Run commands from the repository root.
For code changes, start with the [host build](building.md#host-build).
Configure each preset once before you build it, for example with `cmake --preset host`.

| Check | Command |
|---|---|
| The tests, with sanitizers and [the standard library's checks](#the-standard-librarys-checks) | `cmake --build --preset host && ctest --preset host` |
| The same tests, optimized and without sanitizers | `cmake --build --preset host-release && ctest --preset host-release` |
| The fuzz targets, over the inputs in the repository | Part of both runs: `ctest --preset host -R '^fuzz'` runs them alone |
| [The cost of importing and paging real books](costs.md) | Part of both runs (`e2e.CorpusCosts`): `tools/check-costs.py --rewrite` rewrites the baseline |
| [Drawn pages and screens](drawn-pages.md) | Part of both runs (`e2e.DrawnPages`): `tools/check-drawn-pages.py --rewrite` rewrites the baseline |
| [CI's Linux builds](#the-linux-check) | `tools/linux-check.sh` |
| The desktop application with its window | `cmake --preset window && cmake --build --preset window && ctest --preset window` |
| [The tests that start threads](#two-tasks-at-once) | `cmake --preset threads && cmake --build --preset threads && ctest --preset threads` |
| Formatting | `tools/check-format.sh` (`--fix` rewrites files) |
| [Hardware includes](#hardware-includes) | `python3 tools/check-hardware.py` |
| [Banned constructs](#banned-constructs) | `tools/check-banned.py` |
| [Documents and header comments](#documents-and-header-comments) | `tools/check-docs.py` (`--fix` puts each sentence on its own line) |
| [clang-tidy](#clang-tidy) on the host build | `tools/check-tidy.sh` |

Run these after a firmware build (`tools/idf build`), and give each the build directory if it is not `app/firmware/build`:

| Check | Command |
|---|---|
| The FatFS patch ([directory writes](storage.md#creating-and-growing-directories)) and the card driver's recovery after a [rejected write](storage.md#writes-that-the-card-rejects) | `tools/check-fatfs.py` |
| [Calls that can throw](#banned-constructs) in the portable parts | `tools/check-firmware-symbols.sh` |
| [clang-tidy](#clang-tidy) on the code that the firmware compiles | `tools/check-firmware-tidy.py` |
| [The firmware's size](#the-firmwares-size) | `tools/check-firmware-size.py` |

The formatting check and clang-tidy need the LLVM major version in `tools/llvm-version`.
Install it with `brew install llvm@VERSION` on macOS, or with `tools/setup-ubuntu.sh` on Ubuntu 26.04.

The `host` and `host-release` presets run one test per processor.
To choose another number, pass `-j N` to `ctest`.
CTest starts the tests that failed last time first, and then the slowest ones.
Tests run side by side, so a test may write only files that no other test writes.

## How CI runs the checks

CI (`.github/workflows/ci.yml`) runs all checks for every pull request, push to `main`, and merge group.
If a pull request changes only Markdown files, PNGs under `docs/images/`, and `docs/size-exceptions`, CI runs only `tools/check-docs.py`.

`CI passed` is the only check that a pull request needs before it can merge.
That job waits for all the others, and fails unless each one passed or was skipped for a documents-only change.

When you change a workflow:

- Add each new job to the `needs` of `CI passed`, or nothing waits for it.
- Give each job a limit (`timeout-minutes`), several times as long as the job takes.

A new run of a pull request cancels its previous run, and so does closing or merging the pull request.
A push to `main` waits for `main`'s run in progress, so that every run that starts there produces a result.

Each board's firmware job checks the default build and the book viewer.
Dual-core boards also build the viewer with `BN_PICTURE_JOBS` and `BN_IMPORT_JOBS`.
Each build has its own directory and `sdkconfig`, and runs all four firmware checks.
When adding a board to the matrix, set [size limits](#the-firmwares-size) for each build.

The macOS `host-release` job and the Linux `host` job also run the [shaping check](fonts.md#multilingual-shaping-check).
The Linux job runs it with the limits of a device without PSRAM (`BN_COMPACT_BOOK_FONTS`).
If `e2e.DrawnPages` fails, its job uploads an artifact with images of the pages that differ.

A separate workflow looks for new fuzz inputs (`.github/workflows/fuzz.yml`, [Fuzzing](fuzzing.md)), and no pull request waits for it.

## Documents and header comments

`tools/check-docs.py` checks every Markdown file and every C++ header that Git tracks.
[CLAUDE.md](../CLAUDE.md#writing) has the rules for writing the text itself.

**One sentence per line.**
Git merges line by line, so two people can change different sentences of a paragraph without a conflict.
A table row is always one line, so the script limits its length (`MOST_IN_A_ROW`, without the addresses of links).

**Links.**
Every link must lead to a file that exists, and to a section that exists if the link names one.
The script does not open web addresses, because a site that is down would fail an unrelated pull request.
It does not check the names of sections in code comments.

**Headings and tables.**
The script rejects a heading or a table cell that begins with "What", "Which", or "Where".
Use a noun, such as "Contents", which is shorter and easier to find.
The script does not check comments or other clauses.

**Length.**
The script limits the words in a document (`MOST_WORDS`) and the lines in a header's comment (`MOST_COMMENT_LINES`), because text tends to grow.
Shorten a file that is over its limit.
If it must be longer, add it to `docs/size-exceptions`, where reviewers see the change.
Remove the file from that list once it fits, or the script fails.

**Lists of documents.**
`docs/README.md` and the table after "Where to start:" in `CLAUDE.md` must each name every document in `docs/`, so that developers can find a new one.

If you name files, the script checks only those files, and neither the lists of documents nor `docs/size-exceptions`.
Run it without arguments before you hand work over.

## Hardware includes

`tools/check-hardware.py` checks the includes in the project's sources, even in code that the host build leaves out.

- Every part except `app` and `hw` reaches hardware only through `core`.
- The application and the public hardware headers include only the public interface of `hw`.
- A port's directory is private, except that every port can use `esp32`, `panel`, `parts`, and `s3panel`.
  `xteink` can also include the headers of `x3` and `x4`, and they can include those of `xteink`.
- Only a board's `platform.cpp` and the desktop's `device_profile.cpp` can include `devices.h`, which defines the configuration of each device.
- Tests can include private headers, and the host tools can include a few of the desktop port's headers.

The check exits with 2 if a part has no source files, for example because the part moved.

## Banned constructs

`tools/check-banned.py` rejects code in the portable parts (`core`, `epub`, `draw`, and `layout`) that breaks [their rules](architecture.md#the-rules-of-the-portable-parts):

- standard types and algorithms that allocate from the general heap, such as `std::string`, `std::vector`, and `std::stable_sort`;
- `new`, `delete`, `malloc`, and the rest of the heap's own functions;
- iostreams, `std::print`, and C stdio streams such as `printf` and `FILE*`;
- `.value()`, `std::visit`, and `std::get` in a file that names `std::variant`, which abort where they would otherwise throw;
- `using namespace std`, which would hide these names from the check.

The check also reads the project's own sources in `third_party/unicode` and `third_party/hyph-en-us`, which run on the device.
It allows placement new into the caller's memory, `snprintf` into a caller's buffer, and the heap's functions in `core/src/runtime`, which defines `operator new` and `operator delete`.
It prints each construct with its file and line:

```
epub/src/banned.cpp:7: std::string allocates from the general heap; use an arena or a fixed-capacity container
...
```

The check reads text, so it misses a banned type behind an alias, or a call that a macro makes.
`tools/check-firmware-symbols.sh` reads the compiled libraries of the same parts instead, and finds every call into exception support.
It also checks that the book viewer's firmware links FreeType, HarfBuzz, and SheenBidi.

## The standard library's checks

Every build with a sanitizer or the fuzzing engine, except MSVC's, also turns on the standard library's own checks (the root `CMakeLists.txt`).
The library then prints the failed condition and aborts when code:

- indexes a `std::array`, a `std::span`, or a `std::string_view` past its end;
- makes a span longer than its memory, with `first`, `last`, or `subspan`;
- reads an empty `std::optional`, or the value of a `std::expected` that holds an error, with `*` or `->`.

No sanitizer reports the second or the third mistake.
AddressSanitizer reports the first mistake only if the access leaves the whole object, so it misses a write past an array into the next member of the same class.

The firmware and the `host-release` build do not have these checks.
`tests/unit/core/library_checks_test.cpp` makes each mistake and expects the library's report.

## The Linux check

`tools/linux-check.sh` makes CI's two Linux host builds in Docker, with GCC 15 on Ubuntu 26.04.
Run it if you develop on a Mac, because GCC and libstdc++ reject code that Apple's clang and libc++ accept.

The script runs no tests by default, because CI's Linux jobs run them for every pull request.
`--tests`, or arguments for `ctest` such as `-R PATTERN`, runs them.
Run the tests after you change how code handles memory.
GCC's sanitizers and the Linux C library find faults that a Mac does not, such as a null pointer passed to `memset`.

Each checkout has its own two Docker volumes, so that only the first run builds everything.
Each run prints their names: remove them with `docker volume rm` when you delete the checkout.
Docker on an Apple silicon Mac runs arm64 Linux, while CI runs x86-64.

## clang-tidy

Two runs cover the code, because no single build compiles all of it.
`.clang-tidy` lists the checks, and every finding is an error.

**`tools/check-tidy.sh`** examines everything that the host build compiles.
It also runs `tools/check-header-includes.py`, which reports the includes that a header does not use, and the headers that do not compile alone.
To run only that script, give it an existing build: `tools/check-header-includes.py build/host`.

**`tools/check-firmware-tidy.py`** checks device and font code in each build.
CI checks portable code once per chip, and again with both jobs on the T5 and Metalio E-Ink 4 Plus.
Other builds use `--device-only`, which rejects unexpected definitions in portable code.
The script lists unchecked files.
If a switch enables code you changed and CI omits that switch, build with it and run the script.

[CLAUDE.md](../CLAUDE.md#conventions) explains how to fix the common findings.
The firmware run does not report unused includes in device code, because another board or switch can need an include that this build does not.

## Drivers and ports on the desktop

Two test programs compile device code against small replacements for ESP-IDF's headers:

- `panel_tests` runs the panel drivers except the SSD1677's (`hw_tests` runs it), most power ports, and some touch and battery drivers against a model of the clock, pins, buses, and tasks (`tests/support/panel_idf/`).
- `port_tests` runs the inputs of three boards, the sleep of the Metalio E-Ink 4 Plus, and the detection of the Metalio E-Ink 4, against a model of a board (`tests/support/port_idf/`).
  Some of its tests are GoogleTest death tests, because a wake restarts the chip and because the firmware detects its board only once in a run.

These tests check the order of a driver's commands and its reaction to a part that does not answer, but not the behavior of real parts.
The models run one task at a time, so the tests show nothing about two cores.

The programs are separate from `hw_tests` because the replacements define functions that the desktop port also defines.
MSVC does not build them.

## Two tasks at once

`thread_tests` tests code that two tasks share, or that a task shares with an interrupt handler, such as `core/handoff.h` and `hw/busy_watch.h`.
One thread plays each side, and the threads run the firmware's own code thousands of times.

A race is a fault on two cores, but it rarely changes a test's results.
The `threads` preset therefore builds `thread_tests` with ThreadSanitizer, which reports two accesses to the same memory if one is a write and neither a lock nor an atomic orders them.
ThreadSanitizer cannot share a build with AddressSanitizer, and MSVC does not have it.

When you add a test to `thread_tests` (`tests/CMakeLists.txt`):

- Do everything that the firmware does on each side: wait on the signal, query the shared state, and stop early.
- Do not synchronize the threads with a signal that only the test uses, because that orders accesses that the code leaves unordered.
- Read the shared data where the code uses it, into memory that the test sets up before the threads start.
- **Remove each ordering from the code under test, one at a time, and check that the test fails.**
- If one thread checks what it sees while the others work, use `tests/support/thread_progress.h`.
  Otherwise a busy computer can finish the other threads first, and the test then checks nothing.

ThreadSanitizer reports no race between atomics.
If an ordering protects only atomics, as in a gauge (`core/metrics.h`), check it by reading the code.

On Apple's systems, ThreadSanitizer by default ignores copies that the compiler makes with `memcpy`.
`tests/support/thread_sanitizer_options.cpp` makes it check them.

## The queue for heavy checks

`tools/linux-check.sh`, `tools/check-tidy.sh`, `tools/check-firmware-tidy.py`, and `tools/fuzz.py` each use every processor for minutes.
If two of them ran at the same time, each would take twice as long.
So `tools/queued` gives each command a turn, whichever checkout starts it.

| To run | Use |
|---|---|
| Another command that needs the whole machine | `tools/queued COMMAND` |
| A command that uses few processors | `tools/queued --cores 2 COMMAND`, which shares the machine with other commands that state their processors |
| A command that finishes within half a minute, or that might never end | `tools/queued --limit 30 COMMAND`, which ends the command and all that it started at the limit |
| A command that is neither urgent nor being timed | `tools/queued --background COMMAND`, which runs at the machine's lowest priority |
| A command on a device | `tools/queued --name x4 COMMAND`, which uses a separate queue |

- **Order.**
  A command starts only after every command that arrived before it has started.
  The exception is a short command: its limit is half a minute or less, or its last turns were that short.
  While a longer command runs, a short command starts as soon as a processor is free.
- **Background.**
  No command in another queue waits for a background command.
  On a Mac, the command runs only on the efficiency cores, and does about a ninth of the work per minute while the other cores are busy.
- **Limits.**
  The queue sends SIGTERM at the limit, and SIGKILL five seconds later.
  If a script starts a command with a limit, Ctrl-C stops the script but not the command.
- **End of a turn.**
  The command itself holds the locks of its turn, so the turn ends when the command and everything that it started have ended.

`tools/queued --list` prints what is running and what is waiting, and `--watch` keeps printing it:

```
...
heavy: running: build/host-release/tests/draw_tests, in ~/biblionaut, since 21:43:33, process 45422, 1 core.
heavy: waiting: tools/check-tidy.sh, in ~/biblionaut, since 21:43:48, process 46558.
...
```

The queue records each turn in `~/.cache/biblionaut/queue/turns.log`, with its waiting time, its duration, and the number of busy processors.
If few processors were busy during a turn that had the whole machine, run that command with `--cores`.

These environment variables change the queue:

| Variable | Effect |
|---|---|
| `BN_QUEUE_OFF` | Runs the command immediately, without a turn or a limit |
| `BN_QUEUE_CORES`, `BN_QUEUE_BACKGROUND_CORES` | Set the number of processors that the queue, or the background queue, shares out |
| `BN_QUEUE_BRIEF` | Sets how many seconds a short command can take, or turns the exception off with 0 |

## The firmware's size

`tools/check-firmware-size.py` fails a firmware build that uses more than its limits in `app/firmware/size-limits`.
**If your change needs more, raise the limit in the same pull request**, so that reviewers see the growth.
The script prints the new line:

```
$ tools/check-firmware-size.py build/fw-book-viewer
The firmware built with -DBN_BOOK_VIEWER=ON is over its limit for image in app/firmware/size-limits:
  image  545071 bytes, over its limit of 524288 (line 24) by 20783
  dram    73509 bytes, of 75776
...
  image 589824 -DBN_BOOK_VIEWER=ON
```

The script checks two of ESP-IDF's own figures:

- `image`, the size of the app image, which must fit the app partition (`app/firmware/partitions.csv`);
- `dram`, the internal RAM that code and static data use before anything runs, which reduces the heap.

Each limit names the build's switches as you pass them to `tools/idf`.
The script compares the `BN_` settings in the build's `CMakeCache.txt` with their defaults to find those switches.
A build with switches but no limits, such as a device check, passes, unless you give `--require-limits`, as CI does.

Keep a blank line or a comment between any two limits.
Git treats changes to adjacent lines as one change, so two pull requests that raised adjacent limits would conflict.

### The size of a class or a file's code

`tools/measure-size.py` measures a class, or the code of one source file, with the firmware's compiler.
Use it for every size that a document states for the device, because the desktop is 64-bit and the devices are 32-bit.

```
$ tools/measure-size.py core::SlotFile core/src/slot_file.cpp
core::SlotFile: 644 bytes, aligned to 4 (core/include/core/slot_file.h)
core/src/slot_file.cpp:
  flash 958 bytes: 928 of code, 30 of constants
  RAM   0 bytes
```

The script needs only a configured firmware (`tools/idf reconfigure`), and compiles the current sources itself.
`--build app/firmware/build-t5` measures for another board.
For a type that a `.cpp` file or another project defines, name the file with `--in FILE`.

A source file usually adds less to the firmware than the script prints, because the linker leaves out unused code.
To measure a change's effect on the image, compare the output of `tools/check-firmware-size.py` for two builds.

### The largest block the heap can allocate

The ESP32-C3's heap cannot provide one block as large as all its free memory.
The functions in `checks/setup.h` and `app/viewers.h` allocate each check or viewer as one block at start, so `app/firmware/main/app_main.cpp` limits those classes to 128 KiB (`kMostInOnePiece`) with a `static_assert`.
Allocate anything more that a check or a viewer needs in separate blocks.

## CI's Macs

The lint job, the two macOS host builds, and the threads job run on a Mac.
For a pull request from a branch of this repository, they use the project's own Mac, whose label is the repository variable `MAC_RUNNER`.
Without that variable, and for pushes to `main`, merge groups, and pull requests from forks, they use GitHub's Macs.

A pull request runs its own version of the workflow, so a pull request from a fork could select the project's Mac.
The repository's settings therefore require approval before a workflow runs for an outside contributor (Settings, Actions, General).
**Before you approve such a run, read what the pull request changes under `.github/`.**

The project's Mac runs one job at a time, from a clean checkout.
A job there cannot install tools, because its account cannot change Homebrew.
The Mac's maintainer installs CMake, Ninja, Python 3, and LLVM.
**Install the new LLVM there before you change `tools/llvm-version`**, or the lint job fails.

If the project's Mac is off, its jobs wait for up to a day.
To use GitHub's Macs instead, run `gh variable delete MAC_RUNNER`.
Then cancel each waiting run and rerun all its jobs, because a rerun of only the failed jobs keeps the old choice.
To use the project's Mac again, run `gh variable set MAC_RUNNER --body mini`.

## Pull requests that conflict with main

If a push to `main` makes a pull request conflict, the pull request's run continues on an outdated merge.
On every push to `main`, `.github/workflows/conflicts.yml` therefore runs `tools/stop-conflicting-runs.py`, which cancels all unfinished runs of each conflicting pull request.
The pull request needs a push before it can merge, and that push starts a new run.

GitHub determines whether a pull request conflicts only after someone requests the answer, so the script repeats its request for up to two minutes.
A pull request must never start this workflow, because its code would then run with permission to cancel runs.

`--dry-run` shows what the script would cancel:

```
$ GH_TOKEN=$(gh auth token) tools/stop-conflicting-runs.py --dry-run
#508: merges cleanly with main at c8436440.
```

## CI's compiler cache

The project's Mac shares one [compiler cache](building.md#reusing-compiled-files) across presets.
GitHub's runners first try the latest `main` build of the preset or board, then the pull request and related builds.
A board's configurations share 512 MB.
Each build reports its own cache hits and misses.

Each push to `main` saves a cache once all its configurations compile and link, even if tests fail.
After each upload, `tools/retire-ccache.py` confirms the new cache on GitHub before deleting older copies for that target.
Only builds on `main` have permission to delete caches.
Pull requests from this repository save only missing caches.
Forks and merge groups save none.

## CI's downloads

Each job that builds restores the [folder of downloads](building.md#dependencies-and-downloads) from GitHub's cache.
Each one except the threads job saves it again if it downloaded anything, even if the job failed.
A job therefore needs no server for a file in the cache.

The cache keeps old versions.
To empty it, delete the caches whose names begin with `downloads-` (`gh cache delete`).

## Firmware image trial

`.github/workflows/firmware-image.yml` measures whether the firmware jobs would start faster from a Docker image that holds ESP-IDF and the tools (`tools/firmware-ci.Dockerfile`).
`ci.yml` does not use the image.

If a pull request changes the image's inputs, the workflow builds the image, and runs the Eegoread A4's build and checks in it.
To publish the image and measure it, run `gh workflow run firmware-image.yml --ref main`.
If the repository variable `PUBLISH_FIRMWARE_IMAGE` is `true`, changes on `main` and a weekly schedule also publish it.

Fresh runners then pull the image, and each builds and checks one board.
Each job's summary compares the time to pull the image with the time of the setup steps in `ci.yml`.
Do not compare the total times if `ci.yml` reused compiled files, because the trial has no compiler cache.

To test the image locally, give the script a clean clone, which Docker mounts read-only:

```sh
docker build --platform linux/amd64 -f tools/firmware-ci.Dockerfile -t firmware-tools:trial tools
trial="$(mktemp -d)"
git clone --depth 1 "file://$PWD" "$trial/checkout"
tools/queued docker run --rm --platform linux/amd64 -v "$trial/checkout:/checkout:ro" \
  firmware-tools:trial /checkout/tools/check-firmware-image.sh eegoreada4
```

## Dependencies

The file that downloads a library pins the library's version and the SHA-256 of the download.
`tools/setup-idf.sh` pins ESP-IDF by its release and its commit, because someone can move a tag.
The script checks the commit before it runs anything from the clone.

`tools/check-deps.py` compares each pin in its `DEPENDENCIES` (not HarfBuzz or SheenBidi) with the highest released version, and fails if a pin is behind:

```
expat       2.10.0      2.11.0 is available: update the pin in third_party/expat/CMakeLists.txt
FreeType    2.15.0      up to date
...
check-deps: 4 dependencies have a newer release; update each pin's version and hash together, and its dependency's entry in THIRD_PARTY.md
```

`.github/workflows/deps.yml` runs the script every day.
Update expat first, because it parses the XML of every book, and its releases fix faults that a file can trigger.

To update a pin, change the version and the hash together, and the entry in `THIRD_PARTY.md`.
For ESP-IDF, the hash is `IDF_COMMIT`, and a comment in `tools/setup-idf.sh` gives the command that prints it.
For the [Eegoread touch program](eegoreada4.md#touch), check the source archive and the packed program against the hashes in `app/firmware/gslx680.cmake`.

The workflows pin each action to a commit, with its version in a comment, so that a moved tag cannot change what runs here.
If an action has a newer release, Dependabot (`.github/dependabot.yml`) opens a weekly pull request that updates both.

## On Windows

Run these in a [Native Tools Command Prompt](building.md#on-windows):

- the `host`, `host-release`, and `window` presets;
- `python tools/check-banned.py`, `python tools/check-docs.py`, and `python tools/check-hardware.py`.

Run the other checks [in WSL](building.md#in-wsl), in a separate clone: the `threads` preset, formatting, clang-tidy, fuzzing, and the firmware's build and checks.
In place of `tools/linux-check.sh`, build the `host` and `host-release` presets there, without Docker.
