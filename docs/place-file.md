# Where a book was left

When someone opens a book again, the [book viewer](book-viewer.md) shows the page at which they left it.
`PlaceFile` (`epub/place_file.h`) saves that place on the card, in a separate file for each book.

## What a place is

A place is a block of a chapter, such as a paragraph, and a number of characters into that block.
It is where the page shown begins.

The book's [bundle](bundle.md) cannot hold the place, because the viewer makes the bundle again whenever a firmware changes how it imports books.
The new bundle can also divide a chapter into different blocks.
So the file records enough to find the place in any bundle of the same book:

- **The book**: the EPUB's size, the time it was last written, and the checksum of its ZIP directory, as the bundle's header page records them.
  A place belongs to a bundle if the size and the checksum match (`PlaceIsOf()`).
  The time does not have to match, because it differs between copies of the same EPUB.
  It also differs between a bundle made on a computer and a bundle made on a device.
- **The text rules** under which the importer made the bundle (`BundleBook::textRules`).
- **The chapter**: the document's index in the book's spine, which is the same in every bundle of the book.
- **The block, and the number of characters into it.**
- **The source position**: where the block began in the chapter's XHTML document, from the segment's index ([Segments](segment.md)).

A bundle made under the same text rules has the same blocks, so `PlaceUnderItsRules()` returns the saved block.
For a bundle made under other rules, the caller searches the chapter for the source position (`SegmentReader::FindSource()`), and `PlaceFromSource()` converts the result to a place:

| In the new bundle | The place |
|---|---|
| A block begins at the source position | The same number of characters into that block |
| No block begins there | The start of the next block, or the chapter's end if there is none |
| The source position is before the first block | The chapter's start |

If the number of characters is past the end of the block, the pager uses the block's last line.

## The file

The file is a slot file (`core/slot_file.h`, [Storage](storage.md)): it has two slots of 512 bytes, and each save overwrites the slot that does not hold the latest place.
If the power fails during a save, the other slot still holds that place.

A slot holds these fields, as little-endian numbers:

| Offset | Bytes | Field |
|---|---|---|
| 0 | 4 | `BNPL` |
| 4 | 2 | the version of the format (`kPlaceFormat`) |
| 6 | 2 | the text rules |
| 8 | 4 | a sequence number, which increases by one with each save |
| 12 | 4 | the EPUB's size |
| 16 | 4 | the time the EPUB was last written (`core::FileInfo::modified`) |
| 20 | 4 | the checksum of the EPUB's ZIP directory |
| 24 | 4 | the chapter |
| 28 | 4 | the block |
| 32 | 4 | the number of characters into the block |
| 36 | 4 | the source position |
| 40 | 468 | zeros |
| 508 | 4 | a CRC-32 of the 508 bytes before it |

`PlaceFile` rejects a slot with another version of the format, so a change to the format loses every saved place.

Even in a slot that matches its checksum, a place can name a chapter, a block, or a number of characters that the bundle does not have.
Code that uses a place must limit it to what the bundle holds.

## Limits

- **The file does not record the font size or the typeface.**
  If the reader changes either, the book opens at the page that begins with the line that contains the place.
- **The segment's index covers only the first 65,536 blocks of a chapter.**
  For a later block, the place records the source position of the last indexed block.
- **Two blocks can have the same source position.**
  This can happen if the importer splits a long paragraph into several blocks, or splits a paragraph at a picture ([Importing a chapter](chapter-import.md)).
  `PlaceFromSource()` then uses the last of these blocks, even if the place was in an earlier one.
  The place is then in the right paragraph, but not exactly where the reader left the book.

## Tests

```
./build/host/tests/epub_tests --gtest_filter='PlaceFile.*:SavedPlace.*'
```

One test cuts the power at each change that a save makes to the card, and requires `PlaceFile` to read the previous place or the new one.
The fuzz target `place_file` reads arbitrary bytes as a file, saves a place over them, and reads the file again ([Fuzzing](fuzzing.md)).
