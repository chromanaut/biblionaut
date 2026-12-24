# The picture cache

`draw::PictureCache` (`draw/picture_cache.h`) stores a drawing on the card as it was shown, and the viewer can then show the drawing again without drawing it again.
The cache stores a picture that the viewer has read and scaled in the same way.

- **What it stores**: the picture at the size it is shown and in the panel's levels, with each pixel's level packed into 1, 2, 4 or 8 bits, row after row.
  The cache finds a picture by its key: the path of the file it was made from, that file's size and last-modified time, the picture's own width and height, the levels, and the picture's orientation on the panel.
  If the file has changed since, its key no longer matches.
- **Where**: a folder of 64 files, each holding one picture, so the cache never holds more than 64 pictures.
  The viewers keep it in Biblionaut's hidden folder on the card (`/.biblionaut/picture-cache`); the cache creates the folder, and any of its parents that are missing, when it first writes a picture.
  The key chooses a picture's home file, and the cache may store the picture in any of the 8 files starting from there.
  A search for a picture, or for a file to store one in, stops at the first of its places that has no file, because the cache never stores a picture past such a place.
  Among those 8, the cache chooses a file to store the picture in, in this order of preference:
  - the file that already holds a copy of the picture;
  - the first file that holds no complete picture, or an unlisted one (below);
  - the file whose picture it stored longest ago among those the caller no longer needs.

  The caller can pass `BeginWrite()` the keys of pictures to keep, which the cache then does not replace.
  The [page pictures](page-pictures.md) use this to keep earlier boxes readable until the panel shows them.
  If all eight files hold other pictures the caller needs, the cache returns `kStoreFailed` and leaves them intact.
- **Longest ago**: each header records a count, which every picture stored raises by one, so the cache can compare any two pictures.
  The count continues from the latest in any file.
  A cache that has just started knows no count, so before it first stores a picture it reads the header of each of its 64 files.
  Without that, it would count on from the latest of the picture's own 8 places, and a picture whose places include that file and files with later counts could replace the picture just stored, as the one stored longest ago.
  A folder that the cache has just made holds no file, and the cache reads none there.
  If storage fails for a file, the cache stops reading headers there, and reads every header again before the next picture it stores.
  So on a card that has stopped answering, reading every header costs one failed read, not 64.
  The call then searches the picture's 8 places as it always does, which can cost up to 8 more.
- **Each file**: a header, which records what the picture is and when the cache stored it, and carries a checksum of itself and a checksum of the rows; then the rows.
  The header fills one sector of the card, 512 bytes, of which it uses 44.
  The cache first writes an empty header, then the rows, and the real header last, so a file that a button press or a power loss leaves half written has no valid header.
  The cache does not sync its files: rows that the card had not written when the power failed do not pass the rows' checksum, which the cache checks as it reads the last row.
- **Unlisted pictures**: a header can state that its picture is unlisted, and then no search for the picture's key finds it.
  The next time a caller needs the picture, it makes the picture again.
  The cache unlists a picture whose rows do not pass the check at the last row, in the same call: it opens the file once more and writes the header's sector.
  If that write fails, the next search finds the picture, and reading it finds the damage, once more.
  A caller can also store a picture unlisted (`FinishWrite(false)`), to show it once although a later making of it would be better, as the [page pictures](page-pictures.md#where-a-picture-comes-from) do.
  A caller that has a mark for an unlisted picture (Resuming a read, below) can still read it, until the cache stores another picture in its file.
  So a caller that finds damage at the last row, after it has shown the rows before it, can read the same rows again.
- **Whole sectors**: a card reads and writes in sectors, and a write that begins or ends partway through a sector costs a read of that sector and a write of all of it.
  So the cache gathers the rows in memory that the caller provides (`GatherIn()`; the viewer provides 4 KB).
  It writes them to the card as many whole sectors at a time as that memory holds, and starts each write at a sector boundary; only the last write of a picture's rows ends partway through a sector.
  It reads them back the same way.
  The cache keeps nothing in that memory while no picture is open, or between beginning a picture and the picture's first rows, so the caller may use it for something else until then.
  The X4's driver then moves every sector directly between the card and that memory.
  When the caller passes the cache one band of rows at a time instead, the driver must copy through its own heap block, of up to 3 KB, for 84 of the reads and 28 of the writes that showing 29 pictures on the X4 needs.
- **Resuming a read**: a caller that reads several pictures a few rows at a time can leave a read and continue it later from where it stood, rather than from the first row.
  `Where()` returns a mark, which records where a read stands: the place of the picture's file among its 8, the rows read so far, the checksum of those rows, and the checksum of all the rows that the header records.
  `Stored()` returns such a mark for the first row of the picture that the cache has just stored.
  `Resume()` opens that file again and reads its header, and continues only if the file still holds that picture, complete, with the same checksum of its rows.
  A caller that keeps a mark for a picture's first row can read the picture any number of times and search for it only once.
  The first read of a resumed read begins at the start of the sector that holds the next row, so a resumed read still reads whole sectors.
  The caller passes `Resume()` the number of rows it expects to read before it leaves the read again, and the first read reads only the sectors that hold them, rather than as many as the memory holds: the rows after them would be read again at the next return.
  The checksum of the rows read before the read stopped carries over, so the check at the last row covers every row.
- **Bad input**: whatever a file holds, reading it ends in a status: `kMissing`, `kOther` (another picture, or this picture as it was before its file changed), `kDamaged` or `kStoreFailed`; and the cache never returns a row that is not complete.
  A viewer makes any picture that it finds damaged again, and stores it again: the [drawing viewer](drawing-viewer.md) at once, and the book viewer as [Page pictures](page-pictures.md#what-it-does) describes.

With the X4's panel in its reading orientation, the viewer stores a drawing in the panel's orientation, so a 480-by-800 page is 800 by 480 in the cache, 47 KB at one bit per pixel, and for a drawing narrower than the page, the viewer stores only the drawing's own part.
It stores a picture in the page's orientation, with its rows in the order they come from the file, which is also the order in which the viewer writes its strips when it shows the picture again.
So a picture's key records that the picture is not rotated, whichever way the panel is turned.

A picture has 8 places starting from its home file, rather than one file chosen by its key, because two pictures are likely to choose the same file and then each replace the other.
In a tour that goes around 18 pictures twice, where each picture's file is chosen at random, the viewer redraws at least one picture in the second round in nine tours out of ten when each picture has a single file, and in none when each has 8 places from its home.
Checking one file costs about 3.4 ms on the X4's card, so checking all 8 places, as happens when the picture is not there and all 8 are full, costs about 27 ms.
At that rate, reading every header before the first picture is stored costs about 0.22 s, once after each start (calculated: 64 files at the measured 3.4 ms).
The cache reads them all in that one call to `BeginWrite()`, so that call takes about ten times as long as a turn of the loop usually works for.

The unit tests:

- store pictures at every number of bits per pixel and read them back in pieces;
- look them up with each part of the key changed;
- fill more files than the cache has;
- store as many pictures with one home as it has places, and then more;
- store one where a file holds no complete picture;
- replace the oldest picture outside the caller's list and leave all eight files intact if the caller needs every one;
- start a cache again and store a picture among pictures with later counts in files that its own places do not include, and check that the next picture replaces the one stored longest ago;
- check that a cache reads every file's header once before it first stores a picture, none in a folder that it has just made, and after that only the headers of a picture's places;
- check that it stops reading every file's header at the first that storage fails for, and reads them all before the next picture;
- damage a byte in each part of a file, or cut the file short, in turn;
- check that no search finds a picture once the cache has found its rows damaged, that this takes one write, that a mark still reads the same rows, and that the picture stored again goes into the same file;
- find the damage once more where the write that unlists the picture fails;
- store pictures unlisted, and check that only their marks read them, that their files are used first, and that no picture replaces one that the caller keeps;
- read two pictures 16 rows at a time each in turn, resuming each read where it stood, and check that each resumed read reads, in one read, the whole sectors that hold its 16 rows;
- overwrite the cache's memory before a picture and between beginning it and its first rows;
- resume a read in a file that now holds the picture with other rows, that has been cut short, or whose rows after the mark have changed.
