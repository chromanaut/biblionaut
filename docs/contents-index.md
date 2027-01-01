# The index of the contents

The book viewer's menu lists the book's table of contents, and shows a few entries at a time ([The contents in the book's menu](menu-contents.md)).
It reads the entries from the contents table of the book's [bundle](bundle.md#making-a-bundle-from-a-book), where each entry directly follows the previous one.
The entries differ in length, and the table does not record where each entry begins.
Code that looks for one entry therefore has to read the start of every entry before it.

`ContentsIndex` (`epub/contents_index.h`) makes that search short.
It reads the starts of all the entries once, and keeps the positions of some of them.

## Design

- **The index keeps at most `kPositions` positions, evenly spaced.**
  For a table of up to 128 entries, it keeps the position of every entry.
  For a table of 1,000 entries, it keeps every eighth position.
  The index therefore uses the same memory for a table of any length, and allocates none.
- **`Read()` begins at the nearest position at or before the entry.**
  This is a position that the index keeps, or the end of the last entry that it read.
  `MostEntriesFor()` returns the largest number of entries whose starts `Read()` reads: 1 for a table of up to 128 entries, and 8 for a table of 1,000.
  If the caller reads entries in order, `Read()` reads each start only once.
- **`Nearest()` returns the entry nearest to the start of a document**, which the caller passes to `Begin()`.
  This is the first entry that points into the document.
  If no entry does, it is the last entry of the closest earlier document that has an entry.
  If no earlier document has an entry, it is entry 0.

`Begin()` starts the index, and the caller then calls `Step()` until it returns false.
Each step reads the starts of at most `kEntriesPerStep` entries.
The index has no entries until it is complete.

## Limits

- If the card fails a read while `Step()` builds the index, or if an entry extends past the end of the table, the index has only the entries before that entry.
  `Status()` then returns the reason.
- If the card fails a later read of an entry, `Read()` returns the failure.
  The caller can try again after it opens the bundle's file again ([Storage](storage.md)).
- The bundle must stay open while the index is in use, and the caller must not call the index while the bundle has other work in progress.

## Tests

```
./build/host/tests/epub_tests --gtest_filter='ContentsIndex.*'
```

The fuzz targets `bundle` and `book_bundle` compare the index with a second implementation that reads the whole table ([Fuzzing](fuzzing.md)).
