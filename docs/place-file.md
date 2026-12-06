# Where a book was left

`epub/place_file.h` keeps a place in a book on the card, in a file of the book's own, so that the book can be opened there again.
The [book viewer](book-viewer.md) is what saves one and opens a book at it.

## What a place is

A place is a block of a chapter and so many characters into it, the [pager's](chapter-pager.md) terms: the page shown begins there.
It is saved in a form that a change to importing cannot move, since a bundle is made again whenever importing changes and the place is to outlive that:

- **the book**, as the bundle's header page has it: the EPUB's size, when it was written, and the checksum of its ZIP directory.
  A place of another EPUB of the same name is no place in this one: one of another size or another checksum.
  When the EPUB was written is kept but not looked at, since a bundle made on a computer has the computer's time for it and one made on a device the card's, and the same EPUB copied has another;
- **the text rules** of the bundle it was saved from (`BundleBook::textRules`, [The file a book is imported into](bundle.md));
- **the chapter**, which is the document's place in the book's spine, and so the same in any bundle of the book;
- **the block, and so many characters into it**, as they were under those rules, and **where in the chapter's source document** whatever began the block began, as the segment's index has it ([A chapter's bytes](segment.md)).

A bundle of the same book made under the same text rules has the same blocks, and the block is taken as it is (`PlaceUnderItsRules()`), held to the chapter's last.
Under other rules it is found again by where it began in the source (`PlaceFromSource()`, after `SegmentReader::FindSource()`): the block that began there, so far into it; where none began there now, the first block after, from its start, which may be the chapter's end; and before the chapter's first block, the chapter's start.
A place so far into a block is held to the block's last line by the pager.

## The file

Two slots of 512 bytes, written in turn:

| Offset | Bytes | What |
|---|---|---|
| 0 | 4 | `BNPL` |
| 4 | 2 | the version of the format, 1 |
| 6 | 2 | the text rules |
| 8 | 4 | a sequence number, one more with every place saved |
| 12 | 4 | the EPUB's size |
| 16 | 4 | when it was last written (`core::FileInfo::modified`) |
| 20 | 4 | the checksum of its ZIP directory |
| 24 | 4 | the chapter |
| 28 | 4 | the block |
| 32 | 4 | how many characters into it |
| 36 | 4 | where in the source document it began |
| 40 | 468 | zeros |
| 508 | 4 | a CRC-32 of the 508 bytes before it |

Numbers are little-endian.
A place is saved over the slot that is not the newer whole one, with the next sequence number, and synced; reading takes the whole slot with the later number.
Numbers count on past the last there is to 0, and one is later than another if it is less than half the numbers on from it, so they never run out.

Each slot is a sector of its own, so that writing one cannot touch the other: a card rewrites whole sectors, and one that is cut short may be left holding anything.
So the power going while a place is saved loses that place and no other.
It is a file of two slots and not one written afresh each time (`core/file_replacement.h`), since that is several steps on a card, each of them changing the folder, where saving here changes a sector of the file.

Reading opens the file, reads each slot the file is long enough to hold, a sector each, and closes it.
Saving does the same, then writes one sector, syncs once and closes it.
`PlaceFile` is 632 bytes on the device, a slot and a small buffer for the file, and asks for no other memory; it is 1.2 KB of flash, as compiled for the device.
Whatever the bytes of a file are, reading it ends in a status: `kOk` with a place, `kNone` where there is no file or neither slot is whole, and `kStoreFailed` with how storage failed.
A place read may name any chapter, block and characters, and whoever uses one holds it to what the bundle has.

## Its limits

- **A place is where a page began, at the size and in the face it was read in.**
  Neither is saved: read in another, the page begins with the line that holds the place.
- **The place of a block past the 65,536th of a chapter**, which the segment's index does not have, is saved with where the last that is indexed began.
- **Where two blocks began at the same place in the source**, as the pieces of a paragraph around a picture can, and as the blocks a long paragraph is carried on in do where no tag is among its text ([Importing a chapter](chapter-import.md)), a place in the earlier is found under other rules in the later.
  So a place in a paragraph that other rules cut otherwise, or not at all, is found in the paragraph, so far into the block found, and held to its last line.

## Checked

Its unit tests write and read files on a simulated card and look at their bytes a field at a time, with zlib's CRC-32: the first slot of a new file, each place over the slot that is not the newer, the older slot read when the newer is not whole in any of its fields, the numbers counting on past the last, a file cut short or of other bytes, storage that fails, and the power going at every change saving makes, in each of the ways the simulated card can leave what was being written.
A bundle written with blocks at chosen places in the source has places found again in it by their source.

The fuzz target `place_file` ([Fuzzing](fuzzing.md)) reads any bytes as the file, saves a place over it and reads again.
