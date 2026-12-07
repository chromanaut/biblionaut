# Checks

CI runs all of these on every push to `main` and every pull request (`.github/workflows/ci.yml`), but for a pull request that changes nothing other than Markdown files.
None of the builds or tests reads a Markdown file, so such a pull request cannot change what they check.
CI's first job, What changed, asks GitHub which files a pull request changes, counting a file renamed by both its names; for one that changes only documents, the jobs that build and test are skipped, and only the documents are checked (`tools/check-docs.py`, in the job Documents).
A pull request needs one check to be merged, `CI passed`: the last job, which waits for all the others and fails if any of them failed or was cancelled, or was skipped for any reason but that one.
So a job can be added, renamed or skipped without changing the rules for `main`, and a new job goes in the `needs` of `CI passed`, or nothing waits for it.
To run them locally:

| Check | Command |
|---|---|
| Unit tests, with AddressSanitizer and UndefinedBehaviorSanitizer | `cmake --build --preset host && ctest --preset host` |
| The same tests in the optimised build, without sanitizers | `cmake --build --preset host-release && ctest --preset host-release` |
| Both as CI's Linux jobs build them: GCC 14 on Ubuntu, in Docker | `tools/linux-check.sh` (`--tests`, or arguments for `ctest`, runs their tests too) |
| The fuzz targets, over the inputs kept for them | Part of each of the three above; `ctest --preset host -R '^fuzz'` for those alone |
| What importing the books in `corpus/` and setting them in pages costs, against the baseline | Part of each of the three above (`e2e.CorpusCosts`); `tools/check-costs.py --rewrite` writes the baseline again when a change moves a count ([What the real books cost](costs.md)) |
| A handful of pages of the books in `corpus/`, drawn as a device draws them, against the baseline | Part of each of the three above (`e2e.DrawnPages`); `tools/check-drawn-pages.py --rewrite` writes the baseline again when a change draws a page otherwise ([Pages as a device draws them](drawn-pages.md)) |
| The desktop application with its window, and its end-to-end test (CI runs it on macOS, Linux and Windows) | `cmake --preset window && cmake --build --preset window && ctest --preset window` |
| The tests that start threads, with ThreadSanitizer ([Two tasks at once](#two-tasks-at-once)) | `cmake --preset threads && cmake --build --preset threads && ctest --preset threads` |
| Formatting | `tools/check-format.sh` (`--fix` to rewrite files) |
| Constructs the portable parts may not use (`std::string`, `std::vector`, `std::function`, `std::shared_ptr`, iostreams, C stdio streams, `.value()`) | `tools/check-banned.py` |
| Every Markdown file written a sentence to a line, and no row of a table over 300 characters, so that changes to different sentences of a paragraph merge | `tools/check-docs.py` (`--fix` to rewrite files) |
| clang-tidy (rules in `.clang-tidy`) on everything the host build compiles | `tools/check-tidy.sh` |
| clang-tidy on what the firmware build compiles: the device code, and the portable parts as built for the device | `tools/check-firmware-tidy.py` (after a firmware build) |
| Firmware builds | `tools/idf build` |
| The portable parts (`core`, `epub`, `draw`, `layout`) call nothing that can throw | `tools/check-firmware-symbols.sh` (after a firmware build) |
| The firmware's app image, and the RAM it takes, within the limits kept for each build ([The firmware's size](#the-firmwares-size)) | `tools/check-firmware-size.py` (after a firmware build) |

CI builds the firmware three times, at once, each a job named for what it builds: for the X4 and the X3 with no build switch (`X4 and X3`), the same with the book viewer (`X4 and X3, book viewer`: `tools/idf -DBN_BOOK_VIEWER=ON build`), which is how a book is read on a device and is otherwise compiled and linked by no check, and for the T5 (`T5`: `tools/idf --board t5 build`, [Other boards](building.md#other-boards)).
Each build has the three checks after it, given its build directory, and a report of its size in the job's summary.
The firmware job is a matrix of the three, so that another of the build switches ([Building](building.md)), or another board, is built too by adding an entry.

The formatting check and both clang-tidy runs need the LLVM major version named in `tools/llvm-version`: `brew install llvm@<version>` on macOS, and on Ubuntu 24.04, in WSL among them, `tools/setup-ubuntu.sh` installs it.
The project's own Mac, where CI's lint job runs, has it installed by hand, and needs the new one before that file changes ([CI's Macs](#cis-macs)).

The Linux run makes CI's two Linux builds and, unless it is asked to, runs no tests in them.
What GCC 14 and libstdc++ refuse, and Apple's clang and libc++ let by, shows in the builds, which compile the tests too: a header one library pulls in by itself and the other does not, a line GCC reads as a function's declaration, a struct given some of its members by name and not the rest.
The tests find what only GCC's sanitizers or the Linux C library catch, such as a null pointer handed to `fwrite`; CI's Linux jobs run them on every pull request, and `tools/linux-check.sh --tests` runs them here, as do arguments for `ctest` (`-R PATTERN`).
On a Mac with ten processors they take about two and a half minutes: as long as the two builds the first time in a checkout, and nearly all of a run after that, when only what changed is built again; and for all that time the run has the whole machine.

The Linux run keeps its two builds in Docker volumes, so that only the first run builds everything.
They are named for the checkout's directory (`biblionaut-linux-build` and `biblionaut-linux-build-release` for a checkout in `biblionaut`), and a run says which they are; remove them with `docker volume rm` when a checkout is done with.
Each checkout has its own because a build is only good for the tree it was made from: ninja builds again what is older than its source, and a file one checkout last changed a week ago is older than what was built from another checkout yesterday, so given that build nothing would be built and the tests run would be the other checkout's.
A volume therefore also records which checkout it was built from, and is emptied before it is used for any other.

Four of these take every processor for minutes: the Linux run, the two clang-tidy runs, and fuzzing.
Two started together, from two checkouts of the repository on one machine, each take twice as long, and with several people or programs at work on one machine that happens all the time.
So each of the four waits for its turn before it starts: `tools/queued` gives the machine to one command at a time, in the order they came, whichever checkout each was started from, and `tools/linux-check.sh`, `tools/check-tidy.sh`, `tools/check-firmware-tidy.py` and `tools/fuzz.py` go through it.

A command that keeps to a few processors does not need the machine to itself.
It says how many it uses, `tools/queued --cores 2 COMMAND`, and shares the machine with others that say so, for as long as what they ask for comes to no more than the machine has; one that says nothing has all of it.
The order is still the order they came: nothing begins until everything that came before it has begun, so a command that wants the whole machine is not kept waiting by small ones that come after it, and they wait behind it though there are processors free.

A command that is in no hurry and is not being timed holds the others up for nothing: a few minutes of fuzzing on two processors keep whatever wants the whole machine waiting, and everything behind that.
Such a command is run in the background, `tools/queued --background COMMAND`.
It has its turn in a queue of its own, `background`, which nothing in the other waits for, and it is run at the lowest priority the machine has.
On a Mac that is the one that keeps a process to the efficiency cores (`taskpolicy -b`), and the queue has as many processors to share out as there are of those; elsewhere it is `nice`'s lowest, and a quarter of the processors, one at the least (`BN_QUEUE_BACKGROUND_CORES` says another number).
`--cores` means there what it means anywhere.
The price is that the command gets much less done in a minute, about a ninth on a Mac whose other cores are busy, and reads and writes files slowly: it is given more minutes, or does less.
With every processor busy, a Mac may give it none for minutes on end.
With `BN_QUEUE_KEEP_PRIORITY` set to anything, a command in the background is run at the priority it was started at, still in the background's queue: the queue's own test does that where it waits for such commands to begin and end, and is not looking at what they are run at.
`tools/fuzz.py` takes two turns: the whole machine to build its targets, which is soon over, and then one in the background for its runs, a processor for each that goes on at once.

There is one exception to the order.
Most commands that come this way are over in seconds, a build of the file just changed, and left to the order most of the waiting there is would be theirs, behind something that takes a quarter of an hour and whatever is waiting for that to end.
So a command that has been short does not wait behind them: while something that is not short is running, it goes as soon as a processor is free, with as many as are free up to what it asked for, and `--list` and `--watch` say `brief` of it.
A command has been short if the last three turns written down for it, the same words in the same folder, of which there have to be two, each ran under half a minute (`BN_QUEUE_BRIEF` seconds where that is set, and with 0 none counts).
What came first is held up by this no longer than that: once nothing but short commands is running, no more of them begin until those that came first have.

A command can say how long it will be at the most, `tools/queued --limit 20 COMMAND`, and is held to it: when its turn has lasted that long, the command and whatever it started are ended, asked to (SIGTERM) and five seconds later made to (SIGKILL), and the queue says so where the command's errors go:

```
queued: sh -c 'sleep 30 & sleep 30; wait' has run for the 2 s it was given, and is being ended.
```

A limit of no more than the half minute that makes a command short counts as having been short, so such a command goes ahead in the same way from its first turn.
That is for the build of one file or the one test that the queue has not seen before, which would otherwise wait behind everything the first two times; and a limit of any length is for whatever might not end by itself, a test with a fault planted in it, which would otherwise hold its turn, and everyone behind it, until someone noticed.
A limit is a turn's: a command that takes no turn, started by one that is having its own or with `BN_QUEUE_OFF` set, is run as it is.
To end what the command started along with it, a command with a limit is made the leader of a group of processes of its own, unless it is one already, as it is when typed at a terminal; so Ctrl-C at a terminal does not reach a command that a script started with a limit, which ends by itself or at its limit.

One that has to wait says what it is waiting for, and `tools/queued --list` says what is running and what waits:

```
background: running: tools/fuzz.py --built --time 420 inflate, in ~/biblionaut-two, since 21:41:33, process 45394, 2 cores.
heavy: running: build/host-release/tests/draw_tests, in ~/biblionaut, since 21:43:33, process 45422, 1 core.
heavy: waiting: tools/check-tidy.sh, in ~/biblionaut, since 21:43:48, process 46558.
heavy: waiting: python3 trial.py, in ~/biblionaut-two, since 21:43:58, process 46638, 2 cores.
```

`tools/queued --watch` keeps saying it, until it is stopped with Ctrl-C.
On a terminal it draws the queues again twice a second: for each, what has a turn, with how many processors and for how long, then each that waits and for how long, with the folder of the checkout it was started in and its command; and under them what the turns that began today and are over waited.
A long path in a command is cut to its last name, and a line to the terminal's width:

```
21:44:21  the queues in ~/.cache/biblionaut/queue  (Ctrl-C to stop)

background  running  2 cores    2 min 48 s  biblionaut-two  tools/fuzz.py --built --time 420 inflate
heavy       running  1 core           47 s  biblionaut      .../draw_tests
            waiting  all cores        33 s  biblionaut      tools/check-tidy.sh
            waiting  2 cores          23 s  biblionaut-two  python3 trial.py

today, heavy: 1 turn over, which waited 0 s on average and 0 s at the most
```

Written to a file or a pipe and not a terminal, it says the same once each time something changes, under the time it changed.

A turn is locks on files in `~/.cache/biblionaut/queue`, and the command that is running holds them itself: `tools/queued` does not start the command and wait for it, it becomes it.
So a turn ends when the command ends, however that is, and with whatever the command started; one that is killed leaves nothing to clear up, and one that is killed while it waits holds nobody up.
One lock is the whole machine: a command that wants all of it has that lock to itself, and those that share have it together, each with a lock of its own for every processor it asked for.
A `tools/queued` that knows nothing of sharing, in a checkout not brought up to date, takes the one lock for itself, so it waits for those that share and they for it.
`--list` and `--watch` find out what is taken by trying the locks for a moment, so a command that finds one taken looks once more before it says that it is waiting.

Each turn is written down when it ends, a line in `turns.log` in the same folder: when it began, the queue, how many processors it had, the seconds it waited and the seconds it ran, where it was started, the command, and how many of the machine's processors were at work while it ran, with a tab between each:

```
2026-11-27 21:41:28	heavy	10	0	125	~/biblionaut	tools/linux-check.sh	1.3/10
2026-11-27 21:41:33	background	2	0	169	~/biblionaut-two	tools/fuzz.py --built --time 420 inflate	1.4/10
2026-11-27 21:43:33	heavy	1	117	50	~/biblionaut	build/host-release/tests/draw_tests	1.6/10
```

The last is an average over the turn, of how many the machine has.
It is the machine's own count of the time its processors were not idle, so it is of everything that ran then, whatever started it and wherever it ran: the other turns, what was never in a queue, and a container's work, which no count of a command's own time would have.
Set beside the processors a turn had, it says whether they were used: a turn that had all ten while two were at work could have shared.
It can say that the machine was full, and not that more was asked of it than it has.
The commands of this example did nothing but wait, so what was at work here was the rest of the machine.
A turn that was over in a second or so has nothing there, since a Mac brings that count up to date only a few times a second.
The machine's load is not what is written, though it is easier to come by: where the work is many short processes it runs far above the processors there are, and says nothing of whether they were all busy.

`tools/queued` has become the command by then, so the line is written by a process it leaves behind for that, which holds no part of the turn and is given the turn's own file when everything else has let go of it.
It opens that file before the command begins: a busy machine may give it no processor until the turn is over, and by then whatever looked at the queue has taken the file away, as it takes away any file nobody holds.
The command locks that file for itself alone, and the process that writes the line locks it along with others, as whatever only looks at it does; so the turn is over for every other command as soon as its own command and whatever that started have ended, and nothing counts it as running, nor goes ahead of what waits because of it, while it is written down.

`tools/queued COMMAND` gives any other command a turn in the same queue, and `--name` another queue, which a run on a device with one cable can use (`tools/queued --help`).
Setting `BN_QUEUE_OFF` runs a command at once and as it is, and `BN_QUEUE_CORES` says how many processors there are to share out, where that is not all the machine has.
A command is told how many its turn has, in `BN_QUEUE_TURN_CORES`, and can run that many things at once, as `tools/fuzz.py` does.
CI is not changed by any of this: each of its jobs has a machine to itself, where there is nothing to wait for.

CI gives each host build a job of its own, so that they run at the same time (but for the two for macOS on the project's own Mac, which take turns), and runs the tests one to a core, as `tools/linux-check.sh --tests` does.
A local run is much the same: the `host` and `host-release` test presets run eight tests at a time, where ctest left to itself runs one (`-j N` on the command line for another number).
On a Mac with ten cores `ctest --preset host` takes about a minute, and the same tests one at a time take six.
Run side by side, CTest starts first the tests that failed the last time and then those that took longest, by the times it keeps in the build's `Testing/Temporary/CTestCostData.txt`; with none, it starts them in the order they are declared, the end-to-end tests after every unit test, and the longest of them end the run on their own.
A local build keeps its times, and orders its tests so from its second run.
A CI job begins from a clean checkout, so each host build brings back from GitHub's cache the newest file of times it kept before its tests (`test-times-` and the system and the preset), and keeps it again after them, whether they passed or not, as it does the downloads ([CI's downloads](#cis-downloads)); deleting the caches whose names begin with `test-times-` starts the times afresh.
So that tests can run side by side, each writes only files no other test writes, in a directory or under names of its own.
A host build whose tests fail keeps, as a file of the run, the pages `e2e.DrawnPages` found drawn otherwise, with their images (`drawn-pages-` and the system and the preset, [Pages as a device draws them](drawn-pages.md)).

Fuzzing itself (`tools/fuzz.py`, [Fuzzing](fuzzing.md)) is not among them: these checks only take the targets through the inputs they have kept.
It has a workflow of its own (`.github/workflows/fuzz.yml`), for a pull request that changes a reader and for main every night, which no pull request waits for; and it is run on a developer's computer for a minute after such a change.

Two clang-tidy runs, because no single build compiles everything.
The host run sees the portable parts, the desktop port with its window, the tools and the tests, and leaves the Clang Static Analyzer out for the tests (`tests/.clang-tidy` says why).
The firmware run sees the device code under `hw/` and `app/firmware`, which nothing else checks, by translating the firmware's GCC compile commands into ones clang can use.

The Linux run is worth doing before pushing changes to how memory is handled.
Its compiler and C library catch faults the macOS build cannot see, such as a null pointer passed to `memset` with a length of zero, and under the sanitizers a finding fails the test.

On an arm64 computer, such as a Mac with Apple silicon, the Linux run leaves out one of AddressSanitizer's checks: for use of a function's stack after it has returned.
GCC's runtime for arm64 Linux is slow enough at it to turn seconds of tests into minutes (`tests/CMakeLists.txt` has the figures).
CI's Linux jobs run on x86-64, where it is not slow, and make that check.

## Two tasks at once

What two tasks share, or a task and an interrupt's handler, as the firmware's loop and a task on the other core do, or a panel's driver and the handler of its BUSY line, is tested in `thread_tests`, a test program of its own whose tests start threads: one plays each side, and they go through what they share thousands of times, by the same code the firmware uses (`hw/handoff.h`, `hw/busy_watch.h`).
Every build runs them, but a test passes there whenever the work came back right, and on a computer whose cores happened to see each other's writes in time, which is most of the time, a fault in how two tasks share memory goes unseen.
The `threads` preset builds them alone with ThreadSanitizer (`BN_THREAD_SANITIZER`), which watches every access the threads make to memory and reports two that nothing orders, a lock or an atomic's release and acquire, one of them a write: a race, which is a fault on two cores whether or not this run of the test went wrong.
A test it reports one in fails.
It cannot share a build with AddressSanitizer, so the preset is a build of its own (`build/threads`), optimised as the sanitizer's makers advise, and builds nothing but `thread_tests`; MSVC has no ThreadSanitizer, so on Windows it is run in WSL.
CI runs it in a job of its own on the project's Mac, `Threads, with ThreadSanitizer`.
A test that starts threads goes in `thread_tests` (`tests/CMakeLists.txt`), whose tests carry the label `threads`, which is how the preset picks them.

ThreadSanitizer judges only the accesses a test lets it see, and a test can hide the very race it is there to find.
A side that copies what it shares into memory it keeps, which the compiler may make one `memcpy`, was seen to hide a race that taking an ordering away made; and a side that waits on something else besides the code under test, such as a signal of the test's own, is ordered by that, and hides an ordering the code should have given.
So each side reads what it shares where it uses it, into memory made before the threads start, and goes on in every way the firmware's code does: waiting on a signal, asking the shared state, and giving up.
A new such test is tried by taking each ordering of the code under test away in turn, and each must then fail it.

## The firmware's size

The firmware's flash and RAM grow a little with many changes, and nothing would say so until something no longer fitted.
So after each firmware it builds, CI runs `tools/check-firmware-size.py`, which fails a build that takes more than the limits kept for it in `app/firmware/size-limits`.
A pull request that needs more raises a limit there, and the growth is then a line of its diff, seen in review.

It reads two of ESP-IDF's own figures, from the report that `idf.py size --format json2` writes for the build, which it has `tools/idf` make:

- `image`, the app image (ESP-IDF's total image size), which goes in the app partition of `app/firmware/partitions.csv`;
- `dram`, the RAM the image takes before anything runs (DRAM, used): code kept in RAM, and static data.
  On the ESP32-C3 code and data share that memory, and the heap is what is left of it; the ESP32-S3 has PSRAM besides, which the heap is given too.

Each build has limits of its own, named by the switches it is built with, as `tools/idf` is given them; the firmware with no switches has none named.
The script finds a build's switches in its `CMakeCache.txt`: the `BN_` settings whose value is not the default that the firmware's `CMakeLists.txt` declares, where the place of a file or a folder is never a switch.
So it is right for whichever build CI makes, and for one made by hand, in `app/firmware/build` or in a directory of its own (`tools/check-firmware-size.py build/fw-book-viewer`).
The firmware with no switches has to have a limit for each figure; a build with switches that has no limits of its own, such as a device check, has its figures printed, and passes.

A limit is the size rounded up to a whole step, and a step more: 32 KB for the image and 2 KB for RAM.
So a build has between one and two steps to grow into before its limit is raised again.
The app partition has nearly 2 MB, and a step of flash is a small part of an image; a step of RAM is under 1% of what the heap has, and the RAM a firmware takes moves little from one change to the next.
Between any two limits in the file there is a line that is not one, a blank line or a comment, and the script refuses a file without: git takes changes to two lines next to each other as one, and two pull requests raising different limits would conflict.

```
$ tools/check-firmware-size.py build/fw-book-viewer
The firmware built with -DBN_BOOK_VIEWER=ON is within its limits in app/firmware/size-limits:
  image  545071 bytes, of 589824
  dram    73509 bytes, of 75776
```

Over a limit, it fails, and gives the line that raises it; here the book viewer's image has a limit of 524288:

```
$ tools/check-firmware-size.py build/fw-book-viewer
The firmware built with -DBN_BOOK_VIEWER=ON is over its limit for image in app/firmware/size-limits:
  image  545071 bytes, over its limit of 524288 (line 24) by 20783
  dram    73509 bytes, of 75776
If the change needs more, raise the limit there, in the same pull request, so that the growth is seen in review. A limit is the size rounded up to a whole step and a step more (32768 bytes for image), on a line of its own:
  image 589824 -DBN_BOOK_VIEWER=ON
```

`--report FILE` reads a report made already, and `--limits FILE` other limits.
CTest's `e2e.CheckFirmwareSize` gives the script builds, reports and limits of the test's own making, and needs no ESP-IDF.

### What the heap gives in one piece

Within its limit, static RAM leaves the heap enough, but not in a piece of any size.
On the ESP32-C3 the heap's largest region is what static RAM leaves of the first 256 KiB of RAM, 183 KiB with the firmware's as it is, and the hardware layer takes some of that before the application starts.
What the application makes whole at start, a check or a viewer, is one block, so each has to be smaller than a block that region can still give.
`app/firmware/main/app_main.cpp` holds every class it can make so to 128 KiB (`kMostInOnePiece`) with a `static_assert`, which the firmware's own compiler works out: whichever build switch makes one, every firmware CI builds compiles the bound, so one that grows past it fails the build, and no device has to refuse it first.
A check or a viewer that needs more takes the rest from the heap in pieces of its own: the book viewer its glyphs, its setter's memory and the rest, and the import check its inflater's window and what its parser, its package reader, its table of rules and its importer work in.

## CI's Macs

The jobs for macOS, lint and two of the host builds, run on a Mac kept for the project when the repository variable `MAC_RUNNER` names it, by its label (`mini`), and on GitHub's own (`macos-latest`) when the variable is not set.
GitHub's are sometimes not to be had for long enough that a job waiting for one is cancelled, and the run fails with it.
The project's Mac takes a push to `main` and a pull request from a branch of the repository; a pull request from a fork goes to GitHub's, whatever the variable says.
The job What changed works that out, and says in its log where the Mac jobs run.

That keeps a fork off the project's Mac only while its pull request leaves `ci.yml` alone, since a pull request runs the workflow as the pull request has it.
What keeps a fork off is the repository's setting that a workflow from any outside contributor waits for approval (Settings, Actions, General), and such a run is approved only once what the pull request changes under `.github/` has been read.

The project's Mac runs one job at a time, so its jobs take turns, where GitHub's run them at once.
Each starts from a clean checkout, as on GitHub's.
Its tools (CMake, Ninja, Python 3 and the LLVM that `tools/llvm-version` names) are installed on it by whoever keeps it, and a job cannot install them: it runs as an account that cannot change Homebrew.
So a change to `tools/llvm-version` needs that LLVM installed there first, or the lint job fails, saying which is missing.

When the project's Mac is off, its jobs wait for it, for up to a day.
`gh variable delete MAC_RUNNER` sends the Mac jobs to GitHub's, and `gh variable set MAC_RUNNER --body mini` sends them back.
A run already waiting is cancelled and all its jobs run again: re-running only the failed jobs keeps the answer What changed gave the first time.

## CI's downloads

Each job that builds, in `ci.yml` and in `fuzz.yml`, first brings back the folder of downloads ([Building](building.md)) as the newest run that kept it left it, from GitHub's cache for the repository.
At its end, whether it passed or not, it keeps the folder again if it downloaded anything, under a key made of the files' own hash (`downloads-` and the system and the hash).
So a job downloads only what a change to a pinned version has added since, and a server that answers with an error now and then fails no job that has what it needs.
What a pull request's run keeps is that pull request's alone, and what a run for `main` keeps is there for every run.
The folder only grows, since a file whose version has moved on stays in it; deleting the repository's caches whose names begin with `downloads-` (`gh cache list`, `gh cache delete`) starts it afresh.

## Dependencies

Each library a build downloads is pinned in the file that fetches it, by its version and by the SHA-256 of what is downloaded, and has an entry in `THIRD_PARTY.md`.
Nothing that watches for new releases reads a pin in a CMake file, so `tools/check-deps.py` sets each beside the newest release of its project on GitHub: expat, FreeType, SDL, zlib, GoogleTest and ESP-IDF.
The one that matters most is expat, since the firmware parses every book's XML with it and its releases mend faults that a file can find.
The newest is the highest version among a project's releases that are neither drafts nor pre-releases, and not the one GitHub calls latest, since a project such as ESP-IDF makes releases of an older line after those of a newer.
It prints a line for each, and fails if any is behind; on the day this was written:

```
expat       2.10.0      2.11.0 is out: move to it in third_party/expat/CMakeLists.txt
FreeType    2.15.0      the newest
SDL         3.4.18      3.4.22 is out: move to it in third_party/sdl/CMakeLists.txt
zlib        1.3.2       1.4 is out: move to it in third_party/zlib/CMakeLists.txt
GoogleTest  1.17.0      1.18.0 is out: move to it in tests/CMakeLists.txt
ESP-IDF     6.1.1       the newest
check-deps: 4 behind; the version and its hash are moved together, with THIRD_PARTY.md's entry
```

`.github/workflows/deps.yml` runs it every day, on GitHub's own machine, in seconds, and by hand with `gh workflow run deps.yml`; a run that fails is shown in the Actions tab, and GitHub tells whoever last changed the workflow's schedule.
So a release is known about the day after it comes out, and a pin left behind fails every day until it is moved.
A pin is moved by hand, the version and its hash together, with the dependency's entry in `THIRD_PARTY.md`, and the pull request's checks are what show that the new version builds and passes.

The actions the workflows use are pinned to a commit each, with their version in a comment after it, so that a tag moved by whoever holds it changes nothing that runs here, on the project's own Mac among others.
Dependabot (`.github/dependabot.yml`) looks every week, and opens a pull request that moves them all to their newest releases, commit and comment together, when any has one; its CI runs on the project's own Mac as any pull request's does.

## On Windows

On Windows ([On Windows](building.md#on-windows)), the tests and the checks written in Python run on Windows itself, in a Native Tools Command Prompt for VS; the rest are scripts for the shells of macOS and Linux, and run in WSL, in a clone of the repository of its own that `tools/setup-ubuntu.sh` has made ready.

| Check | Where, and how |
|---|---|
| The tests, with AddressSanitizer and optimised, and the fuzz targets over the inputs kept for them | Windows: `cmake --build --preset host && ctest --preset host`, and the same with `host-release` |
| The desktop application with its window, and its end-to-end test | Windows: `cmake --preset window && cmake --build --preset window && ctest --preset window` |
| The tests that start threads, with ThreadSanitizer | WSL: `cmake --preset threads && cmake --build --preset threads && ctest --preset threads` |
| Both as CI's Linux jobs run them | WSL, where they are run directly, not in Docker: `cmake --preset host && cmake --build --preset host && ctest --preset host`, and the same with `host-release` |
| Constructs the portable parts may not use, and Markdown a sentence to a line | Either: `python tools/check-banned.py`, `python tools/check-docs.py` |
| Formatting, and clang-tidy on the host build | WSL: `tools/check-format.sh`, `tools/check-tidy.sh` |
| The firmware's build, and the three checks after it | WSL: `tools/idf build`, then `tools/check-firmware-symbols.sh`, `tools/check-firmware-tidy.py` and `tools/check-firmware-size.py` |
| Fuzzing | WSL: `tools/fuzz.py` |

A change made in one clone is checked in the other once it is a commit there ([In WSL](building.md#in-wsl)).
WSL on a computer with an ARM processor is arm64 Linux, which, as above, leaves out the one check of AddressSanitizer's that CI's Linux jobs make.
