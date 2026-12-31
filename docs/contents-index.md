# The index of the contents

`epub::ContentsIndex` (`epub/contents_index.h`) reads any entry of the table of contents that a [bundle](bundle.md) holds, by its number.
`reader::MenuContents` uses it to list the open book's contents in the book viewer's menu, a page of items at a time ([The contents in the book's menu](menu-contents.md)).

## What it does

- **It reads every entry once, and keeps where some of them begin.**
  The entries in a bundle's contents table differ in length and follow one another, and nothing in the table states where each one begins.
  So finding an entry means reading the starts of the entries before it.
  The index does that once, and keeps where at most 128 entries begin (`kPositions`), evenly apart: every entry of a table of up to 128, every eighth of a table of 1,000.
- **`Read()` returns an entry**: its depth, the document it points into, and where in the table the id that it points to and its label are.
  It starts from the nearest position kept before the entry, or from the entry after the last one it read, where that is nearer.
  So it reads the starts of at most `MostEntriesFor()` entries, which is 1 for a table of up to 128 and 8 for a table of 1,000.
  It keeps the last entry that it read, so reading the same entry again reads nothing from the card, and reading entries in order reads each of them once.
- **`ReadLabel()` and `ReadId()` read an entry's two texts**, as much of each as the caller's memory holds.
- **`Nearest()` is the entry nearest to the start of a document** that the caller names when it begins the index.
  It is the first entry that points into the document.
  Where no entry does, it is the last of those that point into the latest document before it, and where there is none of those either, the first entry.

## A step at a time

`Begin()` starts the index, and the caller then calls `Step()` until it returns false.
Each step reads the starts of at most 16 entries (`kEntriesPerStep`), 6 bytes each, through the bundle's file, whose buffer holds 4 KB.
The index has no entries until it is complete.

## Its limits

- **Memory**: 568 bytes on the device, for a table of any length.
  It allocates nothing.
- **Flash**: about 1 KB, as compiled for the device.
- **A table that ends early**: where the card fails a read, or an entry's lengths do not fit in the table, the index has the entries before that one, and `Status()` returns the reason.
  An entry that the card fails to read later returns the reason, and reading it again may succeed once the caller has opened the file again ([Storage](storage.md)).
- **The bundle** must stay open, with no other work in progress in it, while the index is in use.

## Tests

The unit tests (`tests/unit/epub/contents_index_test.cpp`) write bundles with tables of contents and check that:

- an entry's depth, document, id, and label are the ones written, and a label longer than the caller's memory is read as far as it fits;
- in tables of as many entries as the index keeps positions for, of one more, and of 2,000, every entry reads as written: in order, backward, and in an order that jumps about the table;
- `Read()` reads the starts of no more entries than `MostEntriesFor()` states, counted as reads of storage;
- `Nearest()` finds the right entry for a document with entries, for one with none, for one before every entry, and for one that the contents list out of order;
- a table whose last entry does not fit, and a card that fails a read partway, leave the entries before that point and the reason;
- the index has nothing before it is complete, after `Forget()`, and for a bundle that is not open.

The fuzz targets `bundle` and `book_bundle` compare the index with a plain reading of the same table, for tables of any bytes and for the tables that `BookBundler` writes ([Fuzzing](fuzzing.md)).
