# The displayed page

The [book viewer](book-viewer.md) can be finding one page while another remains on the panel.
`reader::DisplayedPage` records the book, chapter, page boundaries, note, the reason for the note, contents entry and the percentage at the page's foot when the panel finishes showing a page.
Work on another page leaves the record alone, even when that work has written the next page to the panel's spare plane.

## Returning to a page

A menu or an import notice covers the page as soon as the viewer starts showing it.
A reversal can still return to the recorded page.
If it was covered, the viewer must show it again.
For a note, the viewer makes [its words](book-notes.md) from the chapter, note and reason recorded here.
The [page route](page-route.md) keeps the requests made since the last completed page.

Opening a book starts a fresh route even if the reader chose the same book again.
The previous chapter can still determine the kind of refresh to use.
Retrying the card forgets the previous book altogether.

## The reading position

The viewer keeps a place only for text whose source is known.
A chapter note can be the destination of a reversal, but has no reading position of its own.
A notice that the book could not be opened has no chapter to return to.

## The percentage

The library shows how much of the open book has been read ([The library's index](library-index.md)).
It uses the [percentage](book-progress.md) recorded with the page on the panel, because the viewer may already have worked out the next page's.
A chapter note has no percentage, and neither has a page drawn without the lines above and below it.
The same record keeps the remaining characters for [reading statistics](reading-stats.md#speed-and-time-left).
The chapter count can be available even without a percentage.
A note or opening another book clears both counts.

## Checks

The `DisplayedPage` tests cover a page hidden while another is prepared, a book opened again, a card retry and notes.
The `BookViewer` tests exercise the corresponding reversals, menu choices, saves and sleep screens.
