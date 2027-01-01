# The displayed page

While the [book viewer](book-viewer.md) finds or draws a page, the panel still shows another page.
`DisplayedPage` (`books/displayed_page.h`) records the page that the panel shows, with its book, its contents entry, and its [progress](book-progress.md).
The viewer updates this record only when the panel has finished showing a page.
Until then, work on the next page does not change the record, even if the viewer has already written that page to the panel.

## Kinds of page

`BookPage` (`books/book_page.h`) is a page that the viewer shows or prepares.
It holds the chapter, the place of the page's first line, and the place after its last line.
For a [note](book-notes.md), it also holds the kind of note and the reason for it.
There are three kinds of page:

- **Text**: lines of a chapter that the pager laid out.
- **A note about a chapter**: for example, the importer refused the chapter or cut it short.
  The viewer shows the note as a page of the book, so the reader can turn from it to the next and the previous page.
- **No page**: the viewer is opening a book, or shows a note about the whole book.
  The reader cannot turn the page.
  The `BookPage` still holds the chapter of the previous page.
  If the panel shows a page of that chapter, the viewer shows the note with the refresh of a page turn.

`OfText()`, `OfNote()`, and `None()` each make one kind, and no function changes a `BookPage` later.
So a page cannot contain a part of an earlier page, such as the reason for a note.

## Returning to a page

A menu or a notice about an import covers the page as soon as the viewer begins to show it.
The record of the page stays, so the viewer can still return to the page, but it must then draw and show the page again.
For a [note](book-notes.md), the viewer writes the text again from the recorded kind and reason.
The [page route](page-route.md) holds the requests that the viewer has begun since the panel last showed a page.

After the viewer opens a book, even the same book again, it cannot return to the recorded page.
It still uses the page to choose the kind of refresh.
If the viewer tries the card again after a failure, it forgets the record.

The viewer saves a reading position only for a page of text.
It can return to a note about a chapter, but saves no position for the note.

## The percentage

The library shows [how much of the open book](library-index.md) the reader has read.
It uses the [percentage](book-progress.md) in this record, because the viewer may already have calculated the percentage of the next page.
The record has no percentage for a note, or for a page that the viewer draws without a header and a footer.

The record also holds the numbers of characters that remain in the chapter and in the book, for the [reading statistics](reading-stats.md#speed-and-time-left).
The record can have the number for the chapter even if it has no percentage.
The record drops both numbers when the panel shows a note, or when the viewer opens a book.

## Tests

```
./build/host/tests/reader_tests --gtest_filter='BookPage.*:DisplayedPage.*'
```

The `BookViewer` tests cover returning to a page, menus, saved positions, and sleep screens.
