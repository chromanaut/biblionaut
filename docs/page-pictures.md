# Page pictures

`PagePictures` (`reader/page_pictures.h`) shows a page's pictures for the book viewer ([The book viewer](book-viewer.md)).
It makes each picture at the size it is shown and in the panel's levels ([Making a picture](pictures.md#making-a-picture)), stores it in the picture cache on the card ([The picture cache](picture-cache.md)), and passes its rows from there to the glyph panel as the glyph panel makes the page's bands.

## Where a picture comes from

A bundle holds no pictures.
It records only where each picture is in the book's EPUB ([The bundle](bundle.md)): the picture's entry in the EPUB's ZIP file, from which `PagePictures` reads the picture without searching the ZIP directory.
So `PagePictures` reads a picture that the cache does not have from the EPUB.
The viewer gives it the path of the book's EPUB, which the [book shelf](book-shelf.md) listed.
`PagePictures` uses the file at that path as the EPUB if its length is the EPUB length that the bundle records, and its ZIP directory has the checksum that the bundle records; otherwise it does not show the pictures that the cache does not have.
`PagePictures` does not check the file's last-modified time: a bundle made on a computer records the computer's time for its EPUB, which a card's file system stores in another form, and the directory's checksum covers the name, size and checksum of every file in the EPUB.
It checks the file once, a step at a time, and lists no folder.
It does not open the EPUB for a book whose pictures the cache already has.
It keeps the EPUB open while the book is open, except while it has freed its memory (`GiveBackMemory()` closes the EPUB), and looks for the EPUB again when it next needs it.

An entry of an EPUB is compressed, so `PagePictures` can read it only from its start, and a progressive JPEG has every block of the picture in each of its scans ([JPEG](pictures.md#jpeg)).
So `PagePictures` first copies a progressive JPEG out of the EPUB into a file of its own, `scans.tmp` in the cache's folder, and the picture maker makes the picture from that file, which it reads at any offset: from every scan that holds Y, as sharp as any other JPEG.
`PagePictures` removes the file once the picture is made, or when the viewer abandons the page, and the next copy overwrites one that a power loss leaves behind.
It copies a JPEG of at most 8 MB (`kMostCopyBytes`).
It opens the cache file first so that the cache gets the last available file handle if there is only one left.
If the JPEG is larger or the copy cannot be opened or written, the picture maker reads the first scan from the EPUB and enlarges it from an eighth of the picture's size.
If reading the entry fails during the copy or its checksum is wrong, the viewer leaves the picture blank and tries again the next time it needs it.
So a JPEG whose entry fails its checksum every time costs a whole copy on each visit to its page.

A picture's key in the cache comes from what the bundle records about it: the key's source is the checksum of the EPUB's directory and where the picture's entry begins, and the key's size and time are the entry's size and checksum.
So a picture made for one bundle serves every bundle of the same EPUB, and `PagePictures` rebuilds a picture whose file changes.

That key promises the bytes that the EPUB's directory records, and the ZIP reader knows whether an entry's bytes are those only at the entry's end.
A picture's reader stops at the picture's last row, which can come before that: a JPEG's reader does not read a comment after the scans, a PNG's reads nothing after the last chunk, and the first scan of a progressive JPEG ends long before the file does.
So once `PagePictures` has made a picture from the EPUB, it reads the rest of the picture's entry, and stores the picture only if the entry's checksum is right.
If the checksum is wrong, the viewer leaves the picture blank and tries again the next time it needs it, as it does for a copy.
A picture stored from damaged bytes would otherwise serve a sound copy of the same EPUB as well.
For most pictures the rest of the entry is a few bytes.
For a progressive JPEG read by its first scan it is most of the file, which costs a read of the whole entry: 8 MB or more for a JPEG too large to copy.
`PagePictures` does not read the rest of the entry if the cache has already failed to store a row.

## What it does

- **A page's pictures**: the page drawer adds a page's pictures, up to eight, as it draws the page, each with the size it is shown at ([The page drawer](page-drawer.md)).
  Then `PagePictures` makes the ones the cache does not have, one after another: it reads the picture's record from the bundle, looks in the cache, finds the EPUB, reads the picture's header, copies the picture out of the EPUB if it is a progressive JPEG, and then makes the picture and stores it a row at a time.
  It does not store a picture that it did not read in full, since the card may have failed.
- **A picture fitted to a box**: `AddFitted()` adds a picture to be shown as large as fits in a box with its own proportions, scaled down or enlarged until it is as wide or as tall as the box, as the book viewer shows a book's cover while the device sleeps ([The sleep drawer](sleep-drawer.md)).
  The size it is shown at is not known until `PagePictures` has read the picture's header, so for such a picture it finds the EPUB and reads the header first, then looks in the cache at that size, and makes the picture only if the cache does not have it.
  So it opens the EPUB, and allocates the memory for making a picture, even where the cache has the picture.
- **Its rows**: `PagePictures` reads a picture's rows back from the cache as the glyph panel requests them, in the order of the page's rows, each time the panel requests the page's strips (once for black and white, and on a panel of four levels once more for the grays), and returns each pixel's level as ink, with black, level 0, as the most ink.
  The panel's own rules turn the ink into a light or dark gray ([The text viewer](text-viewer.md)).
  The glyph panel makes a page 16 rows at a time, so where pictures stand side by side it requests 16 rows of one, then 16 of the next, and so on down the page.
  When the panel moves from one picture to another, `PagePictures` records where the first picture's read stands, and when the panel returns to that picture, the cache resumes the read from there (`PictureCache::Resume()`).
  The resumed read reads only the whole sectors that hold the band's 16 rows, since the panel moves on after them.
  So each return to a picture costs an open of its file, a read of its header and a read of the sectors that hold its rows, and no row is read again from the picture's top.
- **What it does not show**:
  - a drawing, which the page drawer does not draw;
  - a file that is not a picture, or is not in the book;
  - a picture whose EPUB it cannot find;
  - a picture with more pixels than the picture maker accepts, which would take minutes ([Making a picture](pictures.md#making-a-picture));
  - a picture that the JPEG, PNG or GIF reader stops on, among them an interlaced PNG or GIF;
  - a picture that the cache rejects.

  For each of these, `PagePictures` returns no rows, so the glyph panel leaves the picture's space blank, and `Note()` returns what happened to the picture, in the words that the book viewer's log line for each picture uses ([How it works a turn at a time](book-viewer.md#how-it-works-a-turn-at-a-time)).
- **Abandoned pages**: if the viewer abandons a page while `PagePictures` is making its pictures, the picture in progress stays unfinished in the cache.
  The cache finds it damaged when `PagePictures` next needs it, and `PagePictures` rebuilds it.

## Memory and work

Reading a page's pictures from the cache allocates about 4.5 KB: the buffer in which the cache gathers its sectors into 4 KB reads, and one row in the cache's format.
Making a picture that the cache does not have allocates about 106 KB more:

- the EPUB's 4 KB block and the ZIP reader's 32 KB window;
- PNG's 32 KB window, which for a GIF holds the tables that the GIF reader decodes the compressed data with, and for a progressive JPEG what the JPEG reader records of its scans;
- 16 KB for a picture's rows as they are read, or more on a page wider than 512 pixels (`RowBytesFor()`, below);
- the picture maker, 13,888 bytes;
- the scaler's and the ditherer's rows for a picture as wide as the page.

`PagePictures` allocates each of these the first time it needs it, and keeps it.
On a device where the importer's memory does not fit beside these buffers, the viewer has `PagePictures` free them while it imports a chapter or makes a book's bundle, and `PagePictures` allocates them again when it next needs them.
The room for rows is enough for a 4:2:0 JPEG twice as wide as the page, and at least 16 KB: 16,384 bytes on an X4, 16,896 on an X3, 17,408 on a T5 and 22,016 on a page 684 pixels wide.
A wider JPEG is at least as wide as the page at half its size, so the picture maker never has to read a 4:2:0 JPEG smaller than the page shows it.
It reads any other JPEG whose rows do not fit at a smaller size, and enlarges it ([Making a picture](pictures.md#making-a-picture)).
`PagePictures` does not show a PNG or a GIF whose rows need more than that room: the rows of every PNG picture in `corpus/` fit in 16 KB, and the largest need 6,624 bytes ([Real books](real-books.md)).

No call waits.
A step does one of these:

- one look for the EPUB: reading a file's size and, for a file of the right length, opening the file and opening it as a ZIP file; or one read of that ZIP file's directory;
- reading one record from the bundle and looking for its picture in the cache;
- one read of a progressive JPEG's entry into the 4 KB in which the cache gathers its sectors, and, once that is full or the entry has ended, one write of it to the copy;
- one step of the picture maker, together with storing the row that step produces;
- one read of up to 4 KB of what the picture's reader left of its entry, into the room for the picture's rows, which the picture maker has finished with.

The copy uses memory that `PagePictures` already has, and costs a read of the whole entry and a write of the whole file before the picture maker begins.
For a picture made from a copy, the viewer reports on a separate line how long the copying took and how many scans the JPEG reader decoded and left out ([The book viewer](book-viewer.md)).
The step that finishes reading a picture's header also begins storing the picture, for which the cache reads the headers of up to 8 of its files.
For the first picture stored after a start, the cache reads the header of every one of its files in that step, which takes about 0.22 s on the X4 (calculated: 64 files at the 3.4 ms measured for one; [The picture cache](picture-cache.md)).

The object occupies 2,024 bytes on the device, and its code 8.8 KB.

## Tests

The unit tests build books whose pictures are PNG, GIF and JPEG files in an EPUB, with their bundles, and check:

- that `PagePictures` makes a picture from its book's EPUB and returns it row by row as the levels it was made from, for a PNG and for a GIF;
- that it uses the EPUB even though the EPUB's file was written at another time;
- that it does not show a picture where the file at the EPUB's path is a different EPUB of the same length, or is gone;
- that it shows a picture that the cache holds after the picture's EPUB is gone;
- what it reports for each kind of picture it does not show, among them an interlaced GIF, and a GIF of a few bytes whose screen is too large;
- that it does not store a truncated picture;
- that it returns the right rows for two pictures side by side, whose rows all differ, read 16 rows of each in turn, after a pass that stops halfway as well as after a whole pass, and reads from the card no more than those rows, a header's sector and two sectors more for each return to a picture, and one gathering of rows for each picture;
- that it rebuilds a picture whose making its caller abandoned;
- that a progressive JPEG, stored or deflated in the EPUB, gives the same rows as a baseline JPEG with the same coefficients;
- that it removes the copy when the picture is made, when its caller abandons the page, and when it is destroyed;
- that a read error or a bad checksum during the copy leaves no picture in the cache that it can use;
- that a wrong byte after the last byte that the picture's reader reads keeps the picture out of the cache, for a JPEG, for a progressive JPEG read by its first scan, and for a PNG, and that the picture is made and stored once the card returns the right byte;
- that a read of the rest of the entry that fails keeps the picture out of the cache too;
- that it reads the rest of an entry 4 KB per step, stored or deflated, and reads none of it for a picture that the cache failed to store;
- that the first scan suffices when the copy cannot be opened or written, the cache takes the last file handle or the JPEG is too large to copy.

```
./build/host/tests/reader_tests --gtest_filter='PagePictures.*'
```
