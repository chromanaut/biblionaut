# Page history

When the reader turns back, the [book viewer](book-viewer.md) tries to show exactly the page that the reader saw before.
The page's position alone is not enough for this.
The [page finder](page-finder.md) can lay out a page down from its first line or up from its last line, and the results can differ.
For example, the [page chooser](page-chooser.md) may have ended a page early to keep a heading with its paragraph.
If the finder then filled the page upward from the heading, an extra line could fit at the top.

`PageHistory` (`books/page_history.h`) therefore records the pages that the panel has shown, with the direction in which the finder laid out each one.
The [page route](page-route.md) owns the history.

## Which pages it records

The viewer calls `Remember()` when the panel has shown a page of text.
It does not record notes, or pages that a later press skipped.
Each record has the chapter, the first line, the line after the last, the direction of layout, and whether the page ends a whole chapter.

The history keeps the last `PageHistory::kCapacity` different pages.
When it is full, a new page replaces the page that it recorded first.
If the reader visits a page again, its record keeps its position in this order.

## Turning back

`Before()` searches from the newest record to the oldest, for a page of the same chapter that ends where the page shown begins.
For the first page of a chapter, it searches for the last page of the previous chapter.
It accepts that page only if the importer imported that chapter whole.
A chapter that was cut short ends with a [note](book-notes.md), which the viewer must show first.

If it finds a page, the page finder lays the page out again in the same direction.
Otherwise, the viewer shows the [counted page](page-preparation.md#the-page-that-holds-a-line) that holds the previous line.
If there is no count, the finder fills a page upward from the page shown, or opens the previous chapter at its end.

The viewer clears the history when it opens a book, and when the layout changes, for example with the type size or the margins.
