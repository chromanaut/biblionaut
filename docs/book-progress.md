# Book progress

The [line below a page](page-chrome.md) shows how far the current page takes the reader through the book.
The [page drawer](page-drawer.md) supplies the character position at the end of the page.
The last page of a chapter includes all of its characters, even when the last line ends before the chapter does.
This measure follows the text through changes of face, size, and margins.
It needs no page counts and makes no changes to the [saved place](place-file.md).

## Calculation

`reader::BookProgress` adds the characters in earlier chapters to the position within the current chapter.
It divides that sum by the number of characters in the book and rounds the percentage down.
For example, a page ending at character 150 in a chapter that follows 100 characters of a 1,000-character book shows 25%.
The last page reaches 100%.
For [time left](reading-stats.md#speed-and-time-left), the viewer also takes the difference between the same total and position, before rounding the percentage.
The difference never falls below zero.
The viewer omits the percentage if the book has no characters or a read fails.

While chapters remain to import, the viewer prefixes the percentage with a tilde, such as "~25%".
Each missing chapter, including one of which only [the start](chapter-import.md#the-start-of-a-chapter) is imported, contributes the uncompressed byte length of its XHTML document from the [bundle](bundle.md) spine, converted to characters at the aggregate rate of the imported documents.
If those documents have no recorded bytes, each byte counts as one character.
Earlier missing chapters contribute to both the position and the total.
The estimate can move in either direction as the importer learns the actual lengths.

Once no chapter remains in the not-imported state, the percentage uses only the characters available in the bundle.
A chapter that the importer cut short contributes the characters it kept.
A refused chapter or a spine item without a document contributes none.
The viewer discards a prepared drawing with an estimate after the last commit and leaves the displayed page alone until the reader turns or redraws it.

## Work and storage

The first estimate reads the chapter records and the corresponding document sizes in runs of up to 128 chapters.
A calculation that starts with a complete book reads only the records before the current chapter.
Each step reads at most 32 records.
The viewer retains the totals and the sums before the current chapter in memory.
Moving to another chapter adjusts the sums over only the intervening records.
Turning pages within a chapter requires no further progress reads.

After each successful import the [shelf importer](shelf-importer.md) supplies the record and document size so the calculation can replace the estimate for that chapter.
If the calculation misses a commit, the bundle sequence changes and the next request rebuilds the sums.
Opening another book drops the old sums.
Progress uses no extra files on the card.

## Tests

Run `build/host/tests/reader_tests --gtest_filter='BookProgress.*:BookViewer.*Progress*:BookViewer.*Percentage*'` after a host build.
The tests check exact and estimated shares, a chapter of which only the start is imported, forward and backward moves, read failures, work per step, and updates during import.
The viewer tests read the glyphs at the right margin and check the change from an estimate to an exact percentage with and without memory on loan to the importer.
