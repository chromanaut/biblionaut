# The chooser of chapters to import ahead

`reader::ImportAheadChooser` (`reader/import_ahead_chooser.h`) chooses which chapter the [book viewer](book-viewer.md) imports next while the reader reads the page shown.
The viewer decides when it imports ahead.
[ImportAhead](import-ahead.md) reads the records for the chooser, steps the [shelf importer](shelf-importer.md), and decides how a press interrupts the run.

## Which chapter

How far the chooser goes is its reach (`ImportAheadChooser::Reach`):

- `kRestOfBook`: every chapter that has not been imported, outward from the chapter shown.
  It names the chapter shown first, then the chapters after it, nearest first, and then those before it, nearest first, so after the chapter shown, the chapter that Down reaches comes first.
- `kNextChapter`: only the chapter shown and the chapter that Down from it reaches.
- `kNothing`: none.

The chapter shown needs importing where only [its start](chapter-import.md#the-start-of-a-chapter) is imported.
It comes first because the reader needs the rest of it a page or two later.

The chapter that Down reaches is the first after the chapter shown that has something to show or has not been imported, since the [page finder](page-finder.md) skips chapters with nothing to show (`PageFinder::HoldsOf()`).
The chooser returns that chapter too (`DownTo()`), so that the viewer knows whether a press needs the chapter being imported.

## How the run uses it

The chooser reads nothing itself.
It names one chapter at a time (`Next()`), the run reads that chapter's record in the book's [bundle](bundle.md), and the chooser decides from what the record holds (`Add()`) whether the viewer imports the chapter, reads the next record, or has nothing to import.
So the run can stop between any two records when its turn is over, and goes on from there in the next turn.

After the run has imported a chapter, the chooser names the same chapter again, whose record now has the chapter's contents, and goes on outward from it.
The run begins again from the chapter shown once that chapter changes, after it has freed the importer, and after a press has interrupted it while it was reading the records.
Where there is nothing to import, or the viewer could not read a chapter's record, the run records that (`Finish()`), and does not read the records again from the same chapter.

## Chapters that could not be imported

The viewer passes the chooser each chapter that it could not import, ahead or at the press, and why (`Failed()`).
The chooser does not choose that chapter again until a book is opened, and goes on with the other chapters.

It chooses nothing more in the book (`MayImport()` returns false, and `Next()` names no chapter) in two cases:

- The reason holds for every chapter: the EPUB is not on the card, the bundle was made under other import rules, the card is full, the importer does not fit in the memory, or the book is too large for the importer's memory.
- More than eight chapters failed (`kMostFailed`), which is as many as it records.

## Tests

`tests/unit/reader/import_ahead_chooser_test.cpp` gives the chooser what each chapter of a made-up book holds.
It checks that:

- the chooser names the chapters after the chapter shown and then those before it, nearest first;
- it chooses the chapter shown before any other where only its start is imported, and does not take it for the chapter that Down reaches;
- in every book of up to five chapters, each of which has a page, has not been imported, or has nothing to show, and from each of its chapters, it chooses every chapter that has not been imported once, in that order, and finds the chapter that Down reaches;
- once a chapter is imported, it goes on from that chapter's record and reads none before it again;
- with the reach of the next chapter, it goes no further than the chapter that Down reaches, whether that chapter was imported or failed;
- it passes over a chapter that failed until a book is opened;
- it stops in the book for each reason that holds for every chapter, and once more chapters failed than it records, where a chapter that fails twice counts once;
- it chooses nothing where the reach is nothing.

The book viewer's tests check the imports themselves ([The book viewer](book-viewer.md#tests)).
