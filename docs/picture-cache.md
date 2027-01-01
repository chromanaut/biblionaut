# The picture cache

`draw::PictureCache` (`draw/picture_cache.h`) stores a drawing on the card as it was shown, and the viewer can then show the drawing again without drawing it again.
The cache stores a picture that the viewer has read and scaled in the same way.

A cache is one file, and it keeps every picture that is stored in it.
The book viewer gives each book a file of its own, `/.biblionaut/pictures/` and eight hexadecimal digits, which are the checksum in the name of the book's [bundle](bundle.md).
So opening or reading one book never costs another book a picture, and removing the file removes the pictures of that book and no others.
The drawing viewer has one file for all its drawings, `/.biblionaut/drawing-pictures`.

## What it stores

The cache stores a picture at the size it is shown and in the panel's levels, with each pixel's level packed into 1, 2, 4, or 8 bits, row after row.
It finds a picture by its key: the path of the file it was made from, that file's size and last-modified time, the picture's own width and height, the levels, the picture's orientation on the panel, and the number of its list (below).
If the file has changed since, its key no longer matches.
The key does not record which firmware made the picture, so a stored picture stays as it is when a later firmware would draw the same file differently.

With the X4's panel in its reading orientation, the drawing viewer stores a drawing in the panel's orientation, so a 480-by-800 page is 800 by 480 in the cache, 47 KB at one bit per pixel, and for a drawing narrower than the page, the viewer stores only the drawing's own part.
It stores a picture in the page's orientation, with its rows in the order they come from the file, which is also the order in which the viewer writes its strips when it shows the picture again.
So a picture's key records that the picture is not rotated, whichever way the panel is turned.

## The file

```
0          the file's header               512 bytes
512        the lists' entries              4 bytes each, in whole sectors
           the pictures, one after another
```

- **The header** records how many lists the file has and whose pictures it holds, its owner, and carries a checksum of itself.
  A book's file belongs to the EPUB that the pictures come from: its owner is the checksum of the EPUB's directory and the EPUB's length.
  When the cache stores a picture, it starts the file over if the file has another owner or another number of lists, or if its header is damaged.
  So the pictures of an EPUB that has been replaced do not stay on the card once the new one's are stored.
- **A list's entry** is the position of the newest picture in that list, or 0.
  A picture's key names its list, and the book viewer uses the picture's number in the book, so a list holds one picture at each size at which it has been shown.
  A file has as many lists as the book has pictures, rounded up to a whole sector of entries: at least 128, and at most 4,096.
  In a book with more pictures, some share a list.
- **A picture** is a header of one sector, then its rows, then zeros to the end of the last sector.
  The header uses 52 bytes of its sector.
  It records what the picture is, the size of the original that it was made from, the position of the picture before it in its list, and a checksum of the rows, and carries a checksum of itself.

A search reads the entry of the picture's list, and then a header for each picture in the list, from the newest, until it finds the picture.
It looks at the eight newest and no further (`kLooks`), so that no file can make it read more, and an older one is made again.
So a search costs the same however many pictures the file holds.

## A picture that fits a box

A caller that shows a picture as large as fits in a box, such as a book's cover, knows the box but not the picture's size.
That size follows from the original's proportions, which are in the original's own file.
Each picture's header states the original's width and height, so the caller does not need that file: `BeginReadFitted()` takes the box in place of the picture's size.
It looks at the same headers as any search, and for each it computes the size that the original has in the box (`PictureSize::FittedTo()`).
It finds the picture whose own size that is, and returns the size.
So it costs no more reads than a search for a size that the caller knows.

The caller passes the original's size to `BeginWrite()` when it stores the picture.
A picture stored without it, such as an SVG drawing, is found only by its own size.

Nothing in the file is ever replaced to make room.
The file grows until a picture would make it longer than 2 GB (`kMostFileBytes`), and the cache then starts it over.
A picture as large as an X4's page takes 95 KB at two bits per pixel, so that is more than 20,000 of them.

## Storing a picture

The cache writes a new picture after all the others: first its header and its rows, then the entry of its list.
Then it syncs the file, once.
A picture that fits in the memory that the caller provides (below) takes one write, and the entry one read and one write of its sector.
A larger one takes a write for each time the memory fills, and one more for the header, which can state the rows' checksum only once every row is there.

Until the entry is written, no list leads to the picture, so a button press or a power loss before that leaves the file as it was.
The next picture is then written over the unfinished one.

A power loss can also leave an entry that leads to a picture that the card does not have, or a damaged sector of entries.
An entry that does not lead to a whole picture ends its list.
The pictures in that list, or in the lists of that sector, are then made again the next time that they are needed, and the rest of the file is not affected.

If a search would come to a copy of the picture, damaged or unlisted (below), the new one takes that copy's place, and the file does not grow.
Its header states that the picture is unlisted until every row is written.
The caller can pass `BeginWrite()` the positions of pictures that it will still read, and the cache writes over none of those.
The [page pictures](page-pictures.md) use this to keep earlier boxes readable until the panel shows them.

## Unlisted pictures

A header can state that its picture is unlisted, and then no search for the picture's key finds it.
The next time a caller needs the picture, it makes the picture again.

The cache unlists a picture whose rows do not pass the check at the last row, in the same call: it opens the file for writing and writes the header's sector again.
If that write fails, the next search finds the picture, and reading it finds the damage, once more.

A caller can also store a picture unlisted (`FinishWrite(false)`), to show it once although a later making of it would be better, as the [page pictures](page-pictures.md#progressive-jpegs) do.
A caller that has a mark for an unlisted picture (Resuming a read, below) can still read it, until the cache stores that picture again.
So a caller that finds damage at the last row, after it has shown the rows before it, can read the same rows again.

## Reading and writing whole sectors

A card reads and writes in sectors, and a write that begins or ends partway through a sector costs a read of that sector and a write of all of it.
So everything in the file begins at a sector boundary, and the cache gathers the rows in memory that the caller provides (`GatherIn()`; the viewers provide 4 KB).
It writes them to the card as many whole sectors at a time as that memory holds, and reads them back the same way.
The cache keeps nothing in that memory while no picture is open, or between beginning a picture and the picture's first rows, so the caller may use it for something else until then.

The X4's driver then moves every sector directly between the card and that memory.
When the caller passes the cache one band of rows at a time instead, the driver must copy through its own heap block, of up to 3 KB, for 84 of the reads and 28 of the writes that showing 29 pictures on the X4 needs.

## The open file

The cache keeps its file open from one picture to the next, so that finding a picture does not cost a search of the card's folders.
Before it uses a file that it has kept open, it asks storage for the file's size, which reads nothing.
That call fails where someone has taken the card out and put it back, or where the card has rejected a write ([Storage](storage.md#writes-that-the-card-rejects)), and the cache then opens the file again.

The cache opens the file for reading, and again for writing before it first stores a picture.
FatFS keeps a map of a large file only while the file is open for reading ([Storage](storage.md)).
Without the map, a seek to the end of a file of 50 MB takes about 10 ms on the X4 (calculated from the 67 ms measured for a file of 353 MB).
So `Settle()` closes a file that is open for writing, and the page pictures call it when a page's pictures are done with.

## Resuming a read

A caller that reads several pictures a few rows at a time can leave a read and continue it later from where it stood, rather than from the first row.

- `Where()` returns a mark, which records where a read stands: the picture's position in the file, the rows read so far, the checksum of those rows, the checksum of all the rows that the header records, and which opening of the file the mark was made in.
- `Stored()` returns such a mark for the first row of the picture that the cache has just stored.
- `Resume()` continues a read from a mark.
  While the file has stayed open since the mark was made, it reads nothing.
  Otherwise it reads the picture's header, and continues only if the file still holds that picture with the same checksum of its rows.

A caller that keeps a mark for a picture's first row can read the picture any number of times and search for it only once.

The first read of a resumed read begins at the start of the sector that holds the next row, so a resumed read still reads whole sectors.
The caller passes `Resume()` the number of rows it expects to read before it leaves the read again, and the first read reads only the sectors that hold them, rather than as many as the memory holds: the rows after them would be read again at the next return.
The checksum of the rows read before the read stopped carries over, so the check at the last row covers every row.

## Bad input

Whatever a file holds, reading it ends in a status: `kMissing`, `kOther` (only other pictures, or a file of another owner), `kDamaged`, or `kStoreFailed`; and the cache never returns a row that is not complete.
Each picture ends before the next one in its list begins.
So a list that leads forward, or in which one picture runs into the next, is damaged, and the search stops there.
A viewer makes any picture that it finds damaged again, and stores it again: the [drawing viewer](drawing-viewer.md) at once, and the book viewer as [Page pictures](page-pictures.md#damaged-pictures-in-the-cache) describes.

## Tests

The unit tests (`tests/unit/draw/picture_cache_test.cpp`) use a simulated card and check these things:

- **Storing and finding**: pictures at every number of bits per pixel, read back in pieces; a search with each part of the key changed; 200 pictures in one file, each found with the same few reads.
- **The file**: that the cache makes it with the folders above it, keeps it open between pictures, opens it again once the card has finished it, and starts it over for another owner, for another number of lists, and when it is full.
- **Lists**: that a search looks at the eight newest pictures and no further, and follows no list that leads forward or whose pictures overlap.
- **Boxes**: that a search for a box finds the picture that fits it, in width or in height, with as few reads as any search; that it finds none that would fit larger or smaller, that was made from another file or without the original's size, or that is unlisted; and that the cache keeps the original's size when it unlists a picture.
- **Places**: that a picture stored again takes its own place, that the next picture is written over an unfinished one, and that no picture is written over one that the caller keeps.
- **Power loss**: that a loss at any write costs at most the pictures whose lists' entries the card was writing, and that no search finds a copy that is half written over.
- **Damage**: a byte changed in each part of a file, and a file cut short; that no search finds a picture once the cache has found its rows damaged, that a mark still reads the same rows, and that the damage is found once more where the write that unlists the picture fails.
- **Resumed reads**: two pictures read 16 rows at a time each in turn, with one read for each return, of the whole sectors that hold those rows; and marks of pictures that have since been stored again, cut short, or changed.
- **Whole sectors**: that every read and write begins and ends at a sector boundary, and that the rest of each last sector is zero.

The fuzz target `picture_cache` reads files of any bytes ([Fuzzing](fuzzing.md)).
