# Page pictures

`PagePictures` (`books/page_pictures.h`) makes the pictures of a page, and supplies their pixels to the [glyph panel](glyph-panel.md), which draws the page for the e-ink panel.
The [book viewer](book-viewer.md) uses it for a book's pages and for the cover on the sleep screen, and the [library](library-cover.md) uses it for its covers.

Decoding and scaling a picture can take far longer than a page turn: an X4 takes 13 seconds for a photograph of 4 megapixels in a PNG.
The X4's panel also needs the rows of a page with grays more than once: for black and white, again for the grays, and sometimes a third time ([Showing a page](glyph-panel.md#showing-a-page)).
So `PagePictures` makes each picture once, at the size and in the gray levels that the page needs, and stores the result on the card in the book's [picture cache](picture-cache.md).
The glyph panel gets the rows from there, and a later visit to the page needs no decoding.
The cost is that the viewer shows a page for the first time only after its pictures are made, unless it had the time to [prepare the page](page-preparation.md) ahead.

## Boxes and bitmaps

The [page drawer](page-drawer.md) adds each picture of a page in one of two ways:

- **A box** (`Add()`) is an area of the page that the glyph panel fills with the picture's rows from the cache, each time it draws the page.
  A page has at most `kMostPictures` boxes.
- **A bitmap** (`AddBitmap()`) holds all the pixels of a small picture, such as an [inline picture](chapter-pager.md) in a line of text or a cover in the library.
  `PagePictures` fills the bitmap before the viewer shows the page, in the memory that also holds the bitmaps of the page's drop caps and list markers.
  The glyph panel draws a bitmap as it draws a glyph, so a page with many small pictures costs no reads from the card while the panel shows it.
  A symbol that the page shows many times at one size needs only one bitmap.

`AddBitmap()` accepts at most `kMostBitmaps` different pictures for a page, and rejects a picture that is larger than `kLargestBitmap` on a side or does not fit in the rest of the memory.
The drawer then adds the picture as a box, and leaves its space blank if the page has no box left.

`AddFitted()` adds a box for a picture whose size the caller does not know, such as a book's cover.
`PagePictures` makes the picture as large as fits in the box, and the cache can find it again by the size of the box, without the EPUB.

## The book's EPUB

A bundle holds no pictures, only the position of each picture's file in the EPUB ([The bundle](bundle.md)).
`PagePictures` opens the EPUB only for a picture that the cache does not have, so it can show the cached pictures even if the EPUB is no longer on the card.

The viewer passes the path of the EPUB that the [book shelf](book-shelf.md) found.
`BookEpub` (`books/book_epub.h`) checks the length before opening the file at that path.
Later steps locate the [ZIP directory](zip.md) and verify its checksum against the bundle one block at a time.
It does not compare the time at which the file was written, because a bundle can be made on a computer, which records that time in another form than the device does.

`BookEpub` checks the file once, and keeps it open for the book's other pictures.
It closes the file when `PagePictures` frees the memory for making pictures ([Memory](#memory)), and checks it again for the next picture, because the file can change while it is closed.
If the file is missing or is another EPUB, `BookEpub` does not look at that path again until `PagePictures` has freed this memory.

The library also shows the cover of a book that has no bundle yet.
For such a book, it passes an `EpubCover` (`books/epub_cover.h`), which holds the same facts about the EPUB and its cover.

The cache finds a picture by these facts: its number in the book, its size on the page, the panel's number of gray levels, the checksum of the EPUB's ZIP directory, and the position, the size, and the checksum of the picture's file in the EPUB.
All of them stay the same when the viewer makes the bundle again from the same EPUB, so the cached pictures stay valid.

## Making a picture

`PagePictures` reads the picture's record from the bundle and looks for the picture in the cache.
If the cache does not have it, `PagePictures` reads the picture's header from the EPUB.
`draw::PictureMaker` then decodes, scales, and dithers the picture ([Making a picture](pictures.md#making-a-picture)), and `PagePictures` stores each row in the cache.

The ZIP reader checks an entry's checksum only at the end of the entry, and a picture's decoder can stop before that, for example before a comment at the end of a JPEG.
So `PagePictures` reads the rest of the entry before it completes the picture in the cache.
Otherwise a picture made from wrong bytes would stay in the cache for good, because the cache finds it by the checksum that the EPUB records for the right bytes.
If the checksum is wrong, `PagePictures` leaves the picture's space blank.
It does not record the failure, because the card may return the right bytes at the next visit to the page.
So it decodes a picture that is damaged in the EPUB itself again at every visit.

### Progressive JPEGs

A progressive JPEG consists of several *scans*, each of which covers the whole picture and adds detail to it.
To make the picture a row at a time, the decoder has to read all the scans side by side, but a compressed ZIP entry can only be read from its start.
So `PagePictures` first copies the JPEG from the EPUB to the file `scans.tmp` on the card, and removes the file once the picture is made or the viewer leaves the page.
After a power loss, the file stays on the card until the next copy overwrites it.

If the JPEG is larger than `kMostCopyBytes`, or the card cannot store the copy, `PictureMaker` reads only the first scan, directly from the EPUB.
That scan holds one value for each block of 8 by 8 pixels, so `PictureMaker` has the picture only at an eighth of its width and height.
If the page shows the picture larger than that, `PictureMaker` enlarges it, and it looks soft.
If the card could not store the copy, `PagePictures` stores the soft picture *unlisted*: the cache does not find it at the next visit to the page, so `PagePictures` tries the copy again ([Unlisted pictures](picture-cache.md#unlisted-pictures)).

### Drawings

A picture in an SVG file is a drawing, and `draw::DrawingMaker` makes its rows instead of `PictureMaker` ([Making a drawing](svg.md#making-a-drawing)).
`DrawingMaker` reads the whole file before it outputs a row, so a wrong checksum stops it before `PagePictures` stores anything.
It records the outlines of a large drawing in `scans.tmp`, and draws the picture from that recording, one band at a time.

## Supplying the rows

The glyph panel draws a page in bands of 16 rows, and calls `Row()` for each row of a box in the band ([Showing a page](glyph-panel.md#showing-a-page)).
`PagePictures` keeps a mark for each box, which records where the box's rows are in the cache's file, so it does not search the file while the panel shows the page.

If two boxes are side by side, the glyph panel requests 16 rows of one, then 16 rows of the other, and so on down the page.
Each time the glyph panel leaves a box, `PagePictures` records in the box's mark how far it has read.
It continues from there when the glyph panel returns to the box, instead of reading the box from its first row again ([Resuming a read](picture-cache.md#resuming-a-read)).

## Damaged pictures in the cache

The cache has one checksum for all of a picture's rows, so it detects a changed byte only at the last row, after it has returned the others.
It then stops listing the picture, and `PagePictures` makes the picture again:

- **For a bitmap, at once**, because the viewer has not shown the page yet.
  If the new picture is damaged too, `PagePictures` leaves its space blank until the next visit to the page.
- **For a box, at the next visit to the page**, because the glyph panel has already used the other rows by the time the cache detects the damage.
  The X4's panel requests the rows again later in the same refresh, for the grays and to record what it shows.
  The refresh of the next page drives only the pixels that differ from that record ([The panel's two planes](panel-and-buttons.md#the-panels-two-planes)), so different rows in the record would leave traces of the picture on the next page.
  `PagePictures` therefore returns the same rows again during this visit, and only the last row stays blank.

## Pictures that are not shown

If `PagePictures` cannot show a picture, the picture's space on the page stays blank.
`Note()` returns the reason for a box, and `Bitmap()` returns a record that holds the reason for a bitmap, in words for the viewer's log.
These are the reasons:

- The EPUB is missing, or is not the one that the bundle records.
- The EPUB does not contain the file, or the file is damaged.
- The file is not a JPEG, a PNG, a GIF, or an SVG.
- `PictureMaker` or `DrawingMaker` rejects the file, for example an interlaced PNG or a picture with too many pixels.
- The picture in the cache is damaged (above).
- The card fails, the cache cannot store the picture, or there is not enough memory.
- `AddFitted()` added an SVG file.
  A cover in an SVG file usually holds its picture as an `image` element, which `DrawingMaker` does not draw.

[Limits](limits.md#pictures) lists the limits on size, and the main kinds of picture that Biblionaut does not show.

## Memory

`PagePictures` needs about 5 KB to supply rows from the cache, and a little over 100 KB more to make a picture.
Most of that is a window of 32 KB for the ZIP reader, a window of 32 KB for the picture's decoder, and the room for the decoded rows.

A device without PSRAM reserves this memory when the viewer starts, in the [reader workspace](import-memory.md#reader-workspace), which the importer also uses.
So the viewer calls `GiveBackMemory()` before an import, and `PagePictures` takes its buffers from the workspace again when it next needs them.
On other devices, `PagePictures` allocates its buffers on the heap.

Once the page's pictures are made, other code can use a part of the workspace while the glyph panel still calls `Row()`.
`ReleaseDecoderMemory()` frees that part, and closes the EPUB.
The [font worker](fonts.md#built-in-font-partition), which draws glyphs from font files, works there.

The room for decoded rows grows with the width of the page (`RowBytesFor()`).
It holds the rows of a JPEG that is twice as wide as the page and stores its colors at half the resolution of its brightness (4:2:0).
The decoder reads a wider JPEG at a half, a quarter, or an eighth of its size, which is still at least as wide as the page.
The PNG and GIF decoders cannot reduce a picture, so `PagePictures` does not show a PNG or a GIF whose rows do not fit.

## Steps

`PagePictures` works in steps, so that the firmware's loop keeps running.
`BeginMaking()` starts the work, and the caller then calls `Step()` or `MakeUntil()` until it returns false.
A step does one small part of the work, such as reading or writing up to 4 KB of a file, or making the next row and storing it.
The steps that begin and complete a picture do a little more, because the cache then also searches its file, or writes the last rows and syncs the file ([Storing a picture](picture-cache.md#storing-a-picture)).

In a build with `BN_PICTURE_JOBS`, for a device with two cores, a worker on the second core dithers the rows ([Dithering on the second core](pictures.md#dithering-on-the-second-core)).
`WaitingForJob()` returns true while `PagePictures` can do nothing until the worker finishes.
`MakeUntil()` then returns so the loop can do other work.
It also [yields between steps](architecture.md#time-budgets) when input arrives or time runs out.

## Tests

```
./build/host/tests/reader_tests --gtest_filter='PagePictures.*:BookEpub.*'
```

`tests/unit/reader/page_pictures_test.cpp` builds books with PNG, JPEG, GIF, and SVG files, and shows their pages from a simulated card that can fail, return wrong bytes, or run out of file handles.
`tests/unit/reader/book_epub_test.cpp` checks that `BookEpub` opens only the EPUB that the bundle records, and checks it again after it has closed the file.
