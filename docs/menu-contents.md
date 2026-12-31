# The contents in the book's menu

`reader::MenuContents` (`books/menu_contents.h`) reads the open book's table of contents for the [book viewer's menu](book-menu.md#the-contents): each entry's label and depth, and the place in the book that it leads to.
It reads the entries through the [index of the contents](contents-index.md).
The viewer decides when it reads them, and goes to the place that the reader chooses.

## Reading the entries

- **The viewer builds the index again each time the menu opens**, with `Begin()`, and then calls `ReadUntil()` in its turns until `Reading()` returns false.
  Each call runs at least one index step while entries remain and checks the viewer's deadline between steps with `core::RunSlice`.
  It does so while the panel shows the menu, and the menu takes no press before the index is complete.
- **`Count()` is known at once**: until the index is complete, it is the number that the bundle's header states.
  The menu needs it as it opens, because only a book with a table of contents has Contents in its top list.
- **If the card fails while the viewer builds the index**, the list ends where the index does.
  `ReadUntil()` then logs how many of the book's entries the menu has, and why it does not have the rest.
- **`Label()` and `Depth()` read one entry each time.**
  The menu asks only for the rows that it draws, so drawing a list reads as much from the card however long the contents are.
  An entry that the card fails to read has an empty label.

The viewer also reads the label of the entry that titles the page shown, which the [library](screens.md#the-library) shows in the open book's row.

## Where an entry leads

`Find()` returns a chapter and an id in it, which is empty where the entry points to the chapter's start.
An entry that leads to no chapter, such as a heading over a part's chapters, leads where the first entry nested under it that has a chapter does.
`Find()` looks at no more than 16 entries under it (`MenuContents::kMostUnderHeading`), and returns nothing where none of them has a chapter.

It logs each entry chosen and where it leads: `book: entry 3 of the contents: chapter 2`, with `, at an id` after it where there is one, or `book: entry 6 of the contents: it leads to no chapter`.
Where the card fails to read the entry, or an entry under a heading, it returns nothing and logs that it could not read it, and why.

## Its limits

- **Memory**: 580 bytes on the device, of which the index is 568.
  A label of up to 161 bytes, which is as much as the menu's drawer asks for, and an id of up to 255 are each a string on the heap while the viewer uses it.
- **Flash**: about 2 KB, as compiled for the device.
- **The bundle** must stay open, with no other work in progress in it, from `Begin()` to `Forget()`.

## Checks

The `MenuContents` tests in `tests/unit/reader/menu_contents_test.cpp` write bundles with tables of contents and check that:

- each entry has its label, cut at the length that the menu's drawer asks for, and its depth;
- an entry leads to its chapter and its id, a heading to the first entry under it that has a chapter, also through another heading, and never to an entry beside it or past the 16;
- a card that fails to read an entry, or one under a heading, leaves no place to go to until the file is open again;
- the number of entries is known before they are read, a call whose time is up still reads one step, and a card that fails partway leaves the entries before that point;
- the lines logged are the ones above.

The `BookViewer` tests in `book_viewer_contents_test.cpp` choose entries in the menu and check the pages that the viewer shows.
