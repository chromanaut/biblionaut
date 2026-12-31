# The words of the notes

The [book viewer](book-viewer.md) shows a note where it has no page of the book to show, and while the reader waits for a chapter or a book to be prepared.
`WordsOf()` and the functions beside it (`reader/book_notes.h`) return the title and the text of each of these notes, and no other code of the reader has any of their words.
The viewer decides when to show a note, and the [menu drawer](menus.md#drawing-a-menu) draws it.
The [library](screens.md#the-library) and the [sleep drawer](sleep-drawer.md) have the words of their own notes.

## What a note says

- **`BookNote` names the note, and `NoteReason` holds why the viewer shows it** (`reader/book_note.h`).
  A chapter that the importer refused or cut short has the reason that the chapter's record in the bundle states.
  A chapter that the viewer could not import now, or a book whose bundle it could not make, has the reason that the [shelf importer](shelf-importer.md) gave.
  A book that the viewer cannot open, or whose page it cannot show, has one of the viewer's own reasons (`NotOpened`).
- **The title names what the note is about.**
  A chapter's note gives the chapter's place in the book's spine and how many chapters the book has, and a book's note gives the book's name as the library lists it.
  The note of a page that the viewer cannot show says only that: "This page cannot be shown".
- **The text states the reason in a sentence**, and what the reader can do where there is something to do.
  The words are for someone who does not know how a book is imported, so the notes call importing "preparing".
- **`PreparingBook()` and `PreparingChapter()` return the words of the notes that stay up while the importer works.**
  A book's note has the book's own title once the importer has read it.

The functions keep nothing.
The viewer asks for the words each time it draws a note, from the note, its reason, and its chapter, and [the displayed page](displayed-page.md) records all three once the panel shows the note.
So when a press the other way returns to a note after the viewer has drawn another one, the panel shows the words of the note that it returns to, and the log line about the note gives that note's reason.
The [book shelf](book-shelf.md) keeps the number of chapters while it opens the same book's bundle again, so the title is right also where the shelf could not open it.

Making the words costs a turn between pages of text nothing, because the viewer makes them only when it draws a note.

## Checks

The `BookNotes` tests in `tests/unit/reader/book_notes_test.cpp` make the words of every note for every reason.
They check that:

- each title names its chapter or its book;
- each text ends as a sentence does, and each reason for which the viewer cannot import a chapter, or open a book, has a text of its own;
- no title or text uses a term of the importer's, such as "import" or "bundle".

The `BookViewer` tests check which note the viewer shows and the words that it draws, also after a press the other way abandons a second note.
