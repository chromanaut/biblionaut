# What the real books cost

Two of the device checks count the work that a device does for a book: the [import check](import-check.md) for importing it, and the [pages check](pages-check.md) for laying out its chapters in pages.
They count reads and writes of the card, steps of the importer and of the pager, blocks, and characters, among others.
`tools/check-costs.py` runs both checks on the desktop over the books in `corpus/` ([Real books](real-books.md)), and compares the counts with the baseline in `tests/corpus-costs.txt`.

CTest runs the script as `e2e.CorpusCosts`.
A change that makes a device do more or less work for these books therefore fails the tests until you rewrite the baseline, and the baseline's diff shows reviewers what the change costs.

## Where the counts come from

The script copies the books into a folder that represents the card, and runs the desktop application over it twice:

1. The import check builds a bundle for each book, and imports every chapter into it.
2. The pages check lays out every chapter of those bundles in pages, in three ways: down, up, and entered.
   It uses a made-up face, and hyphenates with the built-in table for American English.

Both checks run the code that a device runs, so they count what a device counts for the same books, unless the device has too little free memory for some of the work.

The script sets `BN_TURN_PAUSE_MS=0`, so that the application's loop does not pause between turns ([Diagnostics](diagnostics.md)).
The length of a turn does not affect any count.

## What the script compares

The script keeps the figures that are exact and the same in every build, with or without sanitizers, from Clang, GCC, and MSVC.
It removes the times from a line, and otherwise keeps the check's own wording, so that you can find the line in a device's log.

It leaves out these figures:

- The times, and the lines that only report times.
- The most memory that the parser used.
  It depends on the size of a pointer and, with AddressSanitizer, on the space that the parser's heap leaves around each allocation.
- The memory that the package reader used, which depends on the size of a pointer.
- The figures for all the books together.
  They change whenever the counts of any book change, so any two changes that move counts would conflict.
- The size of a book's file, and its number in the check's list, which do not affect the cost.

If a check logs a line about a book in a form that the script does not recognize, the run fails.
Add the form to `IMPORT_LINES` or `PAGES_LINES` in the script when you add a line to a check.

## The baseline

`tests/corpus-costs.txt` begins with the conditions of each check.
For the import check, these are the memory of the parser, of the table of rules, and of the package reader.
For the pages check, they are the page, the face, and the hyphenation table.
The books follow, sorted by path.
Each line has the book's path, the check, and what the check reported:

```
import: the parser has 24576 bytes, the table of rules 24576, the package reader 50704.
pages: 1760 quarter pixels wide and 760 pixels high, in the made-up face; words broken by the built-in table, 38054 bytes.
...
gutenberg/pg11-images-3.epub: import: bundle: 15 documents, 1 picture, 16 entries of the contents; package 5ff7b0c8, directory 82e8550c.
gutenberg/pg11-images-3.epub: import: opened: 7 reads of 18 KB.
gutenberg/pg11-images-3.epub: import: made: 7 reads of 18 KB, 5 writes of 20 KB, 1 sync; 1 of its pictures in the book, found in 1 pass.
gutenberg/pg11-images-3.epub: import: chapter 0: whole, 1 block, 1 character, 131 bytes, 0 left out, directory 34ae8edd; 0 dropped, 41 steps.
...
gutenberg/pg11-images-3.epub: pages: up: 111 pages, 3720 lines, 0 cut short, 41 lines at the most; checksum 86d5ee24.
gutenberg/pg11-images-3.epub: pages: up: 420 reads of 1678 KB.
gutenberg/pg11-images-3.epub: pages: up: 1985 blocks set, 927 heads read, 23 found by the index, 1966 by a place kept, 2 read through.
gutenberg/pg11-images-3.epub: pages: up: 414947 characters set for 178604 shown, 343915 bytes measured.
gutenberg/pg11-images-3.epub: pages: up: 408966 steps, 9209 calls of the reader and 399733 of the setter, 8567 lines taken in.
...
```

The path at the start of each line identifies the book in a diff.
The empty line between two books prevents merge conflicts: git treats two changes as one conflict if no unchanged line separates them.

## When a count moves

The run prints the lines that differ, at most `MOST_SHOWN` of them, and exits with 1.
This is the output for a baseline in which someone changed one count by hand:

```
The costs differ from the baseline (tests/corpus-costs.txt): - marks a line of the baseline, + a line that the checks report now.
-gutenberg/pg11-images-3.epub: pages: up: 1950 blocks set, 926 heads read, 23 found by the index, 1939 by a place kept, 2 read through.
+gutenberg/pg11-images-3.epub: pages: up: 1954 blocks set, 926 heads read, 23 found by the index, 1939 by a place kept, 2 read through.
If the change is meant to move them, rewrite the baseline in the same change: tools/check-costs.py --rewrite
```

Explain or fix each count that should not have moved, or that moved by more than you expect.
Then rewrite the baseline in the same change.

If two changes conflict in the baseline, merge the code of both, and run `--rewrite`.
It replaces the whole file, conflict markers included.

## Running it

```
tools/check-costs.py
tools/check-costs.py --rewrite
tools/check-costs.py --few --tools build/host
```

The script uses the desktop application and `bn-trace` from `build/host-release` if they are there, and otherwise from `build/host`.
`--tools` names another build, and `--app` and `--trace` each name one program.
Build `host-release` again before you rewrite the baseline, because the script does not notice that its programs are older than the sources.

When every line matches, the script prints this and exits with 0:

```
28 books, 1570 lines, every line matches the baseline
```

The optimized build takes seconds for all the books, and the debug build with sanitizers would take minutes.
CTest therefore passes `--few` in a build that has sanitizers or is not optimized.
With `--few`, the script compares only the books in its list `FEW`, each of which has more of some feature than the others have.
The baseline always covers every book, so the script rejects `--rewrite` with `--few`.

## What it does not cover

- **Real faces.**
  The pages check uses a made-up face, which needs no fonts image, and no device check counts the work of laying out text in real faces.
  `bn-pages` can lay out a book in the faces of an image ([A chapter in pages](pages.md)), but it reads each block a second time for the text that it prints, so its counts would differ from a device's.
- **Times and free memory.**
  Only a device shows how long the work takes, and how much memory is free on its heap.
- **Drawing.**
  The counts do not cover drawing a page, decoding or storing a picture, or refreshing the panel.
- **Other books.**
  Run the two checks over another folder of books, on the desktop or on a device, to get the same figures for them.
