# Book progress

The [line below a page](page-chrome.md) shows what percentage of the book the reader has read at the end of the page.
`reader::BookProgress` (`books/book_progress.h`) calculates it from characters instead of pages.
The percentage at a place in the text therefore stays the same when the reader changes the face, the size, or the margins, and the viewer does not have to count pages first.

## Calculation

`BookProgress` adds the characters in the earlier chapters to the character position at the end of the page, and divides the sum by the characters in the book.
The [page drawer](page-drawer.md) supplies the position, which on the last page of a chapter is the chapter's full length.
`BookProgress` rounds the percentage down, so only the end of the book is 100%.
For example, a page that ends at character 150 of a chapter shows 25% if the book has 1,000 characters and 100 of them are in earlier chapters.
For the [time left](reading-stats.md#speed-and-time-left), `BookProgress` also returns the number of characters after the page.
If the book has no characters, or if a read fails, the line shows no percentage.

Until every chapter is imported, the percentage is an estimate, and the line shows a tilde before it, such as "~25%".
The [bundle](bundle.md) does not know the length of a chapter that is not imported, or of which only [the start](chapter-import.md#the-start-of-a-chapter) is imported.
`BookProgress` estimates it from the size in bytes of the chapter's XHTML document, which is in the bundle's spine.
It multiplies that size by the average number of characters per byte in the imported chapters, or by one if those have no recorded bytes.
The estimate can therefore go up or down as the importer adds chapters.

After the last import, the percentage counts only the characters in the bundle.
A chapter that the importer cut short counts with the characters that the importer kept.
A chapter that the importer refused, and a spine item that is not a document, count as zero.
If the viewer has already drawn the next page with an estimate, it discards that drawing.
It does not refresh the page shown, which keeps its tilde until the viewer draws it again.

## Reading the records

`BookProgress` works in steps, and each step reads at most `kRecordsPerStep` records.
It reads the chapter records of `kRunChapters` chapters, and then the spine records of the same chapters, because alternating between the two tables would cost more reads from the card.

- For an estimate, it reads the records of the whole book.
  If every chapter is imported, it reads only those before the current chapter.
- It keeps the sums in memory.
  When the reader turns to another chapter, it reads only the records between the two chapters, and within a chapter it reads nothing.
- After each import, the [shelf importer](shelf-importer.md) passes the chapter's record and document size to `Imported()`, which replaces the estimate for that chapter without a read.
  If `BookProgress` misses an import, the bundle's sequence number differs, and the next `Begin()` reads the records again.

It writes nothing to the card.

## Tests

```
./build/host/tests/reader_tests --gtest_filter='BookProgress.*:BookViewer.*Progress*:BookViewer.*Percentage*'
```
