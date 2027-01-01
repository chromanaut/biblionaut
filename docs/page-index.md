# Saved page counts

To count the pages of a chapter, the viewer has to lay out all of them.
Until then, the footer shows no page number.
`PageIndex` (`books/page_index.h`) therefore saves each finished count on the card, with the places where the pages begin, as [`PageCount`](page-preparation.md#counting) keeps them.
In this document, a chapter is one document of the book's spine.
The book viewer combines these counts to [number pages by section](section-pages.md).

The index saves only finished counts, and only the starts that the count keeps for the whole chapter.
[Page preparation](page-preparation.md#saved-counts) decides when to load and save.

## Using the index

Each operation needs the path of the EPUB and a `PageIndexEntry`, which holds the number of documents, the chapter's number and block count, and the [pagination key](pagination-key.md).
If the finder returns no key, do not use the index.

- **`Load()`** reads a count into an empty `PageCount`.
  The `PageCount` stays empty unless the whole record passes the checks.
- **`Save()`** writes a finished count.
  If the card already has the same record, the index writes nothing.
- **`Summarize()`** reads a record without a `PageCount`, to number a section that spans several documents.
  It returns the number of pages, and how many of them begin before a given place.
  If that place is between two saved starts, it returns the least and the most that the second number can be.
  The caller uses these limits to check a [saved rank](contents-places.md).

While an operation returns `kMore`, call `Step()` once in each turn of the loop, and keep the count alive and unchanged.
A step does at most one read, one write, or one sync.
To stop, call `Cancel()`.
If you cancel a save, the card may already have the new record.

After a hit or a miss, `Summarize()` leaves the file open and keeps the directory sector that it read.
The next summary for the same book and layout then needs fewer reads.
Call `Cancel()` after the last summary, because no other object can write to the file while it is open.

`kMiss` means that the card has no valid record for the entry: the file or the record is missing, damaged, or has another key.
`kStoreFailed` means that the card failed, and `StoreStatus()` returns the reason.

For any chapter of the book, a load that finds the file reads one pair of directory sectors, and then the one to nine sectors of the record.
It does not read the chapter itself.
[Timing a page count save](viewer-work-timing.md#timing-a-page-count-save) shows how to measure the steps.

## Files and recovery

The folder `/.biblionaut/page-counts` has one file for each book and layout.
Its name has three parts, separated by dots: the [bundle's name](bundle.md), the number of documents in four hexadecimal digits, and the layout checksum of the key in eight.
When the reader returns to earlier settings, the viewer finds that layout's file again.

The file begins with a directory of the chapters' records.
Each group of up to 124 chapters has two copies of its directory sector, and each copy has a sequence number.
A load uses the newer valid copy ([Storage](storage.md)).
The first save in a file writes the directory's sectors as zeros, one in each step.

A save never overwrites anything that the directory names:

1. It compares the record that the directory names with the count.
   If they are the same, the save only syncs the file, because an earlier save may have failed at its last sync.
2. It appends the new record at the next sector boundary, and syncs.
3. It writes the directory sector over the older copy, and syncs.

A power loss can therefore damage only the sector that the index is writing, and the earlier count stays valid.
A damaged record affects only its chapter.
If one copy of a directory sector is damaged, the other copy may lack the group's last save.

Old records stay in the file, because nothing reclaims their space.
If the card is full, or the file reaches the largest size that the card allows, the save fails and the earlier counts stay.
You can delete these files at any time: the viewer counts again.

## Example

This book has 200 chapters, numbered from 0, and so two groups.
The viewer has counted chapters 7, 8, and 142, in that order.
Chapter 142 has 150 pages, and its record needs two sectors.

```text
Byte offset    512-byte sectors
             +---------------------------------------+
       0     | Group 0, copy A    chapters 0–123     |
     512     | Group 0, copy B    chapters 0–123     |
             +---------------------------------------+
   1,024     | Group 1, copy A    chapters 124–199   |
   1,536     | Group 1, copy B    chapters 124–199   |
             +---------------------------------------+
   2,048     | Chapter 7          starts 1–30        |
   2,560     | Chapter 8          starts 1–60        |
   3,072     | Chapter 142        starts 1–120       |
   3,584     | Chapter 142        starts 121–150     |
             +---------------------------------------+
```

To find chapter 142, the index reads the pair at byte 1,024, and uses the newer valid copy.
The file offset at index 18 (142 − 124) of that copy is 3,072, where the record begins.

Each record begins at a sector boundary, because a later write to a shared sector could damage it.
The record of a chapter of up to 120 pages is therefore 512 bytes, and the longest record is nine sectors.
For a book of 100 such chapters, the file of one layout is about 50 KB.

## Format 1

Numbers are little-endian.
Every sector is a slot (`core::SealSlot()`, `core::SlotIsWhole()`): bytes 0 to 3 give its kind, bytes 4 and 5 the format's version, and bytes 508 to 511 the CRC-32 of the first 508 bytes.

| Offset | Directory sector (`BNPD`) | Record sector (`BNPC`) |
|---|---|---|
| 6 | Group number, 16 bits | Number of the sector in the record, 16 bits |
| 8 | Sequence number, 32 bits | File offset of the record's first sector, 32 bits |
| 12 | 124 file offsets, 32 bits each, 0 for no record | Layout checksum of the key, 32 bits |
| 16 | | Chapter checksum of the key, 32 bits |
| 20 | | Block count of the chapter, 32 bits |
| 24 | | Chapter number, 16 bits |
| 26 | | Page count, 16 bits |
| 28 | | Up to 120 starts, 32 bits each |

Chapters, groups, and sectors are numbered from 0.

A start holds the block in its high 18 bits, and the characters into the block in its low 14 bits.
For a chapter of up to 1,024 pages, the record holds every start.
For a longer chapter, it holds every second, fourth, eighth, or sixteenth start: the closest spacing that needs at most 960 starts.
A chapter can have at most 15,360 pages.

The index accepts a record only if:

- its offset is a multiple of 512, after the directory, and every sector is within the file;
- all of its sectors have the record's offset, the entry's key, chapter, and block count, and the same page count;
- its starts increase, are before the chapter's end, have a character offset below 8,192 (the most characters that a block of a [segment](segment.md) can have), and leave at least one character for each page between them.

These checks cannot show that a start is the beginning of a line.
The viewer therefore compares the pages that it lays out with the saved starts (`PageCount::Fits()`), and counts again if they differ.

## Tests

```
./build/host/tests/reader_tests --gtest_filter='PageIndexTest.*'
```

`tests/unit/reader/page_index_test.cpp` damages records, and interrupts a replacement at each write and sync.
The fuzz target `page_index` ([Fuzzing](fuzzing.md)) loads, summarizes, and saves over arbitrary files, and compares the results with a separate reader of the format.
