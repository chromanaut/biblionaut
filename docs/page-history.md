# Page history

When a reader turns back a page, the [book viewer](book-viewer.md) tries to show the same lines again.
For example, the [page chooser](page-chooser.md) may have ended a page early to keep a heading with the paragraph below it.
Filling the page upward from the heading could bring an extra line onto the page.

## Which pages the viewer remembers

The viewer calls `reader::PageHistory::Remember()` once the panel shows a page of the book.
It leaves out notes and pages skipped on the way to another page.
A fixed array holds 32 ranges, each with its chapter, first line, line after the last, direction of layout, and whether it ends a whole chapter.
A second visit to the same range leaves its original record in place.
When the array fills, each new range replaces the oldest.

## Turning back

`Before()` searches from newest to oldest for a range in the same chapter that ends where the current page starts.
At the start of a chapter it accepts only the last page of the chapter immediately before it, and only if the importer read that chapter whole.
This lets the reader reach the note at the end of a chapter that was cut short.

For a match, the [page finder](page-finder.md) fills the page down from its first line or up from its end, just as it did before.
Otherwise the viewer shows the [counted page](page-preparation.md#the-page-that-holds-a-line) that holds the line above.
Without a count it asks the finder to work backward from the current page or to open the preceding chapter at its end.
The viewer clears the history with `Clear()` when the book, type size, typeface, alignment, or margin changes.
