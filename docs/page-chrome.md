# The lines above and below a page

`reader::PageChrome` (`reader/page_chrome.h`) works out and draws what a book's page has around its text: a line above it and a line below it.
The line above shows the book's title and the battery's charge.
The line below shows the page's number, the title of the part of the book that the page is in, and how much of the book ends with the page.
[The book viewer](book-viewer.md#the-lines-above-and-below-a-page) decides when to do this work, and its document shows how the lines look and when a page has its number.

## The room for the lines

Each line takes its own height and a third of it from the page's text, between the margins.
In Noto Serif at the ladder's smallest size, 22 pixels, a line is 30 pixels high and takes 40, so on an X4 with a margin of 8 the page's text is 464 by 704 pixels instead of 464 by 784.
Where the two lines would leave the text less than half the panel's height, the page has neither.
On the desktop, setting `BN_BOOK_CHROME` to `off` leaves both lines out, and the desktop rejects a value other than `on` or `off`.

`TakeRoom()` works this out and returns the room for one line, or 0 where a page has neither.
The viewer calls it each time it chooses the faces.
Both measurement and drawing use the smallest [interface size](screen-text.md) if present, otherwise the smallest size of the typeface that the reader chose.

## What the lines show

- **The book's title** is the one that the bundle records.
  `BookOpened()` reads it, and the line above has no title if the card fails that read.
- **The battery's charge** is the level that the application works out ([Power](power.md#how-much-charge-is-left)).
  The top right corner stays empty when the application has no battery level, as while the battery charges.
- **The page's number** comes from the viewer, because [the pages of a section](section-pages.md) are part of preparing a page.
- **The title of the page's part** comes from the book's table of contents ([below](#the-title-of-a-pages-part)).
- **The share of the book** comes from `BookProgress` ([Book progress](book-progress.md)).
  The [shelf importer](shelf-importer.md) updates it as it imports a chapter, so the viewer passes `Progress()` to the importer.

`Draw()` leaves out whatever is not known.
It draws both lines into the page with its text, so they need no refresh of their own, and they change only when a page is drawn.

`Draw()` also records which entry of the contents titles the page, and how much of the chapter and of the book comes after it (`DrawnEntry()`, `DrawnProgress()`).
The page can be one that the viewer draws ahead, so the viewer copies these into the [displayed page](displayed-page.md) only when the panel shows the page.
`Draw()` records them for a page without lines too: the entry if the titles are known, and the rest of the chapter, but not the share of the book.
While only the start of a chapter is imported, the viewer does not know how much of the chapter comes after the page, and passes nothing for it.

## The title of a page's part

`ChapterTitles` (`reader/chapter_titles.h`) finds the title in the table of contents that the bundle records.
A page's title is the label of the entry of the chapter's document that is placed latest at or before the page's first line.
Among entries placed at the same line, it is the last in the contents' order, because a nested entry that begins where its parent does names the part more closely.
A page before all of the document's entries, or in a document that has none, inherits the last heading in the nearest earlier document with entries.
If that document has several entries and any has an id, `ChapterTitles` makes another pass when it can open the segment to find which heading comes last in the text.
A page before the first entry in the book has no title, and neither has any page of a book without a table of contents.
The viewer numbers the untitled pages of each document separately.

`ChapterTitles` reads the contents and looks up [saved locations](contents-places.md) for entries with ids.
It finds the locations that are not saved with a segment reader that it allocates for that and frees afterward.
For these it gathers the ids of up to 48 entries from the contents, and then reads the document's anchor pages ([Segments](segment.md)) from the first, comparing each id there with those it gathered, until it has placed every entry or has read every page.
So the reads depend on how many pages hold the ids, and hardly on how many entries the document has or in which order they are.
An entry that it cannot place goes at the chapter's start: one whose id the chapter does not have, or, where the memory for the searches is not free, every entry with an id.
There, an entry that it did place, such as one with no id, titles the page before those it could not place, and among those, the first in the contents' order titles it.
Where only [the start](page-finder.md#the-start-of-a-chapter) of the chapter is imported, an entry whose id the start does not have titles no page, and `OfStart()` returns true.

A document can have any number of entries, so `ChapterTitles` keeps a window of them: of the entries placed at or before the page, the 8 placed latest, and of those placed after it, the 24 placed earliest.
The window serves every page whose title it decides.
`ChapterTitles` finds the titles again only for a page outside it: at or past the first entry after the page that it left out, or before the first entry that it kept at or before the page, where it left out earlier ones.

## Working a step at a time

The viewer calls `Begin()` as it begins to draw a page, and then `Step()` until it returns false, before it draws the page's text.
`Begin()` starts only the work that the page needs.
Within a chapter, that is nothing unless the page is outside the window of titles, because the characters before the chapter serve every page of it.
A step does one step of finding the titles or, once they are found, one step of the progress.
Where a page has no lines, `Begin()` starts nothing.

`ForgetTitles()` drops the titles and closes the file of saved locations.
The viewer calls it when an import has changed the bundle, before it opens the bundle again, and when the card fails a read of the page's text.
It also calls it after an import ahead where the titles are those of a chapter's start, because the whole chapter may have more of the ids.
The progress needs no such call, because it checks each time that the bundle is the one it read.
`BookOpened()` drops everything about the book before.

## Its limits

- **The bundle** must stay open, with no other work in progress in it, from `Begin()` until `Step()` returns false.
- **The battery's charge** comes from an estimated model on every device but the T5 and the Eegoread, so it can be far off until someone measures the battery ([Calibrating the battery gauges](battery-calibration.md)).
  The desktop's simulated power has a made-up battery, and shows its charge when `BN_ON_BATTERY` is set.
- **A page shows the title of the part that its first line is in**, even where another part begins further down the page.
- **Each time `ChapterTitles` finds the titles around a page, it places every entry of the chapter's document**, and the page waits for that work.
  In a document with more entries than its window holds, it finds them again about once for each 24 entries read forward, and for a page before the window.
  For entries with no saved location, it reads each anchor page about once for each 48 entries, up to the last page that holds an id it looks for.
  In *Ulysses*' longest document, of 64 entries, it reads the card 6 times where every location is saved, and 7 times where none is: about 25 ms on an X4, calculated from that count on the desktop and the 3.5 ms that a read takes on the device ([Storage](storage.md)).
- **A line shows at most the first 160 bytes of a title**, and ends a longer title with an ellipsis.
- **Memory**: about 1.5 KB on the device, of which the window of titles is 1 KB.
  While `ChapterTitles` finds locations that are not saved, it uses about 7.2 KB more for a segment reader, its page, and the ids that it looks for, and frees them afterward.
- **Flash**: about 0.8 KB for `PageChrome` itself, as compiled for the device.

## Checks

The `PageChrome` tests in `tests/unit/reader/page_chrome_test.cpp` open books on a shelf, read the characters of the glyphs placed on the page, and check that:

- the lines take room until the text would have less than half the panel, and none when they are turned off;
- they show the titles, the battery's charge, the page's number, and the share of the book, which has a tilde while a chapter is left to import;
- they leave out what is not known, such as the charge while the battery charges, or the book's title after a failed read, and keep nothing of the page before;
- without room they read and draw nothing, but still record what is known of the page;
- a second page of a chapter reads nothing from the card, and after `ForgetTitles()` only the titles are read again;
- a saved location is used where the chapter's own id cannot be read;
- nothing of one book remains when another opens.

`chapter_titles_test.cpp`, whose suite is `ChapterTitles`, tests finding the titles of a chapter's pages:

- in generated chapters, it compares every title with one that the test finds by searching for each entry's id by itself, for ids that repeat, are missing, are in any order, or lie in several anchor pages;
- it checks that the search reads the card as often for 36 entries as for one, that it reads no anchor page past the last that it needs and each page once, and that no step reads more than two blocks;
- it checks that the titles serve no page after a failed read or where an anchor page is damaged, and that the damage costs only the entries whose ids are in that page or after it;
- it checks the locations that the search saves for the importer, and that a page's search looks only for those that are not saved ([Saved contents locations](contents-places.md)).

The `BookViewer` tests in `book_viewer_page_chrome_test.cpp` and `book_viewer_page_numbers_test.cpp` check the lines on the pages that the viewer shows ([The book viewer](book-viewer.md#tests)).
