# Covers in the library

The [library](screens.md#the-library) shows each book's cover at the start of its row, including the covers of books that have never been opened.
Three classes share the work:

- **`LibraryScreen`** decides when to make the covers of a page, and when to draw them.
- **`LibraryCovers`** (`library/library_covers.h`) goes through the rows of a page, and finds out where each book's cover is.
- **`LibraryCover`** (`library/library_cover.h`) makes one cover at the size of its row.
  It uses the book viewer's [`PagePictures`](page-pictures.md), which the viewer does not need while the library shows.

## Books with a cover

The library can show a book's cover if the [package identifies it](package.md#finding-the-cover), and it is a JPEG, a PNG, or a GIF file.
`LibraryCovers` finds the cover through one of two records:

- **The bundle** of a book that has been opened records which of the book's pictures is the cover.
- **The book's record in the [library's index](library-index.md)** holds the location of the cover in the EPUB.
  The library finds that location when it reads the title of a book that has never been opened ([The title of a book that has not been opened](title-reader.md#the-cover)).
  It therefore does not have to examine the EPUB at each visit.
  If the index has no space for a new book, the library shows no cover for it.

The bundle of an opened book does not always provide the cover.
An earlier firmware may have made the bundle without finding the cover, or in another format.
Someone may also have replaced the EPUB with a file of another size.
`LibraryCovers` then uses the cover in the book's index record, if the record has one.
Otherwise the row shows no cover until the reader opens the book and the viewer makes its bundle again.
The record has the cover if the library read the EPUB after the reader last left the book, for example after a firmware update that changes the [rules for finding covers](library-index.md#a-cover-that-other-rules-looked-for).

## The size of a cover

The space for a cover is as high as the text of the row, and two thirds as wide (`PicturePlaces::RoomIn()`, [The parts of a page](page-parts.md#rows)), so a cover does not make the row higher.
The open book's row is higher than the others, and its cover is larger.
The cover keeps its proportions, and is as large as fits in the space.

## The source of a cover

1. For a book with a bundle, `CoverSearch` (`books/cover_search.h`) reads the bundle's records of pictures until it finds the cover, at most `kRecordsPerStep` in each step.
   The [sleep screen](sleep-drawer.md) also uses `CoverSearch`.
   The open book's bundle is already open, except after [a start in the library](screens.md#waking-in-the-library).
   `LibraryCovers` opens each other bundle only while it makes that book's cover.
2. For a book that has never been opened, or whose bundle provides no cover, `LibraryCovers` reads the location from the index, in one read.
3. At the first visit, `PagePictures` makes the cover from the EPUB, and stores it in the book's [picture cache](picture-cache.md).
   At later visits, it finds the cover there and does not open the EPUB.
   The cache identifies a picture by facts that the bundle and the index both record, so the cover of a new book stays valid after the reader opens the book.
4. `PagePictures` writes the cover into memory as a [bitmap](page-pictures.md#boxes-and-bitmaps), so the library can draw the page again without a read from the card.
   The covers of the next page overwrite them.

The open book's row has space for a larger cover than the other rows, so the cache can have two sizes of a book's cover.
If the cache is missing or damaged, `PagePictures` makes the cover again.

`PagePictures` works for one book at a time.
`LibraryCovers` passes it each book and removes the last one at the end, and the viewer passes it the open book again when the reader returns to a book.

## When the library makes covers

Once the library has read the rows of a page from the index, it proceeds in this order:

1. It finds out whether the open book has a cover, because that book's row has space for a cover only if the book has one.
2. It reads the titles that the page still needs ([Titles of new books](screens.md#titles-of-new-books)).
3. **First drawing.**
   The library waits for steps 1 and 2, but at most for `LibraryScreen::kTitleWaitUs`.
   It draws an empty frame in place of each cover, so that the text does not move later.
4. It makes the covers, from the top of the page down, and then reads the titles of other books.
   It works while the panel refreshes and afterward, for a short time in each turn.
5. **Second drawing.**
   The library draws the page with its covers once the panel has shown the page for `kCoverPauseUs` and no press is waiting.

**The pause before the second drawing.**
A press during a refresh has to wait until the refresh ends, about half a second on an X4.
Without the pause, a reader who turns quickly through the pages would wait for covers that they do not look at.
With the pause, the library does not draw a page again if the reader leaves it sooner.
A press that comes after the pause still waits for the refresh that shows the covers.
The pause begins once the panel has shown the page with its grays, because on an X4 the page's refresh and its grays together take longer than the pause.

**Empty frames in the first drawing.**
The library draws every page with empty frames first, even if the covers are ready.
It draws with a fast refresh, which leaves traces of the previous screen under the grays of a cover.
On an X4, a cover drawn directly over the menu showed the menu's text.
After the first drawing, the frames hold only white paper.
If the reader moves the mark, which shows the selected row, on a page that already shows its covers, one drawing is enough.

**Covers that take long.**
An X4 needs about a second to make a cover, and longer if the picture has several megapixels.
If some covers are ready and others are not, the library draws the page again every `kCoverShowUs`.

**Titles that come late.**
These titles do not wait for the covers.
The library draws the page again as soon as it has all the page's titles, and draws the covers later.

These extra drawings always request a fast refresh (`GlyphPanel::Change::kMore`).
They do not count as page turns, so the slow refresh that the panel needs after every `GlyphPanel::kHalfEvery` pages does not come sooner.

The library acts on a press before it continues with the covers.
It stops making covers if the reader turns the page or chooses a book, if the device goes to sleep, or if the panel fails.
When it shows the page again, it begins again with the first cover, and finds the finished covers in the cache.

If a [worker](page-pictures.md) makes the rows of a cover on another core, the library ends its turn while it waits for the worker.
It keeps the memory until the worker has finished or the library has canceled the job.

The library logs how many covers of a page it made and how many it found in the cache, how long that took, and how many books have no cover.
It also logs the reason for each cover that it could not make.

## The start of a row

| The book | The start of its row |
|---|---|
| Its cover is ready | An empty frame in the first drawing, and then the cover with a thin light border, which shows the edge of a white cover |
| Its cover is being made, or cannot be made | An empty frame |
| It has no cover, or the library has not read its title yet | A blank space as wide as a cover, so that the titles of the page line up |
| It is the open book, and has no cover | Only the text, because the row is under its own heading and does not have to line up |
| No other book on the page has been opened or has a cover | Only the text |

The library shows no cover for a book whose cover is an SVG file ([Page pictures](page-pictures.md#pictures-that-are-not-shown)).

## Memory

- **Bitmaps.**
  The covers are in the viewer's memory for a page's bitmaps.
  A full page of the largest covers, on the Metalio E-Ink 4 Plus, takes about 11 KB (calculated).
  If a cover does not fit, its row keeps the empty frame.
- **Bundles of other books.**
  `LibraryCovers` opens them in the last `kBundleBytes` of the same memory.
  It does not allocate them on the heap, because the largest free block of an X4's heap is hardly larger while the library shows (measured on the device).
  The objects that read a bundle are on the heap, and take less than 1 KB.
  If `LibraryCovers` cannot allocate the objects, only the open book and books with a cover in the index have covers.
- **Decoding.**
  `PagePictures` makes covers in the first block of the [reader workspace](import-memory.md#reader-workspace), which `TitleReader` also uses.
  `LibraryCover` therefore frees that memory as soon as a cover is ready or has failed, or the library stops it.

`LibraryCovers` makes covers for at most `kMostRows` rows of a page, the limit of the library's index.

## Tests

```
./build/host/tests/reader_tests --gtest_filter='CoverSearch.*:*LibraryCover*'
```

`tests/unit/reader/library_cover_test.cpp` makes single covers, and `tests/unit/reader/library_covers_test.cpp` makes the covers of whole pages.
Both files stop the work after each step, and the second also makes each read from the card fail.
`tests/unit/reader/library_screen_test.cpp` tests when the library draws the covers, and `tests/unit/reader/screen_switcher_test.cpp` tests that the book's own pictures still show after a visit to the library.
