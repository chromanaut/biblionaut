# Saved places of contents entries

An entry of a book's table of contents points to a document, and usually to an id in it.
To find where the id is in the imported chapter, the firmware has to search the [segment](segment.md)'s anchor pages.
The [book viewer](book-viewer.md) needs these places to find the page of an entry, to title a page, and to [number pages by section](section-pages.md).

`ContentsPlaces` (`books/contents_places.h`) saves the places on the card, so that the viewer does not have to repeat the searches.
It can also save an entry's *rank*: how many of the chapter's pages begin before the entry's place.

The file is beside the book's [bundle](bundle.md), and has the bundle's name with `.toc` appended.
It holds only hints.
If the file or an entry is missing or damaged, the viewer searches the anchor pages.

## When the places are saved

After the [shelf importer](shelf-importer.md) has committed a whole chapter with ids, it runs [`ChapterTitles`](page-chrome.md#the-title-of-a-pages-part) in the memory of the ZIP window, which the import has finished using.
`ChapterTitles` finds the ids of all the entries that point into the chapter, and saves their places.
It does not save a place for an id that the chapter does not have, or for an id after the chapter's text.
An entry without an id needs no place, because it points to the chapter's start.

The importer opens the cache for writing only when it finds a place to save.
The card opens the file for update or creates it in one call.
The viewer can check for input and elapsed time after the open, the last write, and the close.
Closing the file can write several sectors.

This scan is part of the import, so a reader who waits for the chapter waits for the scan too.
If the reader interrupts it, the chapter stays imported, and the places that the scan has not written stay unsaved.
The viewer itself saves a place only together with a rank.

## When the ranks are saved

A [page count](page-preparation.md#counting) usually knows the rank of an entry.
The count of a long chapter keeps only some of the page starts, so an entry can be between two of them.
In that case, the viewer lays out the missing pages while it is idle, and saves the rank.

The viewer uses a saved rank only if the entry's place, the [pagination key](pagination-key.md), and the chapter's page count match.
The rank must also be possible between the two starts that the count has.
The file has room for one rank for each entry, so a rank for another layout replaces it.

## The file

Each group of 20 entries, in the order of the contents, has one 512-byte sector.
Numbers are little-endian.
The sector is a [slot](storage.md) of kind `BNTP`, version 1, and its sequence field holds the number of the group, from 0.
Bytes 12 to 491 hold 20 rows of 24 bytes, and the last four bytes hold the CRC-32 of the first 508.

| Offset in a row | Bytes | Value |
| ---: | ---: | --- |
| 0 | 4 | Place key |
| 4 | 4 | Block number plus 1, or 0 for no place |
| 8 | 4 | Characters into the block |
| 12 | 4 | Layout checksum of the pagination key |
| 16 | 4 | Chapter checksum of the pagination key |
| 20 | 2 | Page count of the chapter, or 0 for no rank |
| 22 | 2 | Rank |

The place key is a checksum of the book and the chapter as the bundle records them: the EPUB's directory, its package document, the contents, the document's number, the segment's directory and block count, and both versions of the import.
If a later import changed the chapter, the key does not match, and the viewer ignores the place.

`ContentsPlaces` holds one sector in memory, and writes all changes to that sector together.
If the file is too short for a group, it first extends the file by one sector in each step.
If that fails, for example on a full card, the place or the rank stays unsaved.
A power loss during a write can destroy the hints of that one group.

[Clearing a book's cache](book-viewer.md#clearing-the-cache-for-a-cold-tour) deletes this file too.

## Tests

```
./build/host/tests/reader_tests --gtest_filter='ContentsPlaces.*:ChapterTitles.*:BookViewer.*Heading*'
```

`tests/unit/reader/shelf_importer_test.cpp` tests the file, and `tests/unit/reader/chapter_titles_test.cpp` compares the saved places with a separate search for each id.
The `BookViewer` tests cover ranks after a restart and after damage to the file.
