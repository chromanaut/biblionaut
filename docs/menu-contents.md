# The table of contents in the book's menu

The [book viewer's menu](book-menu.md#the-contents) lists the entries of the open book's table of contents.
`MenuContents` (`books/menu_contents.h`) reads each entry's label and depth for this list, and finds the place in the book that an entry points to.
It reads the entries through the [index of the contents](contents-index.md), so it does not hold all of them in memory.
The viewer decides when to read, and goes to the place that the reader chooses.

## Reading the entries

The viewer builds the index each time the menu opens.
It calls `Begin()`, and then `ReadUntil()` until `Reading()` returns false.
Each call advances the index at least once and can [yield between steps](architecture.md#time-budgets) when input arrives or time runs out.
The viewer does this work while the panel shows the menu, and the menu handles no press until the index is complete.

- **`Count()`** returns the number of entries from the bundle's header, before the viewer has read any entry.
  The menu needs the number when it opens, because it shows the item Contents only for a book with a table of contents.
- **`Label()` and `Depth()`** read one entry from the card.
  The menu calls them only for the rows that it draws.
  If the card fails, they return an empty label and a depth of 0.

If the card fails while the viewer builds the index, the list has only the entries before the failure.
`ReadUntil()` logs how many entries the list has, and the reason.

The viewer also reads the title of the page shown with `Label()`, for the open book's row in the [library](screens.md#the-library).

## The target of an entry

`Find()` returns a chapter and an id in it.
The id is empty if the entry points to the start of the chapter.

Some entries point to no chapter, such as a heading above the chapters of a part.
For such an entry, `Find()` returns the place of the first entry nested under it that points to a chapter.
It examines at most `MenuContents::kMostUnderHeading` entries, and returns nothing if none of them points to a chapter.

`Find()` logs the chosen entry and its result, or that it could not read the entry, and why:

```
book: entry 3 of the contents: chapter 2, at an id
book: entry 6 of the contents: it leads to no chapter
```

## Limits

- **The bundle** must stay open from `Begin()` to `Forget()`, and the caller must not do other work in it.
- **Memory**: about 0.6 KB, almost all of it for the index.
  Each label and id that the viewer reads is a string on the heap.

## Tests

```
./build/host/tests/reader_tests --gtest_filter='MenuContents.*'
```

`tests/unit/reader/book_viewer_contents_test.cpp` chooses entries in the menu, and checks the pages that the viewer shows.
