# The picture cache

A device can take seconds to decode or draw a picture.
`draw::PictureCache` (`draw/picture_cache.h`) stores the finished pixels in a file on the card, so that the device does this only once for each size at which it shows the picture.

Two callers use it:

- [`PagePictures`](page-pictures.md) stores the pictures of a book's pages.
  Each book has its own file in `/.biblionaut/pictures/`, whose name is the checksum in the name of the book's [bundle](bundle.md).
  So the cache can discard one book's pictures without affecting another's.
- The [drawing viewer](drawing-viewer.md) stores all its drawings and pictures in `/.biblionaut/drawing-pictures`.

## Finding a picture

The cache stores the rows of a picture at the size on the screen, with the level of each pixel packed into 1, 2, 4, or 8 bits.
A `PictureKey` identifies the picture.
It holds the picture's size, the number of levels, its orientation on the panel, and three numbers that identify its source, such as a hash of a file's path, the file's size, and its last-modified time.
If the source changes, the key changes too, and the cache does not find the old picture.

The key does not identify the firmware.
If a later firmware would draw a picture differently, the cache still returns the stored picture.

Each picture in a file belongs to a *list*, and its key contains the number of the list.
`PagePictures` uses the picture's number in the book, so a list usually holds one picture at the sizes at which the viewer has shown it.
A search reads the position of the list's newest picture, and then the headers of the list's pictures, the newest first.
It reads at most `kLooks` headers.
So a search takes no longer in a file with many pictures, and a damaged file cannot prolong it.
The search does not find a picture that is older than those, and the caller has to make the picture again.

### A picture that fits a box

The library shows a cover as large as fits in a box.
The cover's size then depends on the proportions of the original image, and the library should not have to open the EPUB to read them.
So the caller passes the original's size to `BeginWrite()`, and the cache stores that size in the picture's header.
`BeginReadFitted()` takes the size of the box.
It computes from each header how large the original would be in the box, and finds the picture that has exactly this size.
It does not find a picture that the caller stored without the original's size, such as an SVG drawing.

## The file

```
0          the file's header               512 bytes
512        the lists' entries              4 bytes each, in whole sectors
           the pictures, one after another
```

- **The header** holds the number of lists, the owner, and a checksum of the header.
  The owner of a book's file identifies the EPUB: it is the checksum of the EPUB's ZIP directory with the EPUB's length.
  If the owner or the number of lists differs from the caller's, or the header is damaged, the cache empties the file when it next stores a picture.
  So if someone replaces an EPUB with another version, the old version's pictures stay on the card only until the cache stores a picture of the new version.
- **A list's entry** is the position of the newest picture in the list, or 0.
  `ListsFor()` rounds the number of pictures in the book up to a whole sector of entries, and limits it to `kMostLists`.
  In a book with more pictures, some of them share a list.
- **A picture** is a header of one sector, the rows, and zeros up to the end of the last sector.
  The header holds the key, the size of the original, the position of the previous picture in the list, a checksum of the rows, and a checksum of the header.

The cache never removes single pictures to make space.
If a new picture would make the file longer than `kMostFileBytes`, the cache empties the file first.
That limit is enough for more than 20,000 pictures as large as the X4's page.

## Storing a picture

The cache adds a new picture at the end of the file.
It writes the header and the rows, then the entry of the list, and then syncs the file.
Until it writes the entry, no list contains the picture.
If a button press or a power loss interrupts the cache before that, the other pictures are unaffected.
After a button press, the cache writes the next new picture over the unfinished one.
After a restart, it cannot recognize the unfinished picture, and adds the next one after it.

The header contains the checksum of the rows, which the cache knows only after the last row.
If the picture does not fit in the cache's buffer, or replaces a copy (see below), the cache therefore writes the header twice: first as [unlisted](#unlisted-pictures), and again after the last row.

A power loss can also leave an entry that points to a picture that is missing, or damage a sector of entries.
The cache treats such an entry as the end of its list, so the caller makes the pictures of that list again when it needs them.

One of the newest `kLooks` pictures of the list may be a copy with the same key, for example a damaged or an unlisted one.
The cache then writes the new picture over the copy, so the file does not grow.
Until the new picture is complete, its header marks it as unlisted, so a search never returns a mix of the two.
To protect a copy that it still has to read, the caller passes the copy's position to `BeginWrite()`.
`PagePictures` does so for the earlier boxes of a page, which the panel has not shown yet.

## Unlisted pictures

A picture's header can mark the picture as *unlisted*.
A search does not return an unlisted picture, so the caller makes the picture again when it next needs the picture.
The cache marks a picture as unlisted in two cases, besides an unfinished write:

- **The caller may be able to make a better picture later.**
  It passes false to `FinishWrite()`.
  `PagePictures` does this if it had to make a soft picture from [a progressive JPEG](page-pictures.md#progressive-jpegs).
- **The rows are damaged.**
  The checksum covers all the rows, so `ReadRows()` detects the damage only at the last row.
  `ReadRows()` then writes the header again, and marks the picture as unlisted.
  If that write fails, the next read of the picture detects the damage again.

A caller that has a [mark](#resuming-a-read) for the picture can still read it, until the cache stores the picture again.
So if a caller has shown the first rows of a damaged picture, it can read the same rows again.

## Resuming a read

The glyph panel draws a page in bands.
If two pictures are side by side, the panel needs a few rows of the first picture, then a few rows of the second, and so on.
A *mark* lets the caller leave a read and continue it later:

- `Where()` returns a mark for the current position of a read.
- `Stored()` returns a mark for the first row of the picture that the cache has just stored, listed or not.
- `Resume()` continues from a mark.
  If the cache has opened its file again since it made the mark, `Resume()` first reads the picture's header, and fails if the file holds something else there.
  Otherwise, `Resume()` reads nothing.

With a mark for the first row, a caller can read a picture many times after a single search.

The caller tells `Resume()` how many rows it will read before it leaves the picture again.
The cache then reads only the sectors with those rows, because it would have to read any further rows again after the next `Resume()`.
A mark contains the checksum of the rows before it, so the check at the last row covers all the rows.

## Whole sectors

A card reads and writes whole sectors.
To write a part of a sector, the card's driver has to read the sector, change it, and write it back.
So each part of the file begins at a sector boundary, and the cache collects rows in a buffer of a few KB that the caller provides (`GatherIn()`).
It reads and writes as many whole sectors at once as fit in the buffer.
This also allows the X4's driver to transfer the sectors directly to and from the buffer, without a copy.

The cache keeps nothing in the buffer while no picture is open, or between `BeginWrite()` and the first rows.
The caller can use the buffer for something else during that time, as `PagePictures` does.

## The open file

The cache keeps its file open between pictures, because opening a file requires a search of the card's folders.
The handle can become invalid, for example if someone takes out the card and puts it back ([Writes that the card rejects](storage.md#writes-that-the-card-rejects)).
So before the cache uses the handle again, it requests the file's size, which reads nothing from the card, and opens the file again if that fails.

The cache opens the file for reading, and opens it again for writing when it first stores a picture.
FatFS needs a map of a large file's fragments to seek in it quickly, and has the map only if the file is open for reading ([Storage](storage.md)).
Without the map, a seek to the end of a 50 MB file takes about 10 ms on the X4 (calculated from a measurement with a larger file).
`PagePictures` therefore calls `Settle()` when it has finished with a page, which closes the file if it is open for writing.

## Damaged files

The cache checks everything that it reads, so that any sequence of bytes in the file results in a status.
It requires each picture to end before the next newer picture of its list begins.
Otherwise a list could form a loop, or the cache could write one picture over the start of another.

If a caller finds a damaged picture, it makes the picture again: the drawing viewer immediately, and `PagePictures` as [Damaged pictures in the cache](page-pictures.md#damaged-pictures-in-the-cache) describes.

## Tests

```
./build/host/tests/draw_tests --gtest_filter='PictureCache.*:PictureSize.*'
```

The tests in `tests/unit/draw/picture_cache_test.cpp` use a simulated card, which can lose power at any write, return damaged bytes, and fail.
The fuzz target `picture_cache` reads files of arbitrary bytes ([Fuzzing](fuzzing.md)).
