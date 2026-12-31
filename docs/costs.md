# What the real books cost

Two of the device checks count what a device does to import a book and to lay out its chapters in pages: reads and writes of the card, the importer's steps, the pager's steps, blocks set, heads read, characters set, and more.
`tools/check-costs.py` runs those checks to make the counts for every book in `corpus/` ([Real books](real-books.md)), and compares the counts with a baseline kept in the repository, `tests/corpus-costs.txt`.
CTest runs it as `e2e.CorpusCosts`, so a change that makes a device do more work, or less, fails the tests until it rewrites the baseline; reviewers then read the baseline's diff.

## What it does

- **The device's own checks make the counts.**
  The desktop application runs the import check ([Importing books on a device](import-check.md)) over a folder that stands in for the card, with the books of `corpus/` in its books folder.
  The import check builds each book's bundle in the book viewer's folder on the card, `/.biblionaut/bundles`, and imports every chapter into it.
  The application then runs the pages check ([Timing pages on a device](pages-check.md)) over those bundles.
  The pages check lays out every chapter in pages three ways, down, up, and entered, in the made-up face on the check's page, and breaks words with the built-in table for American English.
  Both checks run the same code that a device runs, in the same way, through the same card calls.
  So the counts are the ones a device makes for the same books, except for what a device's own state decides, such as whether it has the memory to read the pictures' sizes.
- **The turns run back to back** (`BN_TURN_PAUSE_MS=0`, [Diagnostics](diagnostics.md)).
  The length of a turn decides how much of the work the checks do in that turn, and affects nothing that the checks count.
- **The script keeps only what is exact and the same in every build**: the debug build with AddressSanitizer and UndefinedBehaviorSanitizer, the optimized build, GCC's builds on Linux, and MSVC's on Windows.
  The checks use no floating point for anything they count, and nothing they count depends on the order in which the card lists its files.
  The script keeps each line in the checks' own wording, with the times removed, so that someone can find the line in a device's output.
- **The script leaves out these figures**, each for the reason given:
  - every time, and the lines that report on timing: the slowest page, how many pages took how long, and the fourth way down, which is the first with every step timed;
  - the most memory the parser used, which depends on the size of a pointer and, in a build with AddressSanitizer, on the room that its heap inside a block leaves around each allocation;
  - the memory the package reader used, which depends on the size of a pointer;
  - what a check reports about all the books together, which changes whenever any book's counts change: keeping it would make any two changes that move counts conflict;
  - where a book is on the card, its size, and its number, which have no bearing on what it costs.

For each book, the script keeps these from the import check:

- the first page of its bundle (documents, pictures, and entries of the contents, and the checksums of the package and of the EPUB's directory);
- the reads that opening the book took, and the reads, writes, and syncs that building its bundle took;
- for each chapter, its outcome, its blocks, its characters, the bytes of its segment, what the importer left out of it, and the checksum of its directory, with its drop caps and the importer's steps;
- the totals for the chapters;
- the totals for the drop caps, the steps, and the pictures;
- the reads, writes, and syncs of importing;
- the memory that the table of the book's rules and the names of its sheets used, with the rules left out;
- the bundle as the check read it back, with the reads that reading it back needed;
- the characters its chapters use, how many there are and in how many rows.

From the pages check, it keeps:

- the chapters the check laid out, with their blocks and characters;
- the reads that opening the bundle and its chapters took;
- for each of the three ways, its pages and lines with their checksum, the card's reads, what the pager did (blocks set, heads read, blocks found by the index, by a kept place, and by reading through), the characters set and shown, the bytes measured, and the pager's steps with the calls of the segment reader and of the setter in them.

## The baseline

`tests/corpus-costs.txt` begins with a line for each check that states the conditions it ran under: the memory the import check gave its parser, its table of rules, and its package reader, and the page, face, and hyphenation table the pages check used.
The books follow, in the order of their paths under `corpus/`, each after an empty line.
Each line of a book begins with the book's path, then `import:` or `pages:` for the check that reported it, and then what the check reported, in the order it reported it.
These are the first lines for *Alice's Adventures in Wonderland*, and the lines for its pages going up:

```
import: the parser has 24576 bytes, the table of rules 24576, the package reader 50576.
pages: 1760 quarter pixels wide and 760 pixels high, in the made-up face; words broken by the built-in table, 38054 bytes.
...
gutenberg/pg11-images-3.epub: import: bundle: 15 documents, 1 picture, 16 entries of the contents; package 5ff7b0c8, directory 82e8550c.
gutenberg/pg11-images-3.epub: import: opened: 7 reads of 18 KB.
gutenberg/pg11-images-3.epub: import: made: 5 reads of 13 KB, 5 writes of 20 KB, 1 sync; 1 of its pictures in the book, found in 1 pass.
gutenberg/pg11-images-3.epub: import: chapter 0: whole, 1 block, 1 character, 127 bytes, 0 left out, directory 30224873; 0 dropped, 38 steps.
gutenberg/pg11-images-3.epub: import: chapter 1: whole, 39 blocks, 1327 characters, 4411 bytes, 0 left out, directory ba86129f; 0 dropped, 43 steps.
...
gutenberg/pg11-images-3.epub: pages: up: 111 pages, 3694 lines, 0 cut short, 41 lines at the most; checksum f858ab9a.
gutenberg/pg11-images-3.epub: pages: up: 456 reads of 1818 KB.
gutenberg/pg11-images-3.epub: pages: up: 1954 blocks set, 926 heads read, 41 found by the index, 1945 by a place kept, 2 read through.
gutenberg/pg11-images-3.epub: pages: up: 406126 characters set for 177241 shown, 336618 bytes measured.
gutenberg/pg11-images-3.epub: pages: up: 400434 steps, 9063 calls of the reader and 391360 of the setter, 8381 lines taken in.
```

Each line of a book begins with the book's path, so that the line identifies its book wherever a diff shows it.
The empty line between two books is there for git.
Git treats two changes with no unchanged line between them as one conflict, so without the empty line, a change to the last line of one book and a change to the first line of the next would conflict.
With the empty line, two changes that move different books' counts merge automatically.

## When a count moves

The run prints each line that differs, the baseline's line after `-` and what the checks report now after `+`, and exits with 1.
It prints at most 60 of those lines, and then how many more differ.
For a baseline in which someone changed one count by hand:

```
The costs differ from the baseline (tests/corpus-costs.txt): - marks a line of the baseline, + a line that the checks report now.
-gutenberg/pg11-images-3.epub: pages: up: 1950 blocks set, 926 heads read, 23 found by the index, 1939 by a place kept, 2 read through.
+gutenberg/pg11-images-3.epub: pages: up: 1954 blocks set, 926 heads read, 23 found by the index, 1939 by a place kept, 2 read through.
If the change is meant to move them, rewrite the baseline in the same change: tools/check-costs.py --rewrite
```

A change that moves a count rewrites the baseline in the same change, with `tools/check-costs.py --rewrite`, and the baseline's diff shows reviewers what each book now costs.
The change must explain or fix any count that moves where nothing should have moved, or by more than it should.
When two changes both move the same book's counts and conflict in the baseline, the one merged second combines the code of both and rewrites the baseline: `--rewrite` writes the whole file, whatever the file holds, conflict markers included.

## Running it

```
tools/check-costs.py
tools/check-costs.py --rewrite
tools/check-costs.py --few --tools build/host
```

It uses the desktop application and `bn-trace` from `build/host-release` if they are built there, and otherwise from `build/host`.
`--tools` names another build, and `--app` and `--trace` each name one program.
It creates the card and the captures in a temporary folder, or in the folder that `--work` names, which it empties first.
When every line matches the baseline, it reports that and exits with 0:

```
28 books, 1570 lines, every line matches the baseline
```

`--few` puts eight of the books on the card, each chosen for something the others have less of (the script lists them), and compares their lines with their lines in the baseline:

```
8 books (--few), 279 lines, every line matches the baseline
```

The optimized build checks every book in about 12 seconds on a Mac.
The debug build with sanitizers imports a book more than ten times slower and lays out pages more than fifteen times slower: a run over all the books would take about four minutes.
So CTest runs the script with `--few` in that build, where it takes about 9 seconds, and in any other build that is not optimized.
The optimized build on each of CI's three systems holds every book to the baseline.
The script writes the baseline from every book, and `--rewrite` rejects `--few`.

## What it does not cover

- **Pages in real faces.**
  The pages check lays out text in the made-up face, which needs no fonts image, and no device check counts the work of laying out text in an image's faces.
  `bn-pages` lays out a book in an image's faces ([A chapter in pages](pages.md)), but it reads each block a second time for the text it prints, so its counts would differ from a device's.
- **What only a device decides**: times, the memory left on its heap, and anything that depends on the size of a pointer.
- **Drawing**: drawing a page, reading, scaling, and keeping the pictures, and what the panel does.
- **Books outside `corpus/`.**
  The checks themselves read any other folder of books, in the desktop application or on a device, and report the same kinds of figures for each book.
