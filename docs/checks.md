# Checks

## Run checks locally

Run commands from the repository root.
After you change a document or a comment in a header, run `tools/check-docs.py` without arguments, so that it checks the whole repository.
For code changes, start with the [host build](building.md#host-build).
Configure the matching preset once before using a build command below, for example `cmake --preset host` or `cmake --preset host-release`.

| Check | Command |
|---|---|
| Host tests with sanitizers and [the standard library's checks](#the-standard-librarys-checks) ([Windows differences](building.md#on-windows)) | `cmake --build --preset host && ctest --preset host` |
| The same tests in the optimized build, without sanitizers | `cmake --build --preset host-release && ctest --preset host-release` |
| Both builds as CI's Linux jobs build them: GCC 15 on Ubuntu, in Docker | `tools/linux-check.sh` (`--tests`, or arguments for `ctest`, also runs their tests) |
| The fuzz targets, run over the inputs kept for them | Part of each of the three above; `ctest --preset host -R '^fuzz'` runs them alone |
| The cost of importing the books in `corpus/` and laying them out in pages, compared with the baseline | Part of each of the three above (`e2e.CorpusCosts`); `tools/check-costs.py --rewrite` rewrites the baseline when a change moves a count ([What the real books cost](costs.md)) |
| A handful of pages of the books in `corpus/`, and the reader's screens, drawn as on a device, compared with the baseline | Part of each of the three above (`e2e.DrawnPages`); `tools/check-drawn-pages.py --rewrite` rewrites it when a change draws one differently ([Drawn pages and screens](drawn-pages.md)) |
| The desktop application with its window, and its end-to-end test (CI runs it on macOS, Linux, and Windows) | `cmake --preset window && cmake --build --preset window && ctest --preset window` |
| The tests that start threads, with ThreadSanitizer ([Two tasks at once](#two-tasks-at-once)) | `cmake --preset threads && cmake --build --preset threads && ctest --preset threads` |
| Formatting | `tools/check-format.sh` (`--fix` rewrites files) |
| [Hardware includes](#hardware-includes) | `python3 tools/check-hardware.py` |
| Constructs the portable parts may not use ([Banned constructs](#banned-constructs)) | `tools/check-banned.py` |
| [Documents and header comments](#documents-and-header-comments) | `tools/check-docs.py` (`--fix` puts each sentence on its own line) |
| clang-tidy (rules in `.clang-tidy`) on everything the host build compiles, and the includes that a header does not use | `tools/check-tidy.sh` |
| clang-tidy on what the firmware build compiles: the device code, and the portable parts as built for the device | `tools/check-firmware-tidy.py` (after a firmware build) |
| Firmware builds | `tools/idf build` |
| [FatFS directory writes](storage.md#creating-and-growing-directories) stay within a cluster and fall back when memory is scarce, and the card's driver recovers when the card [rejects a write](storage.md#writes-that-the-card-rejects) | `tools/check-fatfs.py` (after a firmware build) |
| The portable parts (`core`, `epub`, `draw`, `layout`), and the project's own code in `third_party` that they use, call nothing that can throw ([Banned constructs](#banned-constructs)) | `tools/check-firmware-symbols.sh` (after a firmware build) |
| The firmware's app image, and the RAM it uses, stay within the limits set for each build ([The firmware's size](#the-firmwares-size)) | `tools/check-firmware-size.py` (after a firmware build) |

## How CI runs the checks

CI (`.github/workflows/ci.yml`) runs all checks on every push to `main` and whenever GitHub's merge queue requests checks for a merge group.
Each group runs on its own temporary commit, which combines the pull request with the latest `main` and any changes ahead of it in the queue.
The queue waits for `CI passed` on that commit, even for a pull request that changed only documents.
For pull requests, the **What changed** job queries GitHub for the changed paths and checks both names of each renamed file.
If every path is a Markdown file, a `.png` file under `docs/images/`, or `docs/size-exceptions`, CI runs the **Documents** job (`tools/check-docs.py`) and skips lint, builds, and tests.
Any other path triggers the full suite.
A pull request needs one check to pass before it can be merged: `CI passed`.
That is the last job; it waits for all the others, and fails if any of them failed, was canceled, or was skipped for any reason other than a documents-only pull request.
So a change can add, rename, or skip a job without changing the rules for `main`.
A new job goes in the `needs` of `CI passed`; otherwise nothing waits for it.
Every job of every workflow has a limit (`timeout-minutes`), several times as long as the job takes, so a job that hangs ends at its limit and not at GitHub's six hours.
A new job states its own limit.
A new run of a pull request cancels the pull request's run that is still in progress.
Closing or merging a pull request starts a run in which GitHub skips every job, so that run only cancels the run in progress.
So the project's Mac ([CI's Macs](#cis-macs)) does not run jobs for a pull request that has already merged.
A push to `main` does not cancel `main`'s run in progress, so every run that starts on `main` ends in a result, and the new run waits for it.
GitHub keeps at most one run waiting, and cancels it before it starts when a newer push arrives, so the run that waits is always for `main`'s newest commit.
When a push to `main` makes an open pull request conflict, `.github/workflows/conflicts.yml` cancels that pull request's runs that have not finished ([Pull requests that conflict with main](#pull-requests-that-conflict-with-main)).

CI builds each board's firmware with no build switch and with the book viewer.
Every book viewer uses the [built-in files](fonts.md#built-in-font-partition).
CI also builds the T5 and Metalio E-Ink 4 Plus viewers with both worker clients.

- `X4 and X3`: the firmware for the X4 and the X3, with no build switch.
- `X4 and X3, book viewer`: the same with the book viewer (`tools/idf -DBN_BOOK_VIEWER=ON build`).
  This builds the firmware for reading books on those devices.
- `T5`: the firmware for the T5 (`tools/idf --board t5 build`, [Other boards](building.md#other-boards)).
- `PaperS3`: the firmware for the PaperS3 (`tools/idf --board papers3 build`).
- `Metalio E-Ink 4 Plus`: the firmware for the Metalio E-Ink 4 Plus (`tools/idf --board metalio4plus build`).
- `Eegoread A4`: the firmware for the Eegoread A4 and A4 Lite (`tools/idf --board eegoreada4 build`).
- `Metalio E-Ink 4`: the firmware for the Metalio E-Ink 4 (`tools/idf --board metalio4 build`).
- `T5, book viewer`, `PaperS3, book viewer`, `Metalio E-Ink 4 Plus, book viewer`, `Eegoread A4, book viewer`, and `Metalio E-Ink 4, book viewer`: the same five boards with `-DBN_BOOK_VIEWER=ON`.
  The T5's, the PaperS3's, and the Metalio E-Ink 4 Plus's also have the switch that makes the firmware drive the panel (`-DBN_T5_PANEL=ON`, `-DBN_PAPERS3_PANEL=ON`, and `-DBN_METALIO4PLUS_PANEL=ON`), so CI compiles and links those display drivers too.

- `T5, book viewer with jobs` and `Metalio E-Ink 4 Plus, book viewer with jobs` also enable `-DBN_PICTURE_JOBS=ON -DBN_IMPORT_JOBS=ON`.
  They check the shared worker and both clients on the S3 and S31 and use separate compiler caches and size limits.

Each job tests the patched FatFS and the card's driver on the host, checks the symbols, code, and size of the build listed above, and reports the size in its summary.
Both Eegoread jobs assemble the [touch controller program](eegoreada4.md#touch) from source and verify its hash before linking it into the firmware.
The firmware job is a matrix of these fourteen builds.
Adding an entry lets CI check another build switch ([Building](building.md)) or another board.
Each entry needs [limits for its size](#the-firmwares-size).

The formatting check and both clang-tidy runs need the LLVM major version named in `tools/llvm-version`.
On macOS, install it with `brew install llvm@<version>`; on Ubuntu 26.04, including in WSL, `tools/setup-ubuntu.sh` installs it.
Whoever maintains the project's own Mac installs LLVM there by hand before `tools/llvm-version` changes ([CI's Macs](#cis-macs)).

## Documents and header comments

`tools/check-docs.py` checks every Markdown file and every C++ header that git tracks.
[CLAUDE.md](../CLAUDE.md#writing) has the rules for writing the text itself.

**One sentence per line.**
Git merges line by line, so two people can change different sentences of a paragraph without a conflict.
A table row is always one line, so the script also rejects long rows.
A row may have `MOST_IN_A_ROW` characters, not counting the addresses of links.

**Links.**
Every link must lead to a file that exists.
If the link names a section, that section must exist too.
The script does not open web addresses, because a site that is down would fail an unrelated pull request.
It cannot check a section that a code comment names, because the comment contains no link.

**Length.**
Text tends to grow, because adding a sentence is easier than rewriting a passage.
So the script limits the words in a document (`MOST_WORDS`) and the lines in a header's comment (`MOST_COMMENT_LINES`).
When a file is over its limit, shorten it.
If it must be longer, add it to `docs/size-exceptions`, where reviewers see the change.
Remove a file from the list when you shorten it to fit its limit.
The script fails until you do.

All documents share one limit, and all header comments share another, so the script does not notice when a file on the list grows.
A limit for each file, as each [firmware](#the-firmwares-size) has, would catch that growth, but pull requests that raised the same limit would conflict.

**Lists of documents.**
`docs/README.md` and the table after "Where to start:" in `CLAUDE.md` must each name every document in `docs/`, so that developers can find a new one.

If you name files on the command line, the script checks only those files, and not whether these lists or `docs/size-exceptions` are up to date.
`e2e.CheckDocs` tests the script.

## Hardware includes

`python3 tools/check-hardware.py` checks the literal includes in the project's sources, including branches of the preprocessor that the host build skips.
The reader and the other portable libraries reach hardware through `core`.
The application and public hardware headers can include only the public interface of `hw`.
A new port directory is private by default.
Shared drivers in `esp32`, `panel`, `parts`, and `s3panel` can serve multiple ports.
Only port selection and the desktop profile table can include `devices.h`, which names individual configurations.
Tests exercise private implementations, and the host tools use a short list of desktop simulation and file headers.

The check prints one line with the number of files that it read when it passes, and otherwise one line for each include, with its file and line, and exits with 1.
It exits with 2 when a part has no source files, which means that it was given the wrong folder or that the part has moved.
`e2e.CheckHardware` checks the rule against examples of allowed and rejected includes, and against trees that lack a part.

## Banned constructs

`tools/check-banned.py` reads every source file of the portable parts (`core`, `epub`, `draw`, `layout`) as text and rejects what those parts must not use ([Architecture](architecture.md)):

- the standard types and functions that allocate from the general heap: `std::string`, `std::vector`, `std::function`, `std::shared_ptr`, `std::make_unique`, `std::map`, `std::set`, `std::list`, `std::deque` and the other node containers, `std::any`, `std::regex`, `std::to_string`, `std::stoi`, and `std::format`;
- the standard algorithms that allocate a buffer from the general heap: `std::stable_sort`, `std::stable_partition`, and `std::inplace_merge`, and their `std::ranges` forms;
- the general heap itself: `new`, `new (std::nothrow)`, `delete`, calls of `operator new` and `operator delete`, `malloc`, `free`, and the rest of the C library's allocator;
- iostreams, `std::print`, and C stdio streams such as `printf` and `FILE*`;
- `.value()`, `std::visit`, and `std::get` in a file that names `std::variant`, each of which aborts where it would throw;
- `using namespace std`, which lets code name any of these without the `std::` that the check looks for.

It holds two folders of `third_party` to the same rules: `third_party/unicode` and `third_party/hyph-en-us`, whose sources are this project's own and run on the device.

Placement new into memory that the caller provides passes, and so does `snprintf` into a caller's buffer.
The check recognizes placement new by the type that follows the parentheses, `new (at) T`.
It rejects `new (T)`, where the parentheses hold the type, and `new (std::align_val_t{64}) T`, where they hold an alignment, because both allocate.
`core/src/runtime`, which defines `operator new` and `operator delete` for every build, may call the C library's allocator, and nothing else on the list.
The check ignores comments and string literals, so both may name anything.

The check matches text, not types.
It does not see a banned type behind an alias or a `using std::...` declaration from another file, or a banned call that a macro makes.
The firmware's symbols check (`tools/check-firmware-symbols.sh`), which reads what the compiler produced, finds a call into exception support whatever the source looks like.
It reads the libraries that a firmware build made of the same parts and the same two folders, and it fails when the build has no library for one of them, because nothing in that part would then be checked.
CTest's `e2e.CheckFirmwareSymbols` runs it on builds that the test writes, with a stand-in for `nm`.

The check prints one line when it passes, and otherwise one line for each construct, with its file and line, and exits with 1.
It exits with 2 when a part, or one of the two folders, has no source files, which means that it was given the wrong folder or that the sources have moved.
The findings below are from a file that the check's own test writes (`e2e.CheckBanned`).

```
$ tools/check-banned.py
183 files checked, no banned constructs.
```

```
epub/src/banned.cpp:7: std::string allocates from the general heap; use an arena or a fixed-capacity container
...
epub/src/banned.cpp:42: using namespace std hides the names this check looks for; write std:: before each
```

## The standard library's checks

Every build that has a sanitizer or the fuzzing engine also turns on the standard library's own checks: the `host`, `window`, `threads`, `fuzz`, and `fuzz-noasan` presets, with any compiler but MSVC (the root `CMakeLists.txt`).
With them, the library stops the program when code:

- indexes a `std::array`, a `std::span`, or a `std::string_view` past its end;
- makes a span longer than its memory, with `first`, `last`, or `subspan`;
- reads an empty `std::optional`, or the value of a `std::expected` that holds an error, with `*` or `->`.

No sanitizer reports the second or the third.
AddressSanitizer reports the first only when the access leaves the whole object, so it does not see a write past an array into the next member of the same class.
The library prints the condition that failed and aborts, which fails the test.
LLVM's library prints, for example, `libc++ Hardening assertion __n < _Size failed: out-of-bounds access in std::array<T, N>`, and GCC's `Assertion 'this->_M_is_engaged()' failed.`

The build defines a setting for each library, and each library ignores the other's.
LLVM's library reads `_LIBCPP_HARDENING_MODE`, which the build sets to the library's debug mode: the lighter modes stop the program without a message.
GCC's library reads `_GLIBCXX_ASSERTIONS`.
From GCC 15, that library makes these checks by itself in a build that is not optimized, as `host` is.
With GCC's library, the definition therefore changes only the optimized builds: `threads` and the two fuzz builds.
The optimized build (`host-release`), the clang-tidy build, and the firmware have no such checks, so only the tests and the fuzz targets of the builds above find these mistakes.
With Apple's clang, the test programs of the `host` preset use about 7% more processor time with the checks than without (measured on the desktop).

`tests/unit/core/library_checks_test.cpp` makes each mistake and expects the library's report.
It fails where a sanitizer stops the program instead, and in a build whose library ignores the setting; a build without the checks compiles nothing from it.

## The Linux check

`tools/linux-check.sh` makes CI's two Linux builds, and runs no tests in them unless its arguments request them.
The builds, which compile the tests too, show what GCC 15 and libstdc++ reject and Apple's clang and libc++ accept.
Examples are a header that one library includes by itself and the other does not, a line that GCC parses as a function declaration, and a struct initialized with some of its members named and not the rest.
The tests find what only GCC's sanitizers or the Linux C library catch, such as a null pointer passed to `fwrite`.
CI's Linux jobs run the tests on every pull request; locally, `tools/linux-check.sh --tests` runs them, as do arguments for `ctest` (`-R PATTERN`).
A pattern that matches no test fails the run, as it does with a test preset.
On a Mac with ten processors the tests take about two and a half minutes.
That is as long as the two builds take the first time in a checkout; after that, when only what changed is rebuilt, the tests take nearly all of a run.
The run uses the whole machine for all of that time.

The Linux check keeps its two builds in Docker volumes, so only the first run builds everything.
The check names the volumes for the checkout's directory (`biblionaut-linux-build` and `biblionaut-linux-build-release` for a checkout in `biblionaut`), and each run prints their names.
Remove them with `docker volume rm` when you no longer need a checkout.
Each checkout has its own volumes because a build is valid only for the tree it was built from.
Ninja rebuilds what is older than its source.
A file that one checkout last changed a week ago is older than what another checkout built yesterday, so with that other checkout's build, ninja would rebuild nothing, and the tests that ran would be the other checkout's.
So a volume also records which checkout it was built from, and the check empties it before it uses it for any other checkout.

The Linux check is worth running before you push changes to how memory is handled.
Its compiler and C library catch faults that the macOS build cannot see, such as a null pointer passed to `memset` with a length of zero, and under the sanitizers a finding fails the test.

On an arm64 computer, such as a Mac with Apple silicon, the Linux check makes GCC builds on arm64 Linux, while CI's Linux jobs run on x86-64.

## The queue for heavy checks

Four checks use every processor for minutes: the Linux check, the two clang-tidy runs, and fuzzing (`tools/fuzz.py`).
When two of them start together from two checkouts of the repository on one machine, each takes twice as long, and when several people or programs work on one machine, that happens all the time.
So each of the four waits for its turn before it starts.
`tools/queued` grants the machine to one command at a time, in the order the commands arrived, whichever checkout each was started from.
`tools/linux-check.sh`, `tools/check-tidy.sh`, `tools/check-firmware-tidy.py`, and `tools/fuzz.py` all run through it.

A command that uses only a few processors does not need the machine to itself.
It states how many it uses, `tools/queued --cores 2 COMMAND`, and shares the machine with other commands that state theirs, as long as their total is no more than the machine has.
A command that states nothing receives the whole machine.
Commands still start in the order they arrived: nothing begins until everything that arrived before it has begun.
So small commands that arrive later do not keep a command that wants the whole machine waiting; they wait behind it even when processors are free.

A command that is in no hurry and is not being timed holds the others up for no reason.
For example, a few minutes of fuzzing on two processors keeps whatever wants the whole machine waiting, and everything behind that.
Run such a command in the background: `tools/queued --background COMMAND`.
It takes its turn in a separate queue, `background`, which nothing in the other queue waits for, and it runs at the lowest priority the machine has.
On a Mac that is the priority that confines a process to the efficiency cores (`taskpolicy -b`), and the background queue has as many processors to share out as there are efficiency cores.
Elsewhere it is `nice`'s lowest priority, and the queue has a quarter of the processors, at least one.
On any machine, `BN_QUEUE_BACKGROUND_CORES` sets another number of processors for the background queue.
`--cores` means the same there as anywhere else.
The cost is that the command does much less work per minute, about a ninth as much on a Mac whose other cores are busy, and it reads and writes files slowly, so give it more minutes or less to do.
With every processor busy, a Mac may give it no processor time for minutes on end.
When `BN_QUEUE_KEEP_PRIORITY` is set to any value, a background command runs at the priority it was started at, still in the background queue.
The queue's own test sets it where the test waits for such commands to begin and end and does not check their priority.
`tools/fuzz.py` takes two turns: one with the whole machine to build its targets, which is soon over, and then one in the background for its runs, with one processor for each of the runs it makes at the same time.

There is one exception to the order.
Most commands that the queue runs finish in seconds, such as a build of the file just changed.
In strict order, these commands would do most of the waiting, behind something that takes a quarter of an hour and whatever is waiting for that to finish.
So a command that has been short does not wait behind long ones.
While something that is not short is running, a short command starts as soon as a processor is free, with at most as many free processors as it requested, and `--list` and `--watch` mark it `brief`.
A command has been short if its last three recorded turns (the same words in the same folder) each ran for under half a minute; it needs at least two recorded turns.
`BN_QUEUE_BRIEF` sets another number of seconds, and with 0 no command counts as short.
This holds up the commands that arrived first only while the long command runs: once only short commands are running, no more short commands start until the commands that arrived first have started.

A command can state the longest it will take, `tools/queued --limit 20 COMMAND`, and the queue enforces that limit.
When its turn has lasted that long, the queue ends the command and everything it started.
It first requests that they stop (SIGTERM), and five seconds later forces them to stop (SIGKILL), and it reports this on the command's standard error:

```
queued: sh -c 'sleep 30 & sleep 30; wait' has run for its limit of 2 s; the queue is ending it.
```

A limit of half a minute or less, the time that makes a command short, counts as having been short, so such a command goes ahead in the same way from its first turn.
That is meant for a build of one file, or a single test, that the queue has not seen before, which would otherwise wait behind everything the first two times.
A limit of any length is meant for whatever might not end by itself, such as a test with a fault planted in it, which would otherwise hold its turn, and everyone behind it, until someone notices.
A limit belongs to a turn: a command that takes no turn runs directly, with no limit.
A command takes no turn when a command that already has its own turn started it, or when `BN_QUEUE_OFF` is set.
To end what the command started along with it, the queue makes a command with a limit the leader of a new process group, unless it already leads one, as it is when someone types it at a terminal.
So Ctrl-C at a terminal does not reach a command that a script started with a limit; that command ends by itself or at its limit.

A command that has to wait prints what it is waiting for, and `tools/queued --list` prints what is running and what is waiting:

```
background: running: tools/fuzz.py --built --time 420 inflate, in ~/biblionaut-two, since 21:41:33, process 45394, 2 cores.
heavy: running: build/host-release/tests/draw_tests, in ~/biblionaut, since 21:43:33, process 45422, 1 core.
heavy: waiting: tools/check-tidy.sh, in ~/biblionaut, since 21:43:48, process 46558.
heavy: waiting: python3 trial.py, in ~/biblionaut-two, since 21:43:58, process 46638, 2 cores.
```

`tools/queued --watch` keeps printing the same until you stop it with Ctrl-C.
On a terminal it redraws the queues twice a second.
For each queue it shows what has a turn, with how many processors and for how long, then each command that is waiting and for how long, each with the folder of the checkout it was started in and its command.
Under the queues, for the turns that began today and have ended, it shows how long they waited.
It shortens a long path in a command to its last component, and cuts a line to the terminal's width:

```
21:44:21  the queues in ~/.cache/biblionaut/queue  (Ctrl-C to stop)

background  running  2 cores    2 min 48 s  biblionaut-two  tools/fuzz.py --built --time 420 inflate
heavy       running  1 core           47 s  biblionaut      .../draw_tests
            waiting  all cores        33 s  biblionaut      tools/check-tidy.sh
            waiting  2 cores          23 s  biblionaut-two  python3 trial.py

today, heavy: 1 turn over, which waited 0 s on average and 0 s at the most
```

When its output goes to a file or a pipe rather than a terminal, it prints the same information once each time something changes, under the time of the change.

A turn is a set of locks on files in `~/.cache/biblionaut/queue`, and the running command holds them itself: `tools/queued` does not start the command and wait for it, it becomes the command.
So a turn ends when the command and whatever it started have ended, however they end.
A command that is killed leaves nothing to clean up, and one that is killed while it waits holds nobody up.
One lock stands for the whole machine.
A command that wants the whole machine holds that lock exclusively; commands that share the machine hold it together, and each also holds one lock for each processor it requested.
An older `tools/queued` that does not support sharing, in a checkout that has not been updated, acquires that one lock exclusively, so it waits for the commands that share, and they wait for it.
`--list` and `--watch` find out which locks are held by trying each lock for a moment, so a command that finds a lock held tries once more before it reports that it is waiting.

When each turn ends, the queue records it as a line in `turns.log` in the same folder, with these fields separated by tabs: when the turn began, the queue, how many processors it had, the seconds it waited, the seconds it ran, where it was started, the command, and how many of the machine's processors were busy while it ran:

```
2026-11-27 21:41:28	heavy	10	0	125	~/biblionaut	tools/linux-check.sh	1.3/10
2026-11-27 21:41:33	background	2	0	169	~/biblionaut-two	tools/fuzz.py --built --time 420 inflate	1.4/10
2026-11-27 21:43:33	heavy	1	117	50	~/biblionaut	build/host-release/tests/draw_tests	1.6/10
```

The last field is an average over the turn, out of the number of processors the machine has.
It comes from the machine's own count of the time its processors were not idle.
So it covers everything that ran during the turn, whatever started it and wherever it ran: the other turns, work that no queue ran, and a container's work, which no count of a command's own time would include.
Compared with the processors a turn had, it shows whether they were used: a turn that had all ten while two were busy could have shared.
It can show that the machine was full, but not that its work requested more processors than it has.
The commands in this example did nothing but wait, so the busy processors here were running the rest of the machine's work.
A turn that ends within a second or so has nothing in that field, since a Mac updates that count only a few times a second.
The log does not record the machine's load, though the load is easier to obtain: when the work is many short processes, the load runs far above the number of processors, and shows nothing about whether they were all busy.

By the time the turn ends, `tools/queued` has become the command, so a separate process that `tools/queued` leaves behind for this purpose writes the line.
That process holds no part of the turn, and acquires the lock on the turn's own file once everything else has released it.
It opens that file before the command begins.
A busy machine may give it no processor time until the turn is over, and by then anything that looked at the queue would have deleted the file, as it deletes any file that nobody holds.
The command locks that file exclusively, and the process that writes the line locks it shared, as anything that only looks at the file does.
So for every other command, the turn is over as soon as its own command and whatever that command started have ended.
While that process writes the line, nothing counts the turn as running, and nothing goes ahead of waiting commands because of it.

The log does not grow without end.
The process that leaves it longer than 4 MiB replaces it with its newest lines, 2 MiB of them, which is some thousands of turns.
It writes those lines to a new file and renames that file to `turns.log`, so whatever reads the log finds all of the old file or all of the new one, and a program that follows the log starts again when the file is another one or shorter.
`--watch` reads the log once and after that only what has been added to it, until the day changes or the log is replaced.
A process holds the lock on `turns.log.writing` while it adds its line and while it shortens the log, so no line is lost.
An older `tools/queued`, in a checkout that has not been updated, does not take that lock, and can lose the line of a turn that ends in the milliseconds the replacement takes.

`tools/queued COMMAND` gives any other command a turn in the same queue, and `--name` chooses another queue, which a run on a device with one cable can use (`tools/queued --help`).
Setting `BN_QUEUE_OFF` runs a command immediately and unchanged, and `BN_QUEUE_CORES` sets how many processors there are to share out, where that is fewer than the machine has.
The queue passes a command the number of processors its turn has, in `BN_QUEUE_TURN_CORES`, and the command can run that many things at once, as `tools/fuzz.py` does: it builds with that many processors and makes no more runs at once.
None of this changes CI: each CI job has a machine to itself, with nothing to wait for.

## Tests in parallel

CI runs each host build in its own job, so that the builds run at the same time, except the two macOS builds on the project's own Mac, which take turns.
It runs the tests one per core, as `tools/linux-check.sh --tests` does.
The optimized Mac job enables `BN_SHAPING_CHECK` for the larger memory profile.
The Linux sanitizer job also sets `BN_COMPACT_BOOK_FONTS=ON` for the limits used without PSRAM.
Both run the [shaping check](fonts.md#embedded-fonts-in-the-book-viewer) and the embedded font tests through CTest.
A local run is much the same: the `host` and `host-release` test presets run as many tests at a time as the machine has processors, where ctest by default runs one.
`-j N` on the command line, or `CTEST_PARALLEL_LEVEL` in the environment, sets another number.
On a Mac with ten cores, `ctest --preset host` takes about a minute, and the same tests run one at a time take six.
When it runs tests in parallel, CTest first starts the tests that failed last time, and then those that took longest, using the times it keeps in the build's `Testing/Temporary/CTestCostData.txt`.
Without recorded times, it starts the tests in the order they are declared, with the end-to-end tests after every unit test, and the longest of those run alone at the end of the run.
A local build keeps its times, and orders its tests this way from its second run.
A CI job starts from a clean checkout.
So before its tests, each host build restores from GitHub's cache the newest times file it saved (`test-times-` and the system and the preset), and saves it again after them, whether they passed or not, as it does the downloads ([CI's downloads](#cis-downloads)).
Deleting the caches whose names begin with `test-times-` starts the times afresh.
So that tests can run side by side, each test writes only files that no other test writes, in its own directory or under its own names.
When a host build's tests fail, the job uploads the pages that `e2e.DrawnPages` found drawn differently, with their images, as an artifact of the run (`drawn-pages-` and the system and the preset, [Drawn pages and screens](drawn-pages.md)).

## Fuzzing

Fuzzing itself (`tools/fuzz.py`, [Fuzzing](fuzzing.md)) is not among these checks: they only run the fuzz targets over the inputs kept for them.
Fuzzing has its own workflow (`.github/workflows/fuzz.yml`), which runs for a pull request that changes a reader and for main every night, and which no pull request waits for.
A developer also runs it on their own computer for a minute after such a change.

## Two clang-tidy runs

There are two clang-tidy runs because no single build compiles everything.
The host run covers the portable parts, the desktop port with its window, the tools, and the tests, and it leaves out the Clang Static Analyzer for the tests (`tests/.clang-tidy` explains why).
The firmware run covers the device code under `hw/` and `app/firmware`, which nothing else checks, by translating the firmware's GCC compile commands into ones clang can use.

The firmware run examines what one build compiles: the code of that build's board, which is why CI runs the check on a build for each board.
CI examines the shared portable parts in one build per chip.
The other builds use `--device-only`, which rejects any unshared project definition in the skipped sources.
Viewer builds also check `tools/font` with the portable rules because the test-pattern firmware omits those sources.
Some files of `app/firmware/main` are only in a build with a switch that CI does not build ([Building](building.md)).
The script also examines the clock, crash, partition, window, and gray checks, the book tour's commands, and the responsiveness measurements in every build.
For the responsiveness test the script removes the live and scripted readers’ card path overrides.
Every viewer job checks `font_stream.cpp` and `reader_fonts.cpp`.
The firmware symbol check also verifies that the ordinary reader executable links FreeType, HarfBuzz, and SheenBidi.
The script names the files it did not examine, including the FreeType checks absent from the current build.
The scripted trials still need their own builds.
So after a change to that code, build the firmware with the switch, and run the script on that build.
CTest's `e2e.CheckFirmwareTidy` checks which files the script examines and names, with stand-ins for the compiler and clang-tidy.

Both runs report an include that its file does not use (`misc-include-cleaner`), so that includes do not accumulate as code moves between files.
The check examines the file that is compiled, and not the headers that the file includes.
So `tools/check-header-includes.py` has clang-tidy read each header as a file of its own, with the options of a source file that includes it, and `tools/check-tidy.sh` runs it after its build.
It checks every header that a source file of the build reads, and names the folders of the headers that it does not check: those of the device code, which only the firmware build compiles.
A header is read alone, so the script also reports a header that does not compile unless another is included before it.
On the `host` or `window` preset's build, once built, `tools/check-header-includes.py build/host` (or `build/window`) runs the same check in about 20 seconds.
The builds of the other presets, apart from `tidy`, write no compile commands, which the script needs.
The firmware run leaves device code out of this check, because device code is compiled for five boards and under build switches that CI does not build, and an include that only another of those builds needs reads as unused.
It does not report an include that a file lacks, because that half of the check requires a direct include for every name of the standard library.
A file that needs an include although it names nothing from it marks the line `// IWYU pragma: keep`, with the reason: `<new>` for placement new, and a header that only defines macros that later includes name.

## The panels' drivers

`panel_tests` compiles the drivers that switch a panel's high voltages as the firmware does, and runs them on the desktop: the T5's, the PaperS3's, the Metalio E-Ink 4 Plus's, the Eegoread A4's, and the X3's, the driver that the last two share, and the refresh task that the first three share.
It also runs the T5's first light and the Metalio's measurement of VCOM.
It compiles the code that finds the PaperS3 (`hw/papers3/board.cpp`), and checks that it takes the panel's power down in order as it finds the board and in a crash.
`panel_tests` also compiles the PaperS3's power port, and checks that it holds the power-off line through light sleep, when it measures USB power and what it answers after a measurement that fails, and the pulses that switch the board off.
It compiles the power ports and front lights of the T5 and the Metalio E-Ink 4 Plus too, and checks that the light goes on while the chip sleeps, and that it leaves nothing on in sleep once it is off.
It compiles what puts the E-Ink 4 Plus's touch controller into hibernation and resets it, and checks how long a reset lasts, wherever it falls between two ticks, and that a wake does not wait for the controller.
It compiles the power ports of the Eegoread A4 and the Metalio E-Ink 4, and checks that neither sleeps lightly once it begins to switch its board off.
It checks when a board that Power has started [switches off again](power.md#holding-power-to-start), and that the Eegoread A4's panel stays as it is until then.
It also checks that the Metalio E-Ink 4's port confirms that the device is on its battery only when the gauge has just answered.
It compiles the driver of the BQ27220 battery gauge and the X3's power port, and checks each value that the driver reads, and that it reports no current or charge when one of the values is missing.
It runs the Eegoread A4's input over a model of its touch controller, and checks that a finger wakes the chip from light sleep, reaches the application, and keeps the chip awake until it lifts.
Small headers stand in for the parts of ESP-IDF that these drivers call (`tests/support/panel_idf/`).
Behind them is a model of a clock, pins, buses, and tasks (`idf_model.h`), and each test puts a model of the panel's power chip or controller behind that.
Time in the model is a number, and one task runs at a time until it waits, so every run goes the same way, and the tests show nothing about two cores.
They show the order of what a driver sends and what it does when a part does not answer, and not what the parts then do.
They are a separate test program because the stand-ins define functions that the desktop port defines as well.
No firmware is built with MSVC, so MSVC does not build them.

## The inputs, and sleep on the Metalio E-Ink 4 Plus

`port_tests` compiles the inputs of the Metalio E-Ink 4 Plus, the PaperS3, and the T5, and the power port of the Metalio E-Ink 4 Plus, as the firmware compiles them, and runs them on the desktop.
It also compiles the code with which the Metalio E-Ink 4 finds its board and sets its expander as it starts (`hw/metalio4/board.cpp`), and checks that both succeed when the I2C bus loses a transfer or a part holds the data line low.
Small headers stand in for the parts of ESP-IDF that this code calls (`tests/support/port_idf/`).
Behind them is a model of a board: the parts on its I2C bus, its pins, its timers, and its clock (`port_model.h`).
A test makes a part stop answering, or start late, and checks what the port or the input then does.
On a device, a wake from sleep restarts the chip, so the tests of the Metalio E-Ink 4 Plus's sleep are GoogleTest death tests: the restart ends the program, and the test reads what led to it.
The firmware looks for its board once in a run, so each test of the E-Ink 4's start is a death test too.
The model runs the timers in the test's own thread, so it shows nothing about two cores.
These tests are a separate program because the stand-ins define functions that the desktop port defines as well.
No firmware is built with MSVC, so MSVC does not build them.

## Two tasks at once

`thread_tests` tests code that two tasks share, or that a task shares with an interrupt handler.
Examples are the firmware's loop and a task on the other core, a panel's driver and the handler of its BUSY line, and the tasks that record traces or update metrics while the loop sends them out.
`thread_tests` is a separate test program whose tests start threads.
One thread plays each task or interrupt handler, and the threads exercise what they share thousands of times, using the same code the firmware uses (`core/job_worker.h`, `core/handoff.h`, `hw/busy_watch.h`, `hw/light_level.h`, `hw/power_on_hold.h`, `hw/task_numbers.h`, `hw/touch_gate.h`, `core/trace.h`, `core/metrics.h`, `checks/timed_input.h`).
The same test program drives the desktop worker through picture dithering and [XML read-ahead](book-importer.md#parsing-chapter-text-on-the-second-core).
Every build runs these tests, but in an ordinary build a test passes whenever the work comes back right.
On a computer whose cores happen to see each other's writes in time, which is most of the time, a fault in how two tasks share memory goes unnoticed.
The `threads` preset builds these tests alone with ThreadSanitizer (`BN_THREAD_SANITIZER`).
ThreadSanitizer watches every memory access the threads make, and reports two accesses that nothing orders (neither a lock nor an atomic's release and acquire) when one of them is a write.
That is a race, which is a fault on two cores whether or not a given run of the test goes wrong.
A test in which ThreadSanitizer reports a race fails.
ThreadSanitizer cannot share a build with AddressSanitizer, so the preset has its own build (`build/threads`), optimized as ThreadSanitizer's authors advise, and it builds nothing but `thread_tests`.
MSVC has no ThreadSanitizer, so on Windows the preset runs in WSL.
CI runs it in its own macOS job, `Threads, with ThreadSanitizer`.
The job configures `cmake --preset threads -DBN_TRACE_LEVEL=3` to exercise publication of worker timestamps too.
The XML tests submit picture and parser batches to the same desktop worker in both orders.
They check the output of local fallback, including a bad checksum, and cancel either client while the other still owns its data.
A test that starts threads goes in `thread_tests` (`tests/CMakeLists.txt`), whose tests carry the label `threads`; the preset selects tests by that label.

ThreadSanitizer judges only the accesses a test lets it see, and a test can hide the very race it is meant to find.
On Apple's systems, ThreadSanitizer by default ignores a copy that the compiler turns into a single `memcpy`, such as the copy of a whole struct, and so misses a race on what it copies.
`tests/support/thread_sanitizer_options.cpp` switches that off for `thread_tests`.
A side that waits on something other than the code under test, such as a signal that only the test uses, is ordered by that, and hides an ordering missing from the code.
So each side reads the shared data where it uses it, into memory that the test sets up before the threads start, and proceeds in every way the firmware's code does: waiting on a signal, querying the shared state, and giving up.
Try a new test of this kind by removing each ordering in the code under test, one at a time; the test must fail after each removal.

The exception is an ordering between atomics with no other memory behind it, as in a gauge, whose values are all atomics.
ThreadSanitizer reports races only on memory that is not atomic, so removing such an ordering creates no race for it to report.
The test then sees the fault only if the processor reorders the accesses while the test runs, which a test cannot count on.
Check such an ordering by reading the code.

CTest runs tests side by side, and a busy computer can run some of a test's threads to the end before it runs another thread at all.
A test that checks what one thread sees while the others work would then check nothing.
So in such a test, the other threads wait for that thread at intervals until it has made a whole pass through its loop (`tests/support/thread_progress.h`).
The wait uses a relaxed atomic, which orders no memory access, so it hides no race from ThreadSanitizer.

## The firmware's size

The firmware's flash and RAM grow a little with many changes, and nothing would report the growth until something no longer fit.
So after each firmware build, CI runs `tools/check-firmware-size.py`, which fails a build that uses more than the limits set for it in `app/firmware/size-limits`.
A pull request that needs more raises a limit there, so the growth appears as a line of its diff, for review.

The script reads two of ESP-IDF's own figures from the report that `idf.py size --format json2` writes for the build, which the script runs `tools/idf` to produce:

- `image`, the app image (ESP-IDF's total image size), which goes in the app partition of `app/firmware/partitions.csv`;
- `dram`, the RAM the image uses before anything runs (DRAM, used): code kept in RAM, and static data.
  On the ESP32-C3, code and data share that memory, and the heap is what is left of it; the ESP32-S3 also has PSRAM, which the heap uses as well.
  On the ESP32-S3, the instruction cache is 16 KB larger than ESP-IDF's default (`app/firmware/sdkconfig.defaults.esp32s3`) and takes that from the memory for code kept in RAM, so 16 KB more of that code counts in `dram`.

Each build has its own limits, and the line of each limit names the build by the build switches it is built with, written as they are passed to `tools/idf`.
The limits of the firmware with no switches name no switch.
The script finds a build's switches in its `CMakeCache.txt`: the `BN_` settings whose value differs from the default that the firmware's `CMakeLists.txt` declares.
A setting that holds the path of a file or a folder is never a switch.
So the script works for whichever build CI makes, and for one built by hand, in `app/firmware/build` or in its own directory (`tools/check-firmware-size.py build/fw-book-viewer`).
The firmware with no switches must have a limit for each figure.
For a build with switches that has no limits in the file, such as a device check, the script prints its figures, and the build passes.
With `--require-limits`, such a build fails, and so does one that has a limit for only one of the figures.
CI passes that option for every build of its matrix, so each of them needs its limits in the file.
Without it, renaming a switch, changing a setting's default, or misspelling a limit's switch would turn the check off for a build and fail nothing.

A limit is the size rounded up to a whole step, plus one more step: 32 KB for the image and 2 KB for RAM.
So a build has between one and two steps of room to grow before a change has to raise its limit again.
The app partition has nearly 2 MB, and a step of flash is a small part of an image.
A step of RAM is under 1% of the heap, and the RAM a firmware uses changes little from one change to the next.
Between any two limits in the file there must be a line that is not a limit, a blank line or a comment, and the script rejects a file without one.
Git treats changes to two adjacent lines as one change, so two pull requests that raise different limits would conflict.

```
$ tools/check-firmware-size.py build/fw-book-viewer
The firmware built with -DBN_BOOK_VIEWER=ON is within its limits in app/firmware/size-limits:
  image  545071 bytes, of 589824
  dram    73509 bytes, of 75776
```

When a build is over a limit, the script fails and prints the line that raises the limit.
Here the book viewer's image has a limit of 524288:

```
$ tools/check-firmware-size.py build/fw-book-viewer
The firmware built with -DBN_BOOK_VIEWER=ON is over its limit for image in app/firmware/size-limits:
  image  545071 bytes, over its limit of 524288 (line 24) by 20783
  dram    73509 bytes, of 75776
If the change needs more, raise the limit there, in the same pull request, so that reviewers see the growth. A limit is the size rounded up to a whole step, plus one more step (32768 bytes for image), on a line of its own:
  image 589824 -DBN_BOOK_VIEWER=ON
```

`--report FILE` reads an existing report, and `--limits FILE` reads other limits.
CTest's `e2e.CheckFirmwareSize` passes the script builds, reports, and limits that the test makes itself, and needs no ESP-IDF.

### The size of a class or a file's code

`tools/measure-size.py` measures one class, or the code of one source file, as the device has them.
It uses the firmware's own compiler and options, because the desktop is 64-bit and the devices are 32-bit.
Use it for any size that a document states for the device.

```
$ tools/measure-size.py core::SlotFile layout::LineBreaker::Node core/src/slot_file.cpp
core::SlotFile: 644 bytes, aligned to 4 (core/include/core/slot_file.h)
layout::LineBreaker::Node: 32 bytes, aligned to 4 (layout/include/layout/line_breaker.h)
core/src/slot_file.cpp:
  flash 958 bytes: 928 of code, 30 of constants
  RAM   0 bytes
```

It needs a firmware build that has been configured, not one that has been built: `tools/idf reconfigure` is enough.
It compiles what it measures itself, from the sources as they are now, so after a change it needs no new build.
`--build app/firmware/build-t5` measures for another board.

- **A type** is named from its namespace inside `bn`, and may be a type inside a class, private or not.
  The script finds the header that defines it.
  `--in FILE` names the file instead, for a type that a `.cpp` file defines or one that is not the project's own.
- **A source file's** flash is its code and its constants, with the initial values of its variables and any code that it runs from RAM, which count as RAM too.
  This is the file as compiled, before the firmware is linked.
  The linker leaves out what nothing uses, shortens some instructions, and keeps one copy of an inline function that several files hold, so the file usually adds less to the firmware than the script prints.
  To learn what a change adds to the whole image, compare the figures of `tools/check-firmware-size.py` for two builds.

CTest's `e2e.MeasureSize` runs the script with stand-ins for the compiler and needs no ESP-IDF.
CI runs the script itself after each firmware it builds, so with the compiler of each kind of processor.

### The largest block the heap can allocate

Within its limit, static RAM leaves the heap enough memory, but not as a single block of any size.
On the ESP32-C3 the heap's largest region is what static RAM leaves of the first 256 KiB of RAM, 183 KiB with the firmware's static RAM as it is now, and the hardware layer allocates some of that before the application starts.
The function that sets up a check or a viewer (`checks/setup.h`, `app/viewers.h`) allocates it whole at start, as one block, so each must fit in a block that region can still provide.
`app/firmware/main/app_main.cpp` limits every class that those functions allocate this way to 128 KiB (`kMostInOnePiece`) with a `static_assert`, which the firmware's own compiler evaluates.
Every firmware that CI builds compiles the bound, whichever build switch creates the class, so a class that grows past it fails the build before any device has to reject it.
A check or a viewer that needs more allocates the rest from the heap in separate blocks.
The book viewer allocates its glyphs, its paragraph setter's memory, and the rest this way.
The import check allocates its inflater's window and the working memory of its parser, its package reader, its table of rules, and its importer.

## CI's Macs

The job **What changed** selects and logs the runner for lint, both macOS host builds and the threads job.
For pull requests from branches of this repository, the repository variable `MAC_RUNNER` names the project's Mac by its label (`mini`).
If the variable is unset, those jobs run on GitHub's Macs (`macos-latest`).
Pushes to `main` always use GitHub's Macs to leave the project's Mac free for the next pull request.
Pull requests from forks and merge groups also use GitHub's Macs because they may include changes from forks.

That keeps a fork off the project's Mac only while its pull request leaves `ci.yml` unchanged, since a pull request runs its own version of the workflow.
The repository's setting that makes a workflow from any outside contributor wait for approval (Settings, Actions, General) keeps a fork off the project's Mac until someone approves the run.
Approve such a run only after reading what the pull request changes under `.github/`.

The project's Mac runs one job at a time, while GitHub can run the four jobs in parallel when runners are available.
Each job starts from a clean checkout, as on GitHub's runners.
Whoever maintains the Mac installs its tools (CMake, Ninja, Python 3, and the LLVM that `tools/llvm-version` names), and a job cannot install them, because it runs as an account that cannot change Homebrew.
So a change to `tools/llvm-version` needs that LLVM installed there first, or the lint job fails and reports which one is missing.

GitHub's runners are sometimes unavailable for long enough that a job waiting for one is canceled, and the run fails with it.
When the project's Mac is off, its jobs wait for it for up to a day.
`gh variable delete MAC_RUNNER` sends same-repository pull requests to GitHub's Macs, and `gh variable set MAC_RUNNER --body mini` sends them back.
Cancel a run that is already waiting and run all its jobs again: re-running only the failed jobs keeps the decision that What changed made the first time.

## Pull requests that conflict with main

A pull request's run tests the merge of the pull request into `main` as `main` was when the run started.
When a push to `main` makes the pull request conflict, GitHub tells that run nothing, and the run would go on to the end, on the project's Mac among other runners, although the pull request cannot merge until someone pushes to it again.
While a pull request conflicts, a push to it starts no run, so only a run that started before the conflict goes on.
On every push to `main`, `.github/workflows/conflicts.yml` runs `tools/stop-conflicting-runs.py` on GitHub's own runner.
The script cancels every unfinished run of each open pull request into `main` that conflicts with it, of `ci.yml`, `fuzz.yml`, or any other workflow.
GitHub works out whether a pull request conflicts only when something asks (the pull request's page, `gh`, the API), and answers that it does not know until it has.
So the script asks about every open pull request, then asks again every six seconds about each one that GitHub has not answered, for at most 20 rounds, about two minutes.
It leaves alone a pull request that GitHub has still not answered then.
It counts a pull request as merging cleanly only when GitHub's test merge of it is with `main`'s newest commit, because just after a push, GitHub can still give the answer it worked out for the older `main`.
A canceled run makes the pull request's `CI passed` fail, but the pull request cannot merge anyway, and the push that resolves the conflict starts a new run.
Only a push to `main` or a person starts the workflow, never a pull request, so no code from a pull request runs with the workflow's permission to cancel runs.
A newer push to `main` cancels the workflow's run in progress, and the newer run asks about every pull request again.

The script prints a line for each open pull request, and fails only when a request to GitHub fails.
`--dry-run` reports what it would cancel and cancels nothing.
The script needs a token, which `gh auth token` prints:

```
GH_TOKEN=$(gh auth token) tools/stop-conflicting-runs.py --dry-run
```

This is the output of one run:

```
#508: merges cleanly with main at c8436440.
```

`gh workflow run conflicts.yml` runs the workflow on demand.

## CI's compiler cache

The host, window, threads, and firmware builds in `ci.yml` use `ccache` (see [Building](building.md#reusing-compiled-files)).
The lint job still checks every source file, and every build runs its usual tests and checks.
On the project's Mac, the account that maintains Homebrew can install `ccache` once with `brew install ccache`.
All presets on that runner share a 20 GB cache in `~/Library/Caches/biblionaut/ccache` across clean checkouts.
If the program is missing, the build continues without caching.

On GitHub's runners, each preset or board configuration saves under a distinct key so parallel jobs cannot overwrite one another.
A job looks for today's snapshot, then the newest one for that configuration on the same system and processor architecture.
If neither exists, `host` and `window` can start with one another's debug objects.
Firmware jobs try the other configuration for the same board, then any board with the same chip.
Each job restores at most one snapshot, and `ccache` checks the compiler, flags, and inputs of each compilation before reusing it.
The limits are 512 MB per host preset and 192 MB per firmware configuration.

Pushes to `main` refresh the snapshots at most once per UTC day.
When no snapshot for that exact configuration exists, a pull request from this repository can save one for its own reruns, even before the change reaches `main`.
Forks and merge groups restore snapshots only.

### Measuring the compiler cache

1. Open a pull request from a branch in this repository and let CI finish.
2. In Actions, rerun all jobs on that same commit, or run `gh run rerun RUN_ID`.
3. Compare each build's `ccache` section in the two job summaries.
   Check which snapshot it started with, how many compiler calls were cacheable, and how many hit.
   Compare the total time including restore and save with a similar uncached run.
   A snapshot match alone does not show that any object was reused.
4. Push a small change to one source file and check that the affected builds compile it while reusing unchanged objects.
   Check the tests and compare time waiting for a runner separately from time spent building.

## Firmware image trial

The firmware jobs in `ci.yml` still install their tools on Ubuntu and restore `.esp` from the Actions cache.
The separate `firmware-image.yml` workflow measures whether a fresh runner can start faster by pulling an image with those tools already installed.
The Dockerfile runs the same `tools/setup-idf.sh` as a developer and reads `tools/llvm-version`.
It keeps the SDK under `/opt/biblionaut` so the Python environment stays at its installation path.
The image contains the toolchain and no application sources.

### Testing locally

Use a clean clone because the check copies the checkout into a disposable container.
From the repository root, after committing the changes, run these commands with Docker running.

```sh
docker build --platform linux/amd64 -f tools/firmware-ci.Dockerfile -t firmware-tools:trial tools
trial="$(mktemp -d)"
git clone --depth 1 "file://$PWD" "$trial/checkout"
tools/queued docker run --rm --platform linux/amd64 -v "$trial/checkout:/checkout:ro" \
  firmware-tools:trial /checkout/tools/check-firmware-image.sh eegoreada4
```

The script also accepts `x4` and `metalio4plus`.
A mismatch between the checkout and the image's installer or LLVM pin stops the check before building.
The checkout is mounted read-only and the container discards the build on exit.
On an Apple silicon Mac, emulation affects the timings, so measure speed on GitHub’s x86-64 runners.

### Measuring a cold pull

A pull request changing the image inputs builds the image and checks the Eegoread A4, which exercises the SPARC assembler as well as the device compiler.
It publishes nothing.
After merging, run `gh workflow run firmware-image.yml --ref main` to build, check, and publish a trial under `ghcr.io/OWNER/biblionaut-ci-firmware:trial`.
The workflow needs permission to write GitHub Packages.
To also refresh it when its inputs change on main and every Monday, set the repository variable `PUBLISH_FIRMWARE_IMAGE` to `true`.
Leave it unset for manual publication only.

Three fresh runners pull the published digest, one for the X4 and X3 pair, one for the Eegoread A4, and one for the Metalio E-Ink 4 Plus.
Each runs the corresponding default build and its FatFS, exception, clang-tidy, and size checks.
The job summary gives pull time and total time including the build and checks, alongside the corresponding successful `ci.yml` job for the same commit on main when available.
A missing or unfinished baseline leaves just the trial measurements.
Rerun just the benchmark jobs to sample more runners with the same digest.
The summary subtracts the cold pull time, including registry login, from the existing setup time.
A negative saving means the runner took longer to fetch the image.
The baseline adds the durations of the firmware prerequisite, SDK restore and installation, assembler, and clang-tidy installation steps.
Compare the totals from setup through the last size check as well, excluding queue time and the project downloads common to both.
The trial starts with an empty compiler cache.
If the existing job reuses compiled objects, compare the setup times separately and treat the totals as different workloads.
Check the typical and slow runs and the reported image sizes before switching the firmware jobs.

## CI's downloads

Each job that builds, in `ci.yml` and in `fuzz.yml`, first restores the folder of downloads ([Building](building.md)) from GitHub's cache for the repository, as the newest run that saved it left it.
At its end, whether it passed or not, the job saves the folder again if it downloaded anything, under a key made from the hash of the files (`downloads-` and the system and the hash).
So a job downloads only what a change to a pinned version has added since, and a server that now and then answers with an error fails no job that already has what it needs.
What a pull request's run saves is available only to that pull request, and what a run for `main` saves is available to every run.
The folder only grows, since a file whose version has been superseded stays in it; deleting the repository's caches whose names begin with `downloads-` (`gh cache list`, `gh cache delete`) starts it afresh.

## Dependencies

Each library a build downloads is pinned in the file that fetches it, by its version and by the SHA-256 of the download, and has an entry in `THIRD_PARTY.md`.
ESP-IDF, which `tools/setup-idf.sh` clones, is pinned by its release and by the commit that the release's tag named when the pin was made.
A tag can be moved to another commit, so the script checks the commit of what it cloned before it fetches the submodules or runs anything from the clone, and installs nothing from any other commit.
CTest's `e2e.SetupIdf` runs the script against a repository that the test makes in place of ESP-IDF's.
FreeType's pin is in `third_party/freetype/version.cmake`, which the host tools, book viewer and render checks all read.
`tools/check-deps.py` compares the pins for expat, FreeType, SDL, zlib, GoogleTest, ESP-IDF, Windows ccache, and the GSLX680 touch program with their newest releases on GitHub.
The one that matters most is expat, since the firmware parses every book's XML with it, and its releases fix faults that a file can trigger.
The newest release is the highest version among a project's releases that are neither drafts nor pre-releases.
It is not the one GitHub calls latest, because a project such as ESP-IDF publishes releases of an older line after those of a newer one.
The script prints a line for each dependency, and fails if any is behind.
This is the output of one run:

```
expat       2.10.0      2.11.0 is available: update the pin in third_party/expat/CMakeLists.txt
FreeType    2.15.0      up to date
SDL         3.4.18      3.4.22 is available: update the pin in third_party/sdl/CMakeLists.txt
zlib        1.3.2       1.4 is available: update the pin in third_party/zlib/CMakeLists.txt
GoogleTest  1.17.0      1.18.0 is available: update the pin in tests/CMakeLists.txt
ESP-IDF     6.1.1       up to date
check-deps: 4 dependencies have a newer release; update each pin's version and hash together, and its dependency's entry in THIRD_PARTY.md
```

`.github/workflows/deps.yml` runs it every day on GitHub's own runners, in seconds, and on demand with `gh workflow run deps.yml`.
A failed run appears in the Actions tab, and GitHub notifies whoever last changed the workflow's schedule.
So the project learns of a release the day after it comes out, and a pin left behind fails every day until it is moved.
Move a pin by hand, the version and its hash together, and update the dependency's entry in `THIRD_PARTY.md`; the pull request's checks show that the new version builds and passes.
For ESP-IDF, the hash is the commit (`IDF_COMMIT`), and the script's own comment gives the command that prints it for a release.
For [Eegoread touch](eegoreada4.md#touch), check both the source archive and the packed program against the release hashes in `app/firmware/gslx680.cmake`.

The workflows pin each action they use to a commit, with its version in a comment after it, so that a tag moved by whoever controls it changes nothing that runs here, including on the project's own Mac.
Dependabot (`.github/dependabot.yml`) checks every week, and when any action has a newer release, it opens a pull request that moves them all to their newest releases, commit and comment together.
The macOS jobs for that pull request follow the same [runner selection](#cis-macs) as other pull requests from branches of this repository.

## On Windows

On Windows ([On Windows](building.md#on-windows)), the tests and the checks written in Python run on Windows itself, in a Native Tools Command Prompt for VS.
The rest are scripts for the macOS and Linux shells, and run in WSL, in a separate clone of the repository that `tools/setup-ubuntu.sh` has prepared.

| Check | Where, and how |
|---|---|
| The tests, with AddressSanitizer and optimized, and the fuzz targets over the inputs kept for them | Windows: `cmake --build --preset host && ctest --preset host`, and the same with `host-release` |
| The desktop application with its window, and its end-to-end test | Windows: `cmake --preset window && cmake --build --preset window && ctest --preset window` |
| The tests that start threads, with ThreadSanitizer | WSL: `cmake --preset threads && cmake --build --preset threads && ctest --preset threads` |
| Both builds as CI's Linux jobs run them | WSL, where they run directly, not in Docker: `cmake --preset host && cmake --build --preset host && ctest --preset host`, and the same with `host-release` |
| Constructs the portable parts may not use, and the checks of the documents | Either: `python tools/check-banned.py`, `python tools/check-docs.py` |
| Formatting, and clang-tidy on the host build | WSL: `tools/check-format.sh`, `tools/check-tidy.sh` |
| The firmware build and its checks | WSL: `tools/idf build`, then `tools/check-fatfs.py`, `tools/check-firmware-symbols.sh`, `tools/check-firmware-tidy.py`, and `tools/check-firmware-size.py` |
| Fuzzing | WSL: `tools/fuzz.py` |

To check a change in the other clone, commit it in the clone where you made it and bring the commit across ([In WSL](building.md#in-wsl)).
WSL on a computer with an ARM processor is arm64 Linux, while CI's Linux jobs run on x86-64.
