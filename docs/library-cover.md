# Covers in the library

The [library](screens.md#the-library) shows a book's cover at the start of its row, also for a book that has never been opened.
`reader::LibraryCover` (`library/library_cover.h`) makes one cover at the size of its row.
`reader::LibraryCovers` (`library/library_covers.h`) runs it for each row of a page in turn, and the library decides when.

## Which books have one

A book has a cover if its [package names one](package.md#which-file-is-the-cover) that is a JPEG, a PNG, or a GIF file.

- **A book that has been opened** has a bundle, which records which of the book's pictures is the cover.
- **A book that has never been opened** has no bundle, and the library makes none for it.
  The library finds the cover in the EPUB as it reads the book's title ([The title of a book that has not been opened](title-reader.md#the-cover)), and the [library's index](library-index.md) records where it is.
  So the library examines each EPUB once, and has no cover for a book that the index has no room for.

The bundle of a book that has been opened can lack the cover, where an earlier firmware made it and did not find the cover.
The firmware may also be unable to use the bundle: one that an earlier firmware made in another format, or one made from an EPUB of another size than the file that now has its name.
In both cases, `LibraryCovers` makes the cover from the book's record in the index, if that has one.
It has one where the library has read the EPUB again since the reader last left the book, as it does once after an update that can find [more covers](library-index.md#a-cover-that-other-rules-looked-for).
Otherwise the row shows no cover until the reader opens the book, which makes its bundle again.

## Its size

The room for a cover is as high as the content of the row and two thirds as wide (`PicturePlaces::RoomIn()`, [The parts of a page](page-parts.md#rows)), so the row is no higher than without it.
On an X4, that is 67 by 101 pixels in the open book's row, which is higher than the others, and 40 by 60 in each other row.
The cover is as large as fits there with its own proportions, in the middle of the room.

## Where it comes from

- **Which picture it is**: `reader::CoverSearch` (`books/cover_search.h`) reads the bundle's records of pictures, 32 in a step, until it finds the cover's.
  The [sleep screen](sleep-drawer.md) finds its cover in the same way.
- **The bundle**: the open book's is open already, unless the device has just [started in the library](screens.md#waking-in-the-library).
  `LibraryCovers` opens each other bundle for as long as it makes that book's cover, and reads its header page and the chapter records, as for any book that is opened.
- **The index**, for a book that has never been opened, or whose bundle gives no cover: `LibraryCovers` reads where the cover is from the book's record, in one read.
- **At the first visit**, `LibraryCover` has the viewer's [`PagePictures`](page-pictures.md) fit the cover to the room.
  That makes the picture from the EPUB, and stores it in the book's file in the [picture cache](picture-cache.md).
  It makes no difference to the picture or to its key in the cache whether a bundle or the index says where the cover is, so the cover of a new book is still there once the book has been opened.
- **At a later visit**, `PagePictures` finds the picture for the room in that file, and the EPUB stays closed.
  For a short book, a cover that is on the card takes 11 reads and 20 KB, those of the bundle included, and that of a book never opened takes 7 reads and 4 KB.
- **Where the cache has lost the cover**, `LibraryCover` makes it again as at the first visit.
  The cache keeps every picture of a book, so that happens only where the card has lost or damaged the book's file of pictures.
- **A room of another size** has a picture of its own, and the cache keeps both.
  So a book has one cover for the open book's row and another for its place among the others.

The covers are the page's own pictures (`PagePictures::AddOwn()`): their pixels are in memory, so the library draws the page again without a read of the card.
The next page's covers take their place, and a page that comes again finds its covers in the cache.

`PagePictures` knows one book at a time.
`LibraryCovers` gives it each book in turn and leaves it with none, and the book viewer gives it the open book again when it resumes.

## When the library makes them

The library begins the covers of a page once it knows the page's rows.

1. **The first drawing** has an empty frame in each cover's place, so that the text of the rows stays where it is.
   It waits for the search of the open book's records, because that row has no room for a cover that the book does not have, but not for any cover.
2. **The library then gets the covers ready**, from the top of the page down, once the page has its titles and before it reads those of the other books.
3. **The second drawing** has the covers.
   The library begins it once the panel has shown the page for 0.7 seconds (`LibraryScreen::kCoverPauseUs`) and no press is waiting.

**The pause keeps the covers out of the reader's way.**
A press that comes during a refresh waits for its end, about half a second for a fast one, so a reader who turns quickly through the pages would wait for covers that they do not look at.
With the pause, a page that is left sooner gets no second drawing.
On an X4, the covers' refresh begins about 1.6 seconds after the press that turned to the page (calculated from the measured time of a page).
A press that comes after the pause, while the covers appear, still waits for that refresh.
The library counts the pause from the end of the page's refresh and its grays, because on an X4 those take about 0.9 seconds from the press, longer than the pause itself.
Meanwhile it reads the titles of the other books.
Once it has them, the application pauses between turns, but the device does not sleep until the covers are shown.

**The second drawing is no page turned.**
The panel shows every fifteenth page with a half refresh, which takes about 1.6 seconds on an X4 and flashes.
The second drawing always asks for a fast one and does not count toward the fifteen (`GlyphPanel::Change::kMore`), so covers bring no half refresh sooner, and none falls on their own drawing.

Titles that came too late for the first drawing do not wait for the covers ([Titles of new books](screens.md#titles-of-new-books)).
The library draws them as soon as it has them all, without the pause, with the frames of the covers that it has found with them, and the covers come with the drawing after that.
That drawing does not count toward the fifteen either.

**A page whose covers take long fills in steps.**
Where covers are ready and others are still being made, the library draws the page again every 3 seconds (`LibraryScreen::kCoverShowUs`).
A cover that has to be made takes about a second, or longer for one of several megapixels, so only the first visit to a page of books draws it more than twice.

**The frame comes first even where the cover is ready**, as when the reader turns back to a page.
The library draws with a fast refresh, which does not clear what the panel showed before from under grays: on an X4, a cover drawn directly over the menu showed traces of the menu's text.
After the first drawing there is only paper in the frame.
When the mark moves on a page that has its covers, the library draws the page once, with the covers.

The library works on the covers while the panel refreshes and afterward, with the same [time per turn as for titles](screens.md#titles-of-new-books).
When a cover needs rows from the [picture worker](page-pictures.md), the turn ends at once.
If the worker wakes the loop, the application can pause until then unless the panel, input or other work needs a turn.
The library keeps the picture memory until it collects the rows or cancels the job.
A press comes first, and the library goes on with the covers after it.
Another page, a choice, sleep, and a failure of the panel end the making.
The library begins the page's covers again when it next shows the page, or when the panel works again, and finds those that it had made.

The library logs how many of a page's covers it made and how many it found, how long they took together, and how many of the books have none.
It logs each cover that it could not make, and why.

## What a row shows

| The book | The start of its row |
|---|---|
| Its cover is ready | An empty frame in the first drawing, and then the cover, with a thin light line around it, which shows where a white cover ends |
| Its cover is being made | An empty frame |
| Its cover cannot be made | An empty frame |
| It has no cover to show | Only the room for one, without a frame |
| The library has not read its title yet | Only the room for one, without a frame |
| It is the open book, and has no cover to show | The text, with no room for a cover |
| No other book of the page has been opened or has a cover | The text, with no room for a cover |

A book has no cover to show where its package names no cover, its cover is an SVG file ([Page pictures](page-pictures.md)), or neither its bundle nor its record in the index can say which picture is the cover.
Its row keeps the room, so that the titles of a page begin in one line.
The open book's row is under a heading of its own, so it needs no room to line up with the others.

## Their memory

The covers' pixels are in the bytes that the book viewer keeps for a page's own pictures, which it does not use while the library shows.
On an X4 the open book's cover takes about 1.7 KB of those 16 KB, and each other cover 600 bytes.
On the panel with the largest covers, the Metalio E-Ink 4 Plus's, a page of them takes about 11 KB (calculated).
A cover that no longer fits keeps its empty frame.

`LibraryCovers` opens the bundles of other books in the last 4.5 KB of the same bytes (`LibraryCovers::kBundleBytes`): a page of the bundle, and a sector of its file.
It does not allocate them, because while the library shows, the largest free block of an X4's heap has only 5.5 KB (measured on the device).

`LibraryCovers` keeps the place and the size of each cover for at most 16 rows, as many as the [library's index](library-index.md) reads for a page.
With the `LibraryCover` inside it, that is 440 bytes, and the two take about 6 KB of flash.
While it makes the covers of other books, it also allocates less than 1 KB of the heap for the objects that read their bundles.
Without that memory, only the row of a book whose bundle is open and those of new books have a cover.

`PagePictures` makes the covers in the first block of the [reader workspace](import-memory.md#reader-workspace), where the library also reads titles.
So the two take turns, and `LibraryCover` returns that memory as soon as a cover ends, or gives way to titles.

## Tests

`tests/unit/reader/library_cover_test.cpp` makes single covers from books on a simulated card.
It checks the size of covers of several shapes, that a cover that the cache has leaves the EPUB closed, that the cache keeps the covers for two rooms, that one that it has lost is made again, that the making ends where the card damages every copy, and what the row shows for a book without a cover, with a drawing, or with a damaged file.
It stops the making after every number of steps, and checks that the memory is free and that the cover can begin again.
It also checks that each book gets its own cover, one book after another, and how many records a step of the search reads.

`tests/unit/reader/library_covers_test.cpp` makes the covers of whole pages.
It checks that each row has its own book's cover, at its first visit and from the cache, and what the rows of books without one show, for each reason that a book has none.
It checks that an opened book whose bundle has no cover, or cannot be used, shows the one that the index has.
It checks that a cover that fails, or that the bytes have no room for, leaves the others as they are.
It stops the making after every number of steps and fails each read of the card in turn, and checks that no file stays open, that no memory is kept, and that the page can begin again.
It checks that the open book's row has the same cover where `LibraryCovers` has to open that bundle too.
It does the same with books that have never been opened, whose covers are known at the start or come later with their titles, and checks that a book's cover is found in the cache once the book has a bundle.

`tests/unit/reader/library_screen_test.cpp` checks when the library draws the page: with the frames and then with the covers, at each visit, after a turn back to a page, and after the panel has started again, in steps where the covers take long, and once where only the mark moves.
It checks that the covers wait for the pause, counted from the end of the page's refresh, and that turning quickly through pages needs one refresh for each.
It checks that a press or sleep that comes just before the end of the pause is acted on first, and that the covers bring no half refresh sooner; `tests/unit/ui/glyph_panel_test.cpp` checks which refreshes count toward one.
It checks that the page does not wait for a cover, that the page's titles come before the making and those of the other books after it, and that a press, sleep, and a failed panel end it.
It also turns the page after every number of turns, and checks that each page shows its own covers.
It checks that pages of new books show their titles first and then their covers, that titles which take long do not wait for a cover, and that the library makes no bundle.
`tests/unit/reader/screen_switcher_test.cpp` goes from a book to the library and back several times, and checks that the book's own pictures still show.
It also checks that titles and covers share the workspace.
