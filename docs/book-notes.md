# The words of the notes

The [book viewer](book-viewer.md) shows a note if it has no page of the book to show.
It also shows a note while the reader waits for the importer to prepare a chapter or a book.
The functions in `books/book_notes.h` return the title and the text of each note.
The viewer decides when to show a note, and the [menu drawer](menus.md#drawing-a-menu) draws it.
The [footnotes](footnotes.md), the [library](screens.md#the-library), and the [sleep drawer](sleep-drawer.md) write their notes themselves.

- **`BookNote` names the note, and `NoteReason` holds the reason for it** (`books/book_note.h`).
  If the importer refused a chapter or cut it short, the chapter's record in the bundle states the reason.
  If the viewer could not import a chapter or make a book's bundle, the reason comes from the [shelf importer](shelf-importer.md).
  If the viewer cannot open a book or show its page, the viewer states the reason itself (`NotOpened`).
- **The title names the chapter or the book.**
  A chapter's title gives its place in the book's spine and the number of chapters, such as "Chapter 2 of 3 cannot be shown".
  A book's title gives the book's name as the library lists it.
- **The text states the reason in a sentence**, and tells the reader what to do if they can solve the problem.
  The reader does not know how the firmware works, so the notes call importing "preparing".
- **`PreparingBook()` and `PreparingChapter()` return the notes that the viewer shows during an import.**
  A book's note contains the title from the EPUB once the importer has read it.

The functions store nothing.
The viewer requests the words each time it draws a note, and [the displayed page](displayed-page.md) records the note, its reason, and its chapter.
If a press returns to an earlier note, the viewer therefore draws the words of that note again.
The [book shelf](book-shelf.md) keeps the number of chapters while it opens the same book's bundle again, so the title is correct even if the shelf fails to open it.

## Tests

The `BookNotes` tests in `tests/unit/reader/book_notes_test.cpp` check the words for every note and every reason.
The `BookViewer` tests check which note the viewer shows.
