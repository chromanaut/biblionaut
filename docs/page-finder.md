# The page finder

`reader::PageFinder` (`books/page_finder.h`) finds the page that the [book viewer](book-viewer.md) requests, and lays it out.
It looks up the chapter that holds the page in the open bundle, opens the chapter, and lets the [pager](chapter-pager.md) choose the page.
The viewer passes it a goal: a chapter, and how to enter the chapter.
The finder reports what the search found: either the page, with a copy of its lines, from which the [drawer](page-drawer.md) draws the page for the viewer, or that there is no page.
While the viewer shows a page, the finder also lays out the page after it, in that chapter or the next, and then the page before it, ahead of time.

## What it does

- **A chapter** is a document of the book's spine that was imported and has content.
  The finder skips every other document, except a refused chapter (below) and a document that has not been imported yet, in whichever direction it is moving.
  So the page after a chapter's last page is the first page of the next chapter that exists, and the page before its first page is the last page of the chapter before.
  When the finder reaches a document that has not been imported yet, it stops and reports that, so that the viewer can import the document.
  Once the viewer has imported the document, the viewer repeats its request (`Again()`), and the finder finds the page as it would have found it if the document had been imported already; this holds for the page where the book was left and for the page at an id, too.
  When there is no further chapter in that direction, the finder reports that, and the viewer keeps the current page on the screen.
  `PageFinder::HoldsOf()` states this rule for one chapter's record: something to show, not imported, or nothing to show.
  A chapter of which only the start is imported counts as not imported, except for the pages that its start has ([below](#the-start-of-a-chapter)).
  `reader::ImportAheadChooser` applies the same rule to find the chapter that Down from the current chapter reaches, for the viewer's import ahead ([The chooser of chapters to import ahead](import-ahead-chooser.md#which-chapter)).
- **The finder does not skip a chapter because the card failed to read it.**
  It logs and skips a chapter whose bytes in the bundle are damaged, so that one damaged chapter does not keep the rest of the book from being read.
  A read that the card fails may succeed the next time, and a page of another chapter would become the place where the book was left.
  So when storage fails to read a chapter's record, its segment, or a block of its page, the search stops and reports that, with its goal unchanged, and `Again()` searches for the same page.
  The caller opens the bundle's file again before it calls `Again()`, because storage may refuse every later read of a file once one has failed ([Storage](storage.md)).
  The viewer searches once more, and then keeps the page on the screen ([The book viewer](book-viewer.md)).
  Where the drawer could not read the chapter of a page that the finder found, the viewer calls `DrawingFailed()`, which ends the search in the same way.
- **A chapter that the importer could not import in full** has a note, which the viewer draws and shows ([The book viewer](book-viewer.md)), as the chapter's record in the bundle states ([Importing a chapter](chapter-import.md)).
  The finder returns a refused chapter as its note, whichever way the goal enters the chapter.
  A chapter that was cut short has its note as the page after its last page.
  The finder returns that note when the goal enters the chapter at its end, or requests the page down from the chapter's last line or the page about its end.
  A note has no lines, and the finder lays out nothing ahead from a note.
- **The pager produces the page** ([The chapter pager](chapter-pager.md)), which has at most 128 lines, in one of these ways:
  - filled down from a place, which for the next page is the line after the current page;
  - filled up to a place, which for the previous page is the line before the current page; where filling up reaches a line that starts a page, the page is that line's page;
  - the first or the last page of a chapter;
  - the page about a place, which the finder uses to lay out a page again after the size or the face has changed.
- **The pager lays out each block as its record specifies** ([The face setting](face-setting.md)).
  The record specifies its size, its line height, its margins, its first line's indent, and the space above and below it, and the pager lays out each run in the face that its style resolves to.
  The face setting limits the block's spacing to what a small page can accommodate.
  When the pager lays out a page, the paragraph setter breaks a run's words with the built-in hyphenation table for the run's language, and does not break them at all where there is no table for that language ([Choosing a table by language](hyphenation.md#choosing-a-table-by-language)).
  A run that names no language uses the book's own language, which the viewer reads from the bundle when it opens the book.
  If the book names no language either, the run uses the application's default language.
  The finder works out which table each of a chapter's languages uses when it opens the chapter.
  `CountKey()` uses that selection, the applied setting, and the open chapter's record to identify the [pagination](pagination-key.md) without another read.
  The finder asks the setting's font catalog for the layout checksum so that it skips reuse when the image alone cannot identify the fonts.
- **The face setting holds every face a page is laid out in**, and releases none on its own.
  When a page begins, whether it is laid out ahead or requested, and more than eight faces are held, the finder releases them all, and the page then holds only the faces it uses.
  The viewer has the finder do the same before it draws a screen in the page's place, such as its menu (`MakeRoomForScreen()`): the image holds at most sixteen faces at once, and the screen's own may not fit beside the page's.
  The finder then abandons what it was laying out, and lays out the next page anew.
- **It lends its paragraph setter to the menu's Text page** (`LendSetter()`), which lays out its sample as a page is ([The text of a screen](screen-text.md)).
  That abandons what the pager was laying out as well, since the setter holds part of it.
- **The place where a book was left**: the finder finds it in its chapter as it was saved ([Where a book was left](place-file.md)), and the page is the one that begins with the line that holds that place.
  In a bundle that was rebuilt under different text rules, the finder locates the place by where it began in the source document.
- **An id in a chapter**: a goal can come with an id, as an entry of the table of contents does ([The book viewer's menu](book-menu.md#the-contents)).
  The finder copies the id, opens the goal's chapter, finds where the id is with the segment reader ([Segments](segment.md)), and then looks for the page that the goal enters at that place.
  Where the id is after all of the chapter's text, the page is the chapter's last.
  Where the chapter does not have the id, the finder logs that, and the page is the one at the goal's own place.
  If the goal's chapter has nothing in it, the finder moves on to the next one, and does not look for the id there.
- **A page that cannot be laid out again** comes from a goal with no direction to move in: for example, the current page laid out again in another size, when its chapter now has nothing in it.
  The finder reports this case, and the viewer shows an empty page.

## The start of a chapter

The viewer needs only the beginning of a long chapter to show its first page, and importing the rest would keep the reader waiting.
So the finder tells the viewer how much of a chapter to import for the page that it is looking for (`StartWanted()`), and the importer may stop there ([The start of a chapter](chapter-import.md#the-start-of-a-chapter)).

- For the first page of a chapter and for a page at an id, the finder asks for 2,000 characters (`kStartCharacters`) after that place, which is more than a page of the smallest text holds.
- Where the book's [body class](face-setting.md) is not settled yet, the finder asks for 5,000 characters more (`layout::kBodyClassCharacters`).
  The chapter's own text then settles the class before the viewer lays out the page, as it does where the viewer imports the whole chapter.
- For any other page, it asks for the whole chapter: a chapter's last page, a page up from a place, a page in the middle of a chapter, and the page where the book was left.

The finder shows a page of a start only if the page ends before the start does.
The pager reads no further than the first line that does not fit, so such a page has the same lines as in the whole chapter.
Where the page reaches the end of the start, where the start does not have the id, or where the book was left after the start, the finder reports the chapter as not imported, and then asks for all of it.
The viewer can also request the whole chapter when the start lacks enough anchors to determine where a [footnote](footnotes.md#where-a-note-ends) ends.
The finder lays out pages ahead under the same rule, and lays out nothing ahead past the start.
It does not count the pages of a start, and gives it no [pagination key](pagination-key.md).
After an import, `Book()` closes a start that is open, so that the next search opens the whole chapter.

## Laying out the next page ahead

The finder lays out the page after the current one with the same pager, starting where the current page ends, one turn at a time (`AheadStep()`), as it would lay it out after the press.
If more than eight faces are held when it begins that page, it releases them first.
The pager returns a page's lines in its own records, and the page found is a copy of them, so that the finder can lay out the next page while the viewer draws and shows the current one.
Once the next page is laid out (`AheadSet()`), the finder can copy its lines into the page found before the viewer requests it (`CopyAhead()`), so that the viewer can draw it ahead once the current page no longer needs its own lines.
The page stays laid out ahead after the copy: the viewer can still use it, and the finder discards it in the same cases as a page that it has not copied (below).
At the end of the current page's chapter, the page after is in the next chapter, and the finder looks for it in another way (below).
When the viewer requests the page that was laid out ahead, the finder returns that page, whether it is finished or still being laid out (`TakeAhead()`), and the viewer's log line for that page reports how long laying it out took before the viewer requested it.
A search for any other page discards the page laid out ahead, and so does any change to how pages are laid out (`Forget()`).
Discarding it also abandons the pager's work on it if the page is still being laid out.
A search for a page also abandons the pager's work on any page that was left partly laid out, such as a page that was being found when a press in the other direction abandoned it.
The finder must do this because the pager rejects a new page while another is under way, and would then reject every page after it.
The viewer decides when the finder lays out ahead, and for how long in each turn ([How it works a turn at a time](book-viewer.md#how-it-works-a-turn-at-a-time)).

## Finding the first page of the next chapter ahead

Where the current page ends its chapter, `AheadStep()` only finds that out, and `CanFindNext()` then returns true.
`NextChapterStep()` does ahead, one turn at a time, the same search that a press for the page after would begin at the next chapter: it finds the next chapter that has something to show, opens it, and lays out its first page.
The page's lines are then in the page found, as `CopyAhead()` leaves them, and `AheadChapter()` names its chapter.
`TakeAhead()` returns that page when the viewer requests the page after, or continues the search where it stopped.
The finder looks no further ahead where the page after is a note, where there is no further chapter, or where the card failed a read; the press then searches again.
Where the next chapter has not been imported yet, the finder waits until the viewer has imported chapters and calls `Book()` again.

The finder has one segment reader, so it closes the current page's chapter as this search begins.
From then on it cannot lay out the page before ahead or count the pages of that chapter, and `HasOpen()` returns false for it.
So the viewer counts the chapter's pages first, and a press for the page before opens the chapter again.
A second segment reader would avoid that, for another 4 KB of memory.

## Laying out the previous page ahead

Once the viewer has copied the lines of the page after into the page found (`CopyAhead()`), the finder keeps that page's `ChapterPage` beside them, and the pager is free.
The finder can then lay out the page before the current one in the pager, one turn at a time (`BeforeStep()`), from a goal that the viewer passes it.
The goal is either down from a place or up to a place, in the chapter that is open: the viewer requests the page that Up would show.
The finder lays the page out as it would after the press, and releases the faces first where more than eight are held and the page after has not been drawn ahead.
When the viewer requests the page before, the finder returns it as it returns the page after (`TakeAhead()`).
When the viewer requests the page after instead, the finder returns that page from the copy, with the `ChapterPage` it kept, and not from the pager.
A search for any other page discards both pages laid out ahead, and so does any change to how pages are laid out.

## The faces of a page drawn ahead

The panel draws the page after from the faces held, also in the gray pass that follows the press, and leaves out a glyph whose face is no longer held.
So [page preparation](page-preparation.md) tells the finder when it begins to draw that page and when the viewer takes or discards the drawing (`DrawnAhead()`).
In between, the finder begins no page ahead that would first release the faces: where more than eight are held, it lays out neither the page before nor the page after, and the viewer requests that page at the press.
A search and `MakeRoomForScreen()` release the faces whatever has been drawn, since another page or a screen then replaces the drawing.

## Laying out a page to count

The viewer counts the pages of the chapter shown, for each page's number ([The book viewer](book-viewer.md#the-lines-above-and-below-a-page)), with the finder's pager.
Once the finder has copied the lines of the page after into the page found, or will not lay that page out, the pager is free (`CanCount()`).
The finder then lays out, one turn at a time, the page of the open chapter that begins at a place that the viewer passes it, as it lays out the page that Down shows (`CountStep()`), and reports the page once it is laid out (`CountedPage()`).
Unlike a page that the finder lays out for the viewer to show, a page laid out to count releases no face, because the panel may still draw the page after from the faces held.
So a count holds every face that the chapter uses, and the viewer gives it up where the image cannot hold them all ([The book viewer](book-viewer.md#the-lines-above-and-below-a-page)).
Counting discards the page before, if the finder laid it out ahead, so the viewer counts first and lays out the page before afterward.
A search, a page laid out ahead, and `Forget()` each abandon the page being counted, and the next call begins it again.

To count another document in the [same section](section-pages.md), `OtherStep()` uses a separate segment reader and pager.
It shares the setter, measures, and scratch space with `CountStep()` while the finder is free to count.
Each turn selects the other document's hyphenation tables for layout and restores the open document's tables before returning.

## A step at a time

The [device reader](fonts.md#built-in-font-partition) installs a font source before the first search.
The finder borrows that source across `Stop()` and `Start()` so it can restore the source after an import.
A step that waits for the font worker can exceed the viewer's turn budget.
`SeekStep()` does one step of finding a chapter or opening it: it reads one record of the bundle, or does one step of the segment reader ([Segments](segment.md)).
`PageStep()` does one step of the pager.
`SeekStep()` and `PagingDone()` each report the state of the search: still searching, the pager laying out the page, the page found, a note found, a chapter that has not been imported yet, no further chapter in the direction of the search, or a page that cannot be laid out again.
When the finder cannot read, open, or lay out a chapter, it logs a line that states the reason.
The viewer steps the finder for a turn's worth of time, about 20 ms, and times opening a chapter and paging separately, as the page's log line reports them.
The finder uses the same [deadline check](architecture.md#the-job-executor) for the neighboring pages and the page count.

## Its limits

- **Memory**: the finder occupies about 6 KB on the device, as part of the viewer, most of it the 4 KB page that a chapter is read through.
  It allocates about 24 KB in the [reader workspace](import-memory.md) or on the heap at `Start()`: the line breaker's nodes, the paragraph setter's records, the pager's entries, and records for 128 lines twice, once for the pager and once for the page found.
  It frees them at `Stop()`, so that the viewer can import a chapter in that memory, and allocates them again at the next `Start()`.
  `Stop()` also closes the open chapter and forgets what was laid out ahead, so the viewer keeps what it needs of the page after itself (`AheadPage()`), and of the chapter's end, before it stops the finder for an import ahead.
  `HasOpen()` tells the viewer whether the finder has a chapter open, which is never the case between `Stop()` and the next search.
- **Flash**: about 12 KB, as compiled for the device.
- **What a book can do to it**: cause a page to be laid out wrong, and nothing worse.
  The finder logs and skips a chapter that it cannot open or lay out, unless the reason is that the card failed a read.

## Tests

Its unit tests write bundles and step the finder as the viewer does.
They share the finder and its books (`tests/support/finder_fixture.h`) with the tests of the [footnotes](footnotes.md#tests).
They check that:

- it skips a chapter with nothing in it;
- it reports a chapter that has not been imported, and finds its page once the chapter is imported, including the page where a book was left;
- it shows a page of a chapter's start only where the start goes on past the page, and otherwise needs the whole chapter: at the chapter's end, at an id that the start does not have, and where the book was left after the start;
- it asks for the start of a chapter for its first page and for an id, for a longer one where the body class is not settled, and for the whole chapter otherwise;
- it lays out ahead only the pages that end before the start does;
- it finds a refused chapter as its note from either side, and finds the note after a chapter that was cut short both down from the chapter's last line and at its end;
- it reports when there is no further chapter in either direction, and when a page cannot be laid out again;
- a page laid out ahead, one turn at a time, is returned as the requested page, and is the same, line for line, as the page laid out on request;
- it finds the first page of the next chapter ahead, and returns it as the requested page at whatever step of the search the viewer requests it;
- any other page that the viewer requests after that search is the page that the finder finds without it;
- it looks for that page once the next chapter is imported, and never where the page after is a note;
- it discards what it laid out ahead when how pages are laid out changes;
- where more faces are held than it keeps, it releases none for a page ahead while the viewer has drawn the page after, and releases them once the viewer has discarded the drawing;
- it finds the page where a book was left in its chapter;
- it finds the page about an id in its chapter, also where it had to wait for the chapter's import, the chapter's last page for an id after all of its text, and the chapter's first page where the chapter does not have the id;
- when the card fails any one read of a search, the finder reports that and skips no chapter, and the same search then finds the page, including the page about an id, and the page where a book was left, under the bundle's text rules and under others.

The book viewer's tests press Up, Right, and Left while the page after the current one is partly laid out ahead, and press Left while the next chapter is being opened or its first page is being laid out, and then check that pages turn as usual.
They also check that the page before, laid out ahead, is the page that Up shows without it, and that Down after it still shows the page after.
The book viewer's tests, which find every page through the finder, check the rest of what it does ([The book viewer](book-viewer.md#tests)).
