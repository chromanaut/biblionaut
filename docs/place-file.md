# Where a book was left

`epub/place_file.h` saves a place in a book on the card, in a file that belongs to that book, so that the book can be opened at that place again.
The [book viewer](book-viewer.md) saves the place and opens a book at it.

## What a place is

A place is a block of a chapter and a number of characters into that block, in the [pager's](chapter-pager.md) terms: the page shown begins there.
`PlaceFile` saves the place in a form that a change to importing cannot move, because a bundle is rebuilt whenever importing changes and the place has to survive that.
It consists of:

- **the book**, as the bundle's header page records it: the EPUB's size, when it was written, and the checksum of its ZIP directory.
  A place saved for a different EPUB with the same name (one with a different size or a different checksum) does not match this one.
  The file stores the time the EPUB was written, but `PlaceIsOf()` does not compare it, because a bundle built on a computer records the computer's time for it, a bundle built on a device records the card's, and a copy of the same EPUB has a different one;
- **the text rules** of the bundle the place was saved from (`BundleBook::textRules`, [The bundle](bundle.md));
- **the chapter**, which is the document's index in the book's spine, and so is the same in any bundle of the book;
- **the block, and the number of characters into it**, as they were under those text rules, and **the position in the chapter's source document** of whatever began the block, as the segment's index records it ([Segments](segment.md)).

A bundle of the same book built under the same text rules has the same blocks, so `PlaceUnderItsRules()` uses the saved block as it is, clamped to the chapter's last block.
Under other rules, `PlaceFromSource()` finds the place again by where its block began in the source, from what `SegmentReader::FindSource()` found:

- the block that began at that position, the same number of characters into it;
- where no block begins at that position now, the first block after it, from its start, which may be the end of the chapter;
- and where the position is before the chapter's first block, the start of the chapter.

When the number of characters runs past the end of the block, the pager clamps the place to the block's last line.

## The file

The file holds two slots of 512 bytes, written in turn:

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
Saving a place writes it over the slot that is not the newer whole one, with the next sequence number, and syncs; reading uses the whole slot with the later number.
Sequence numbers wrap around from the largest value to 0, and one number is later than another if it is less than half the range of numbers ahead of it, so they never run out.

Each slot occupies its own sector, so that writing one cannot touch the other: a card rewrites whole sectors, and a sector whose write is interrupted may hold anything afterward.
So a power loss while a place is being saved loses that place and no other.
The file holds two slots instead of being rewritten as a new file each time (`core/file_replacement.h`), because replacing a file takes several operations on a card, each of which changes the folder, whereas saving here changes one sector of the file.

Reading opens the file, reads each slot that the file is long enough to hold, one sector each, and closes the file.
Saving does the same, then writes one sector, syncs once and closes the file.
`PlaceFile` occupies 632 bytes on the device, which hold a slot and a small buffer for the file, and allocates no other memory; it occupies 1.2 KB of flash as compiled for the device.
Whatever bytes a file holds, reading it ends in a status: `kOk` with a place, `kNone` when there is no file or neither slot is whole, and `kStoreFailed` with the storage error.
A place that has been read may name any chapter, block and character count, and the code that uses it must clamp it to what the bundle holds.

## Its limits

- **A place is where a page began, at the font size and in the face it was read in.**
  Neither the size nor the face is saved: when the book is read in another size or face, the page begins with the line that contains the place.
- **For a block past the 65,536th block of a chapter**, which the segment's index does not cover, the place records the source position of the last indexed block.
- **Where two blocks began at the same position in the source**, `PlaceFromSource()` finds a place in the earlier block in the later one, under other rules.
  This happens with the pieces of a paragraph on either side of a picture, and with the blocks that continue a long paragraph, where no tag falls in the earlier block's text before the split ([Importing a chapter](chapter-import.md)).
  So for a paragraph that the other rules split differently, or do not split at all, `PlaceFromSource()` finds the place within the paragraph, the same number of characters into the block it finds, and the pager clamps the place to that block's last line.

## Checked

Its unit tests write and read files on a simulated card and check their bytes one field at a time, with zlib's CRC-32.
They cover:

- the first slot of a new file;
- each save, which writes over the slot that is not the newer;
- a newer slot damaged in any of its fields, where reading uses the older slot;
- sequence numbers that wrap past the largest value;
- a truncated file, and a file that holds other bytes;
- storage that fails;
- a power loss at every change that saving makes, in each of the ways the simulated card can leave what was being written.

They also write a bundle with blocks at chosen source positions, and find places in it again by their source position (`PlaceFromSource()`).

The fuzz target `place_file` ([Fuzzing](fuzzing.md)) reads arbitrary bytes as the file, saves a place over it and reads it again.
