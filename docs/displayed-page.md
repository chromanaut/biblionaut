# The displayed page

The [book viewer](book-viewer.md) can be finding one page while another remains on the panel.
`reader::DisplayedPage` records the book, the page, its contents entry, and the percentage at the page's foot when the panel finishes showing a page.
Work on another page leaves the record alone, even when that work has written the next page to the panel's spare plane.

## What a page is

`reader::BookPage` is the page that the viewer shows or prepares, and the page that `DisplayedPage` records.
It holds the chapter, the place of the first line, and the place of the line after the last.
For a [note](book-notes.md), it also holds which note it is and the reason for it.
There are three kinds:

- **Text**: the lines of a chapter that the pager laid out.
- **A note about a chapter**: the importer refused the chapter or cut it short, or could not import it now.
  The note takes the place of a page, so the buttons go from it to the pages around it.
- **No page**: the viewer is opening a book, or shows a note about the whole book.
  The buttons that move through a book do nothing.

One function makes each kind (`OfText()`, `OfNote()`, and `None()`), and nothing changes a part of a page later.
So a page never holds a part of the page before it, such as the reason for a note.

Without a page, a `BookPage` still holds the chapter of the page before.
If the panel shows a page of that chapter, the viewer shows the note about the book with the refresh of a page turn.

## Returning to a page

A menu or an import notice covers the page as soon as the viewer starts showing it.
A reversal can still return to the recorded page.
If it was covered, the viewer must show it again.
For a note, the viewer makes [its words](book-notes.md) from the page recorded here.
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

The `BookPage` tests cover each kind of page, and what counts as the same text.
The `DisplayedPage` tests cover a page hidden while another is prepared, a book opened again, a card retry, and notes.
The `BookViewer` tests exercise the corresponding reversals, menu choices, saves, and sleep screens.
