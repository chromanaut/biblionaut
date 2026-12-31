# Saved chapter counts

`reader::PageIndex` stores a completed [chapter count](book-viewer.md) and the page starts that `PageCount` keeps for the whole chapter.
Here a chapter is one spine document.
The viewer combines these records to [number pages by section](section-pages.md) without saving a second set of counts.
[Page preparation](page-preparation.md#saved-counts) schedules the lookup and save with the book viewer.
It saves no unfinished counts, temporary starts within a stretch, or reading positions.

## Using the index

Pass the EPUB path and a `PageIndexEntry` with the spine length, chapter number, block count, and both parts of the [pagination key](pagination-key.md) for that open chapter.
Skip the index if the finder cannot supply a key.
A zero checksum is a valid key.

`Load` needs a reset `PageCount`.
`Save` needs a completed count for that chapter and end, including a count that has paused a nearby lookup.
Keep the count alive and unchanged while the operation returns `kMore`.
Call `Step` once per turn until it finishes, or call `Cancel` to close the file and stop.
A new operation cancels any previous one and, except for a summary after a summary, closes the file.
Cancellation can leave a save on the card if the directory write already reached it.

`Summarize` checks the same sectors and starts using only the index buffers.
It returns the document total and the number of page starts strictly before the requested place.
A gap between retained starts can leave that second value unknown.
In that case the summary gives inclusive bounds for checking a [saved heading rank](contents-places.md).
The summary stays empty until the entire record passes validation.
After a hit or a miss, `Summarize` leaves the file open and keeps the directory sector that it used.
The next summary of the same book and layout does not open the file again, and reads the directory again only for a chapter in another group.
A caller that has finished with the summaries calls `Cancel`, because nothing can save to a file that is open.

A load returns `kOk` only after it checks every sector of the record and all its starts.
A missing file, an incomplete record, a different key, or a failed format check returns `kMiss`.
A card error returns `kStoreFailed` and `StoreStatus()` gives the reason.
An invalid request returns `kInvalid`.
After a miss, failure or cancellation the destination remains reset.

Each step makes at most one read, write, or sync.
A lookup that opens the file reads one pair of directory sectors and one to nine record sectors, regardless of the number of chapters before this one.
The pair takes 1,024 bytes of memory.
The index reuses one of those sectors to transfer the record and decodes directly into the count's 4 KB array.
A load reads no chapter blocks.
The [viewer timing guide](viewer-work-timing.md#timing-a-page-count-save) explains how to measure file and directory work separately from these transfers.

## Files and recovery

The folder `/.biblionaut/page-counts` holds one file per book and layout.
The name consists of the [bundle name](bundle.md), the spine length in four hexadecimal digits, and the layout key in eight, separated by dots.
The spine length fixes the space the directory needs.
A replacement book with another spine length uses a separate file.
Returning to a previous layout finds its file again.

The directory takes two 512-byte sectors per group of 124 consecutive chapters, including the final short group.
The first save fills the directory with zeros one sector per step.
Each group has two copies of its offsets.
A lookup reads the pair at byte `1024 * (chapter / 124)` and uses the newer whole copy under the [slot sequence rules](storage.md).
A missing offset means the chapter has no count.

A save compares the current record with the completed count.
For an exact match it syncs without writing, so a retry after a failed sync can confirm the previous write.
Otherwise it appends a fresh record at the next sector boundary and syncs it.
It then writes the updated directory group over the older or invalid copy and syncs again.
An interrupted write can spoil the sector it touches.
The previous directory copy and the records it names still occupy separate sectors.
A corrupt record affects only that chapter.
If one directory copy fails its checksum, the other copy may lack the group's most recent update.
Losing both copies loses access to that group's records.

The file retains superseded and interrupted records.
A record costs 512 bytes for up to 120 starts and at most 4,608 bytes.
At the card's file size limit or when the card fills up, saving fails and leaves earlier counts in place.
Deleting an index discards only reproducible counts.

## Example file

A 200-chapter book needs two groups of offsets.
The diagram shows the file after visits to chapters 7, 8, and 142, in that order, with chapter numbers starting at zero.
Chapter 142 has 150 pages and needs two record sectors.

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

To find chapter 142, read the pair at byte 1,024 and take offset number 18 from the newer valid copy.
It points to byte 3,072.
The two record sectors there supply all 150 starts without a read of chapter 7 or 8.

## Space on the card

Each layout has its own directory.
The table assumes one completed record per chapter with at most 120 starts each, no replacements, and no interrupted writes.
Sizes exclude file system overhead.

| Chapters | Directory | Records | Total per layout |
|---:|---:|---:|---:|
| 10 | 1 KiB | 5 KiB | 6 KiB |
| 50 | 1 KiB | 25 KiB | 26 KiB |
| 100 | 1 KiB | 50 KiB | 51 KiB |
| 455 | 4 KiB | 227.5 KiB | 231.5 KiB |
| 1,000 | 9 KiB | 500 KiB | 509 KiB |

For larger records, divide the number of retained starts by 120 and round up to whole sectors.
A 1,024-page chapter takes nine sectors.
A 5,762-page chapter keeps every eighth start, so its 721 starts take seven sectors.
A partial sector costs the same as a full one because a later write to the same sector could damage the earlier record.

## Format 1

Numbers are little-endian.
Every sector uses `core::SealSlot` and `core::SlotIsWhole`.
Bytes 0 through 3 give the kind, bytes 4 and 5 the format version, and bytes 508 through 511 the CRC-32 of the first 508 bytes.

| Offset | Directory sector (`BNPD`) | Record sector (`BNPC`) |
|---|---|---|
| 6 | Group number, 16 bits | Sector number within the record, 16 bits |
| 8 | Sequence number, 32 bits | File offset of the record's first sector, 32 bits |
| 12 | 124 file offsets, 32 bits each, zero for absent | Layout key, 32 bits |
| 16 | | Chapter key, 32 bits |
| 20 | | Chapter block count, 32 bits |
| 24 | | Chapter number, 16 bits |
| 26 | | Page count, 16 bits |
| 28 | | Up to 120 packed starts, 32 bits each |

Chapter, group, and sector numbers start at zero.
The index accepts only aligned record offsets beyond the directory and checks that each sector fits in the file before reading it.
All sectors in a record must agree on the record offset, keys, chapter, block count, and page count.

The page count determines the spacing.
Up to 1,024 pages the record holds every start.
For longer chapters it holds every second, fourth, eighth, or sixteenth start, using the smallest spacing that fits 960 starts.
The limit is 15,360 pages.
Each start gives the block in its high 18 bits and the character offset in its low 14 bits.
The offset must be below 8,192, the [segment](segment.md) limit.
Starts must increase, precede the chapter end, and leave room for the pages between them.

These checks cannot establish that a start names an actual line in its block.
`PageCount::Fits` compares a reliable page filled downward from a known start with the next known boundary.
When intermediate starts are missing, the page must end before the end of the stretch.
A jump inside a counted page, an upward fill, or a cut-short page cannot establish the next boundary.
The pager must still check each position it uses.

## Checks

Run `build/host/tests/reader_tests --gtest_filter='PageIndexTest.*'` for storage, lookup, and power-loss tests.
The tests exercise every spacing, damage records with and without recomputing checksums, and interrupt each write and sync of a replacement.
The tests and the fuzz target check in every step that it makes at most one read, one write, or one sync, of at most two sectors (`tests/support/page_index_step.h`).
Run `tools/fuzz.py page_index` to [fuzz](fuzzing.md) the reader and the next save over arbitrary files.
The target compares what `Load` and `Summarize` find with a plain reading of the same file by its format.
