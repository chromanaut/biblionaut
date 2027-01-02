# The chooser of chapters to import ahead

`ImportAheadChooser` (`books/import_ahead_chooser.h`) chooses the chapter that the [book viewer](book-viewer.md) imports next while the reader reads a page.
It also decides whether that import has to wait until the reader has stayed on the page.
[`ImportAhead`](import-ahead.md) reads the chapters' records for it, steps the [shelf importer](shelf-importer.md), and handles presses.

## Choosing a chapter

The chooser checks the chapters in the order in which the reader probably needs them:

1. The chapter shown, if only [its start](chapter-import.md#the-start-of-a-chapter) is imported, because the reader needs the rest of it a page or two later.
2. The chapters after it, the nearest first.
3. The chapters before it, the nearest first.

The reach (`ImportAheadChooser::Reach`) limits the choice.
`kRestOfBook` includes every chapter.
`kNextChapter` includes only the chapter shown and the chapter that the Down button reaches from it.
`kNothing` turns imports ahead off.

Down does not always reach the chapter directly after the one shown, because the [page finder](page-finder.md) skips chapters with nothing to show (`PageFinder::HoldsOf()`).
It reaches the next chapter that has something to show, or that has not been imported.
Only the import of a chapter reveals whether it has anything to show.
`DownTo()` returns the chapter that Down reaches, so that `ImportAhead` knows whether a press needs the chapter that it is importing.

## One record at a time

`Next()` returns a chapter, `ImportAhead` reads its record from the [bundle](bundle.md), and `Add()` decides from the record whether to import the chapter, continue with the next one, or stop.
`ImportAhead` can therefore stop between two records when its turn is over, and continue in the next turn.

After an import, `Next()` returns the same chapter again, and its record then shows that it is imported.
The chooser continues from there, and does not need the earlier records again.

`Finish()` records that a search from a chapter ended, because there was nothing more to import or the card failed to read a record.
`ImportAhead` then does not repeat the search while the reader stays in that chapter.

## Imports that wait

A reader who turns pages quickly would start many imports that the next press ends.
`NeedsRest()` returns whether an import has to wait until the reader has stayed on the page for a while.

An import does not wait if Down needs it, because Down [continues that import](import-ahead.md#a-press-during-a-run).
Down needs the rest of the chapter shown or, from the last page of a chapter, the next chapter.
Many books begin with several chapters of a page or two, such as a title page and a dedication.
The viewer can therefore import each of them while the reader looks at the page before it.

If the import of the chapter that Down needs has failed, the chooser chooses a later chapter.
That import waits, because Down would end it to try the failed chapter again.

Without PSRAM, every other import waits, because most presses end it.

With PSRAM, a press pauses an import, and the viewer ends the import only if the press reaches another chapter that is not imported.
An import therefore waits only if Up or Down reaches such a chapter.
For example, after the reader chooses a chapter in the table of contents, the chapter before it may not be imported.
To find out, the chooser first requests the record of the chapter that Up reaches.

## Chapters that could not be imported

`ImportAhead` reports each failed import with its reason (`Failed()`), both for imports ahead and for imports that the reader waited for.
The chooser then skips that chapter until the viewer opens a book.

In two cases it chooses nothing more in the book, and `MayImport()` returns false:

- **The reason applies to every chapter**: the EPUB is not on the card, the bundle was made under other import rules, the card is full, the importer does not fit in the free memory, or the book needs more memory than the importer has.
- **More than `kMostFailed` chapters failed**, the most that the chooser can record.

## Tests

```
./build/host/tests/reader_tests --gtest_filter='ImportAheadChooser.*'
```

`tests/unit/reader/import_ahead_chooser_test.cpp` runs the chooser over invented books.
One test covers every combination of chapter states in books of up to five chapters.
It starts from each chapter, and compares the chooser's order with an order that it computes separately.
Another test compares `NeedsRest()` with the chapters that Up and Down reach, in the same way.
The [book viewer's tests](book-viewer.md#tests) cover the imports themselves.
