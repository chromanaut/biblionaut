# The lines above and below a page

`reader::PageChrome` (`reader/page_chrome.h`) finds and draws the *chrome* of a book's page: a line above the text and a line below it.
The line above shows the book's title and the battery's charge.
The line below shows the page's number, the title of the page's *part* of the book, and a percentage.
A part is a piece of the book with its own entry in the table of contents, such as a chapter.
The percentage is the share of the book up to the end of the page.
[The book viewer](book-viewer.md#the-lines-above-and-below-a-page) shows examples.

`PageChrome` finds these texts before the viewer draws the page, so the panel shows the lines and the page's text in one refresh.
The lines change only when the viewer draws a page.

## The room for the lines

Each line reduces the height of the page's text by the height of the line and a third more, which is the gap between the line and the text.
A line uses the smallest [interface size](screen-text.md), or the smallest size of the reader's typeface if the fonts have no interface face.

`TakeRoom()` returns the height that the text loses to each line.
The viewer calls it each time that it chooses the faces of the text.
If the two lines would leave the text less than half of the panel's height, pages have no lines, and `TakeRoom()` returns 0.
On the desktop, `BN_BOOK_CHROME=off` turns both lines off.

## The contents of the lines

| Text | Source |
|---|---|
| The book's title | The bundle |
| The battery's charge | The application's estimate ([Power](power.md#battery-level)). Empty if there is no estimate, such as while an X4 charges |
| The page's number | The viewer, which counts the [pages of a section](section-pages.md) |
| The title of the page's part | The book's table of contents ([below](#the-title-of-a-pages-part)) |
| The percentage of the book | [`BookProgress`](book-progress.md), which the [shelf importer](shelf-importer.md) also updates as it imports chapters |

`Draw()` leaves out a text that it does not have, for example after the card has failed a read.
It shortens a title of more than 160 bytes (`MenuDrawer::kMostLineBytes`), and ends it with an ellipsis.

`Draw()` also records the entry of the table of contents that titles the page, and how much of the chapter and the book comes after the page (`DrawnEntry()`, `DrawnProgress()`).
The menu and the reading statistics need these values.
The viewer may draw a page long before it shows the page, so it copies the values to the [displayed page](displayed-page.md) only when the panel shows it.

## The title of a page's part

The title is the label of an entry in the book's table of contents.
`ChapterTitles` (`books/chapter_titles.h`) finds the entry in these steps:

1. Among the entries that point into the chapter's document, it chooses the last entry that begins at or before the page's first line.
   If several entries begin at the same line, it chooses the last of them in the order of the contents, because a nested entry is more specific than its parent.
2. If the document has no such entry, it chooses the entry that begins last in the nearest earlier document that has entries.
3. If no earlier document has entries, the page has no title.

So the title names the part at the page's first line, even if another part begins further down the page.

### Finding where an entry begins

An entry that points to an id in the document begins where the chapter has that id.
`ChapterTitles` opens the cache in a separate step before it looks up the first [saved place](contents-places.md).
For the other entries, it searches the chapter's anchor pages, which list the ids of the chapter ([Segments](segment.md)).
It collects the ids of up to `kMostGathered` entries and searches for all of them in one pass over the anchor pages.
The number of reads therefore depends on the number of anchor pages, and hardly on the number or the order of the entries.

`ChapterTitles` cannot find where some entries begin: the chapter does not have the id, or the device does not have enough free memory for the search.
It treats these entries as if they began at the chapter's start, and prefers any other entry that begins there.
Among several of these entries, it prefers the first in the order of the contents.
If only [the start of the chapter](page-finder.md#the-start-of-a-chapter) is imported, the rest of the chapter may have the id.
`ChapterTitles` then does not use such an entry for any page.
`OfStart()` returns true, so that the viewer searches again once it has the whole chapter.

### The window of entries

A document can have any number of entries, so `ChapterTitles` keeps only the nearest ones: `kEntriesBefore` at or before the page, and `kEntriesAfter` after it.
It searches again only for a page whose title this window cannot decide, or if it could not complete the last search.
Each search finds where every entry of the document begins, and delays the next page.
In a document with more entries than the window holds, the viewer searches again about once for every `kEntriesAfter` entries that the reader passes.

One search takes about 25 ms on an X4 for the longest document of *Ulysses*, which has 64 entries (calculated from the number of reads).

## Working in steps

The viewer calls `Begin()` when it begins to draw a page, and then `Step()` until it returns false.
`Begin()` starts only the work that the page needs.
Most pages need no work, because the texts that `PageChrome` found for one page of a chapter usually apply to the next page too.
The bundle must stay open during the work, and no other code may use it.

`ForgetTitles()` drops the titles, and closes the file of saved places.
The viewer calls it in these cases:

- An import has changed the bundle.
- The card has failed to read the page's text, because a failed read may also have affected the titles.
- An import ahead has finished, and the titles came from only the start of a chapter.
- The viewer opens a book, and needs to open the book's file of statistics next.

`BookProgress` needs no such call, because it recognizes a bundle that has changed.

## Limits

- **The battery's charge is an estimate** on most devices, and can be far off until someone measures the battery ([Calibrating the battery gauges](battery-calibration.md)).
- **Memory**: about 1.5 KB, most of it for the window of entries.
  A search of the anchor pages uses about 7 KB more, and frees it afterward.

## Tests

```
./build/host/tests/reader_tests --gtest_filter='PageChrome.*:ChapterTitles.*:BookViewer.*'
```

- `tests/unit/reader/page_chrome_test.cpp` checks the texts of both lines, and what remains when a read fails.
- `tests/unit/reader/chapter_titles_test.cpp` compares the titles of generated chapters with a simple search for each id, and counts the reads.
- `tests/unit/reader/book_viewer_page_chrome_test.cpp` and `tests/unit/reader/book_viewer_page_numbers_test.cpp` check the lines on the pages that the viewer shows.
