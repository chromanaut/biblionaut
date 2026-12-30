# Saved contents locations

`ContentsPlaces` stores the imported position of a table of contents entry and, when needed, a page count before that position.
The cache sits beside the [bundle](bundle.md) with `.toc` appended to its name.
The bundle and [page index](page-index.md) keep their own formats.
The reader can still use either without this file.

## Writing and reading

After a whole chapter with anchors commits, the [shelf importer](shelf-importer.md) lends its idle ZIP window to `ChapterTitles`.
It walks the contents for that document, finds the ids of up to 48 entries in one reading of the document's anchor pages, and saves the locations it finds.
An entry pointing to the start of a document needs no search.
A missing id and an id beyond the text use the usual lookup rules.
A page that waits for the chapter's import waits for this scan too.
For the longest document of *Ulysses*, with 64 entries, the scan reads the card 8 times and writes 4 sectors.
The reader can abandon the scan at any step without losing the imported chapter.
The locations that the scan has not written by then stay unsaved.
The scan ends before another import can use the ZIP window.

The viewer consults the same locations when choosing a contents entry, finding a title, or trimming a neighboring document for [section numbering](section-pages.md).
A miss falls back to the segment's anchors, which the viewer reads the same way.
An existing bundle needs no conversion.
A document imported before this cache was available can still require anchor searches.

Most page counts already give the exact number of starts before any heading.
For a gap in a sparse count the reader can replay the missing starts in idle time and remember the exact rank at that heading.
If the file is too short to hold that entry, the viewer first extends it, one sector per turn.
The next lookup accepts the rank only for a matching place, both parts of the [pagination key](pagination-key.md), page total, and the range permitted by the retained starts.
An entry keeps one rank, so another layout can replace it without changing the heading location or the page counts saved for other layouts.
No section total is stored.

## File format and recovery

Each group of 20 consecutive entries in contents order occupies one 512-byte sector.
Numbers are little-endian.
The sector uses the [slot format](storage.md), kind `BNTP`, version 1, with the zero-based group number in the sequence field.
Bytes 12 through 491 hold twenty 24-byte rows.
The last four bytes hold the CRC-32 of the preceding 508 bytes.

| Offset in a row | Bytes | Value |
| ---: | ---: | --- |
| 0 | 4 | Location key |
| 4 | 4 | Block number plus one, or zero for an absent entry |
| 8 | 4 | Character offset |
| 12 | 4 | Layout key |
| 16 | 4 | Chapter key |
| 20 | 2 | Document page total, or zero for an absent rank |
| 22 | 2 | Number of starts strictly before the heading |

The location key covers the EPUB directory, package, and contents table checksums, document number, segment directory checksum, block count, and both import versions.
The reader checks the block and character limits before using a position.
As with the page index, a checksum cannot prove a position is an actual line.

An import fills gaps one sector per turn and combines changes to entries in the same sector.
A torn write can discard the hints of that group.
If the card cannot extend the file, the location or rank stays unsaved, and nothing waits for it.
A missing file, failed read, or damaged sector never invalidates the bundle or its completed page counts.
[Clearing a tour cache](book-viewer.md#clearing-the-cache-for-a-cold-tour) also removes this file.

## Tests

Run `build/host/tests/reader_tests --gtest_filter='ContentsPlaces.*:ChapterTitles.*:BookViewer.*Heading*:BookViewer.ImportsTheChapterOfAChosenEntry*:BookViewer.GoesToThePlaceSaved*:TourCache.*'`.
The tests cover group boundaries, interrupted writes, damaged or stale entries, sparse ranks on restart, and clearing a book's cache.
They also compare the saved locations with a separate search for each id, and check that the viewer reads no anchor page where every location is saved.
