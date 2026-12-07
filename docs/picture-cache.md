# The picture cache

A drawing that has been drawn once can be shown again without being drawn again: `draw::PictureCache` (`draw/picture_cache.h`) stores it on the card as it was shown.
The cache stores a picture that has been read and scaled in the same way.

- **What it stores**: the picture at the size it is shown and in the panel's levels, with each pixel's level packed into 1, 2, 4 or 8 bits, row after row.
  The cache finds a picture by its key: the path of the file it was made from, that file's size and last-modified time, the picture's own width and height, the levels, and the picture's orientation on the panel.
  If the file has changed since, its key no longer matches.
- **Where**: a folder of 64 files, each holding one picture, so the cache never holds more than 64 pictures.
  The key chooses a picture's home file, and the cache may store the picture in any of the 8 files starting from there.
  Among those 8, the cache chooses the file that already holds a copy of the picture; if there is none, the first file that holds no complete picture; and if there is none of those either, the file whose picture it stored longest ago.
  A search for a picture, or for a file to store one in, stops at the first of its places that has no file, because the cache never stores a picture past such a place.
- **Each file**: a header, which records what the picture is and when the cache stored it, and carries a checksum of itself and a checksum of the rows; then the rows.
  The header fills one sector of the card, 512 bytes, of which it uses 44.
  The cache first writes an empty header, then the rows, and the real header last, so a file that a button press or a power loss leaves half written has no valid header.
  The cache does not sync its files: rows that the card had not written when the power failed do not pass the rows' checksum, which the cache checks as it reads the last row.
- **Whole sectors**: a card reads and writes in sectors, and a write that begins or ends partway through a sector costs a read of that sector and a write of all of it.
  So the cache gathers the rows in memory that the caller gives it (`GatherIn()`; the viewer gives 4 KB), and writes them to the card as many whole sectors at a time as that memory holds, each write starting at a sector boundary; only the last write of a picture's rows ends partway through a sector.
  It reads them back the same way.
  The X4's driver then moves every sector directly between the card and that memory.
  When the cache was given one band of rows at a time, the driver had to copy through its own heap block, of up to 3 KB, for 84 of the reads and 28 of the writes it took to show the card's 29 pictures.
- **Bad input**: whatever a file holds, reading it ends in a status: `kMissing`, `kOther` (another picture, or this picture as it was before its file changed), `kDamaged` or `kStoreFailed`; and the cache never returns a row that is not complete.
  The viewer redraws any picture it finds damaged, and stores it again.

With the X4's panel in its reading orientation, the viewer stores a drawing in the panel's orientation, so a 480-by-800 page is 800 by 480 in the cache, 47 KB at one bit per pixel, and a drawing narrower than the page stores only its own part.
It stores a picture in the page's orientation, with its rows in the order they come from the file, which is also the order in which the viewer writes its strips when it shows the picture again.
So a picture's key records that the picture is not rotated, whichever way the panel is turned.

A picture has 8 places starting from its home file, rather than one file chosen by its key, because two pictures are likely to choose the same file and then each replace the other.
When a tour goes around 18 pictures twice, with each picture's file chosen at random, the second round redraws at least one picture in nine tours out of ten when each picture has a single file, and in none when each has 8 places from its home.
Checking one file costs about 3.4 ms on the X4's card, so checking all 8 places, as happens when the picture is not there and all 8 are full, costs about 27 ms.

The unit tests store pictures at every number of bits per pixel and read them back in pieces; look them up with each part of the key changed; fill more files than the cache has; store as many pictures with one home as it has places, and then more; store one where a file holds no complete picture; and damage a byte in each part of a file, or cut the file short, in turn.
