# What the real books cost

What a device does to import a book and to set its chapters in pages is counted by two of the device checks: reads and writes of the card, the importer's steps, the pager's steps, blocks set, heads read, characters set, and more.
`tools/check-costs.py` has those counts made for every book in `corpus/` ([Real books](real-books.md)), and sets them beside a baseline kept in the repository, `tests/corpus-costs.txt`.
CTest runs it as `e2e.CorpusCosts`, so a change that makes a device do more work, or less, fails the tests until the baseline is written again, and the baseline's diff is then what review reads.

## What it does

- **The device's own checks make the counts.**
  The desktop application runs the import check ([Importing books on a device](import-check.md)) over a folder that stands for the card, with the books of `corpus/` in its books folder: it makes each book's bundle in the card's `/pages` and imports every chapter into it.
  Then it runs the pages check ([Timing pages on a device](pages-check.md)) over those bundles: every chapter set in pages, down, up and entered, in the made-up face on the check's page, with words broken by the table for American English that is built in.
  Both are the code a device runs, run as a device runs it, through the same calls of the card; so the counts are those a device makes of the same books, but for what a device's own state decides, such as whether it had the memory to read the pictures' sizes.
- **The turns come one after another** (`BN_TURN_PAUSE_MS=0`, [Diagnostics](diagnostics.md)).
  How long a turn is decides how much of the work is done in it, and nothing that is counted.
- **What is kept is what is exact, and the same in every build**: the debug build with AddressSanitizer and UndefinedBehaviorSanitizer, the optimised build, GCC's builds on Linux, and MSVC's on Windows.
  Nothing the checks count is worked out with floating point, and nothing goes by the order the card lists its files in.
  It is kept in the checks' own words, with the times taken out, so that a line can be found in what a device said.
- **What is left out**, and why:
  - every time, and what is chosen by time: the page that took longest, how many pages took how long, and the fourth way down, which is the first with every step timed;
  - the most memory the parser used, which goes by the size of a pointer, and in a build with AddressSanitizer by the room its heap inside a block leaves round each piece; and the memory the package reader took, which goes by the size of a pointer;
  - what a check says of all the books together, which every book's counts move: it would make any two changes that move counts conflict;
  - where a book is on the card, its size and its number, which say nothing of what it costs.

Of each book it keeps, from the import check: the first page of its bundle (documents, pictures and entries of the contents, and the checksums of the package and of the EPUB's directory); the reads that opening it took, and the reads, writes and syncs that making its bundle took; each chapter, what became of it, its blocks, characters, the bytes of its segment, what was left out of it and the checksum of its directory, with its dropped capitals and the importer's steps; the chapters together; the dropped capitals, the steps and the pictures together; the reads, writes and syncs of importing; the table of the book's rules and the names of its sheets; the bundle as it was read back, with the reads that took; and the characters its chapters use, how many and in how many rows.
From the pages check: the chapters it set, with their blocks and characters; the reads that opening the bundle and its chapters took; and each of the three ways, its pages and lines with their checksum, the card's reads, what the pager did (blocks set, heads read, blocks found by the index, by a place kept and read through), the characters set and shown and the bytes measured, and the steps of the pager with the calls of the reader and of the setter in them.

## The baseline

`tests/corpus-costs.txt` begins with what the books were imported with and set by, a line for each check.
Then come the books, in the order of their places under `corpus/`, each after an empty line.
Each line of a book begins with its place, then `import:` or `pages:` for the check that said it, and then what it said, in the order it said it.
These are the first lines of *Alice's Adventures in Wonderland*, and the lines of its pages going up:

```
import: the parser has 24576 bytes, the table of rules 24576, the package reader 24576.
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

A book's lines begin with its place so that each line says whose it is wherever a diff shows it.
The empty line between two books is there for git: it takes two changes with no unchanged line between them for one conflict, so without it a change to the last line of one book and a change to the first of the next would conflict.
With it, two changes that move different books' counts merge by themselves.

## When a count moves

The run prints each line that differs, the baseline's after `-` and what the checks come to now after `+`, and ends with 1.
For a baseline in which one count was changed by hand:

```
The costs are not the baseline's (tests/corpus-costs.txt): - is the baseline, + what the checks come to now.
-gutenberg/pg11-images-3.epub: pages: up: 1950 blocks set, 922 heads read, 41 found by the index, 1945 by a place kept, 2 read through.
+gutenberg/pg11-images-3.epub: pages: up: 1954 blocks set, 926 heads read, 41 found by the index, 1945 by a place kept, 2 read through.
If the change is meant to move them, rewrite the baseline in the same change: tools/check-costs.py --rewrite
```

A change that moves a count rewrites the baseline in the same change, with `tools/check-costs.py --rewrite`, and the baseline's diff shows review what each book now costs.
A count that moves where nothing should have, or by more than it should, is the change's to explain or to mend.
Where two changes that both move the same book's counts conflict in the baseline, whichever is merged second takes the code of both and rewrites the baseline: `--rewrite` writes the whole file, whatever is in it, conflict markers and all.

## Running it

```
tools/check-costs.py
tools/check-costs.py --rewrite
tools/check-costs.py --few --tools build/host
```

It takes the desktop application and `bn-trace` from `build/host-release` if they are built there, or else from `build/host`; `--tools` names another build, and `--app` and `--trace` each program.
It makes the card and the captures in a temporary folder, or in the one `--work` names.
When every line is the baseline's it says so and ends with 0:

```
28 books, 1570 lines, every one the baseline's
```

`--few` puts eight of the books on the card, each for something the others have less of (they are listed in the script), and sets their lines beside theirs in the baseline:

```
8 books (--few), 279 lines, every one the baseline's
```

The optimised build goes through every book in about 12 seconds on a Mac.
The debug build with sanitizers imports a book more than ten times slower and sets pages more than fifteen times slower, which comes to some four minutes for every book; so CTest has it take `--few` there, as in any build that is not optimised, in about 9 seconds, and the optimised build on each of CI's three systems holds every book to the baseline.
The baseline is written from every book, and `--rewrite` refuses `--few`.

## What it does not cover

- **Pages in real faces.**
  The pages check sets text in the made-up face, which no fonts image is needed for, and no device check counts what setting text in an image's faces does.
  `bn-pages` sets a book in an image's faces ([A chapter in pages](pages.md)), but reads each block a second time for the text it prints, so what it would count is not what a device does.
- **What only a device decides**: times, the memory left on its heap, and anything that goes by the size of a pointer.
- **Drawing**: a page drawn, the pictures read, scaled and kept, and what the panel does.
- **Books outside `corpus/`.**
  The checks themselves go through any other folder of books, in the desktop application or on a device, and say the same of each.
