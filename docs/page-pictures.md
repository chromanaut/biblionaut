# Page pictures

`PagePictures` (`books/page_pictures.h`) shows a page's pictures for the book viewer ([The book viewer](book-viewer.md)).
It makes each picture at the size it is shown and in the panel's levels ([Making a picture](pictures.md#making-a-picture), and [Making a drawing](svg.md#making-a-drawing) for an SVG), stores it in the book's file of pictures on the card ([The picture cache](picture-cache.md)), and passes its rows from there to the glyph panel as the glyph panel makes the page's bands.
A small picture among the words of a line is one of the page's own pictures instead: `PagePictures` reads it from the cache once, into the bytes that the page has for its own pictures, and the glyph panel places it from there as it places a drop cap.

## Where a picture comes from

A bundle holds no pictures.
It records only where each picture is in the book's EPUB ([The bundle](bundle.md)): the picture's entry in the EPUB's ZIP file, from which `PagePictures` reads the picture without searching the ZIP directory.
So `PagePictures` reads a picture that the cache does not have from [the EPUB](#the-books-epub).
With a reserved [reader workspace](import-memory.md), finishing or abandoning a page releases the ZIP window, entry reader, and maker for use by the section counter.
The drawing maker can also use the ZIP window until decoding finishes.
For the [library](library-cover.md), `PagePictures` can also make the cover of a book that has no bundle: `Book()` then takes an `EpubCover` (`books/epub_cover.h`), which holds what a bundle would record of that one picture and of the EPUB.
When another worker needs the decoder's entire block, `ReleaseDecoderMemory()` closes the EPUB and returns the decoder buffers once the page's pictures are ready.
The cache buffers stay live so the panel can still read the rows on every pass.
The scaling sums share the cache buffers' region, which can reuse space only after its last allocation goes away, so the next decoder uses the same sums.
When the viewer frees its pages' memory for an import, it keeps the page's own bytes, and asks `GiveBackMemory()` to keep the records of the page's own pictures too (`keepOwn`).
`GiveBackMemory()` keeps them only where the page has no boxes and every one of its own pictures is made, so that the viewer can still report them when it shows that page; otherwise it clears the page.

An entry of an EPUB is compressed, so `PagePictures` can read it only from its start, and a progressive JPEG has every block of the picture in each of its scans ([JPEG](pictures.md#jpeg)).
So `PagePictures` first copies a progressive JPEG out of the EPUB into a file of its own, `scans.tmp` in the folder of the books' picture files, and the picture maker makes the picture from that file, which it reads at any offset: from every scan that holds Y, as sharp as any other JPEG.
`PagePictures` removes the file once the picture is made, or when the viewer abandons the page, and the next copy overwrites one that a power loss leaves behind.
It copies a JPEG of at most 8 MB (`kMostCopyBytes`).
It opens the book's file of pictures first so that the cache gets the last available file handle if there is only one left.
If the JPEG is larger or the copy cannot be opened or written, the picture maker reads the first scan from the EPUB and enlarges it from an eighth of the picture's size.
A picture made that way because its copy failed is for one page only: `PagePictures` stores it unlisted ([The picture cache](picture-cache.md)), so the page can show it, and the next page that needs the picture tries the copy again.
So while a card cannot take the copy, each visit to the picture's page costs a try at the copy and a making of the picture from its first scan.
A JPEG too large to copy is made the same way every time, so the cache lists its picture as it does any other.
When a write of the copy fails, `PagePictures` begins the picture in the cache again before it reads the first scan, because a card that rejects a write finishes every open file with anything unsynced ([Storage](storage.md#writes-that-the-card-rejects)).
If reading the entry fails during the copy or its checksum is wrong, the viewer leaves the picture blank and tries again the next time it needs it.
So a JPEG whose entry fails its checksum every time costs a whole copy on each visit to its page.

A picture's key in the cache comes from what the bundle records about it: the key's source is the checksum of the EPUB's directory and where the picture's entry begins, and the key's size and time are the entry's size and checksum.
So a picture made for one bundle serves the next bundle of the same EPUB, and `PagePictures` rebuilds a picture whose file changes.
The name of the file that holds a book's pictures comes from the EPUB's path, as the bundle's name does, so the pictures stay when the viewer makes the bundle again.
Two copies of an EPUB on a card each have their own file.

That key promises the bytes that the EPUB's directory records, and the ZIP reader knows whether an entry's bytes are those only at the entry's end.
A picture's reader stops at the picture's last row, which can come before that: a JPEG's reader does not read a comment after the scans, a PNG's reads nothing after the last chunk, and the first scan of a progressive JPEG ends long before the file does.
So once `PagePictures` has made a picture from the EPUB, it reads the rest of the picture's entry, and stores the picture only if the entry's checksum is right.
If the checksum is wrong, the viewer leaves the picture blank and tries again the next time it needs it, as it does for a copy.
A picture stored from damaged bytes would otherwise serve a sound copy of the same EPUB as well.
For most pictures the rest of the entry is a few bytes.
For a progressive JPEG read by its first scan it is most of the file, which costs a read of the whole entry: 8 MB or more for a JPEG too large to copy.
`PagePictures` does not read the rest of the entry if the cache has already failed to store a row.

A drawing, which is an SVG file, needs no second look at its entry: the drawing maker reads the entry to its end before it makes a row, and stops if the checksum is wrong ([Making a drawing](svg.md#making-a-drawing)).
It renders a small drawing in memory.
It records a larger one, and `PagePictures` keeps the recording in `scans.tmp`, as it keeps the copy of a progressive JPEG, and removes it in the same way.
If `PagePictures` cannot open that file, it leaves the drawing blank.

## The book's EPUB

`BookEpub` (`books/book_epub.h`) finds the EPUB for `PagePictures` and keeps it open.
The viewer gives `PagePictures` the path, which the [book shelf](book-shelf.md) listed.
`BookEpub` opens the file there only if the file has the length that the bundle records, and its ZIP directory has the checksum that the bundle records.
Otherwise `PagePictures` leaves out the pictures that the cache does not have.
`BookEpub` ignores the file's last-modified time, because a bundle made on a computer records that computer's time, which a card's file system stores in another form.
The checksum is enough, because the directory holds the name, size, and checksum of every file in the EPUB.

`PagePictures` asks for the EPUB only for a picture that the cache does not have.
`BookEpub` then checks the file once, a step at a time, and keeps it open for the book's other pictures.
If the card fails a read, `BookEpub` opens the file again before the next picture ([Storage](storage.md)).
It closes the file when `PagePictures` gives back its memory or releases the decoder.
The next picture that needs the EPUB has it checked again, because the file can change while it is closed.

## What it does

- **A page's pictures**: the page drawer adds a page's pictures as it draws the page, each with the size it is shown at ([The page drawer](page-drawer.md)): up to eight that the glyph panel places as boxes (`Add()`), and up to 32 of the page's own pictures (below).
  `PagePictures` makes the page's own pictures first, and reads each one into its bytes before it makes the next.
  It then prepares the boxes, which the panel will read from the cache.
  For each box it stores, it tells the cache where the earlier boxes on this page are, and the cache writes over none of them.
  That matters only where an earlier box shows an unlisted copy of the same picture.
  For each picture, `PagePictures` reads its record from the bundle and looks in the cache, once.
  On a miss it finds the EPUB, reads the picture's header, copies the picture out of the EPUB if it is a progressive JPEG, then makes the picture and stores it a row at a time.
  For a drawing it reads no header, because the renderer fits the drawing to whatever size it is shown at.
  It shows a drawing without what the renderer leaves out, such as text, and shows one with an error in its tags as far as the error.
  It does not store a picture that it did not read in full, since the card may have failed.
- **The page's own pictures**: `AddOwn()` adds a picture to be made in the bytes that the page has for its own pictures, the 16 KB in which the drawer also makes the page's drop caps and markers.
  It takes the bytes that a glyph's picture of that size takes, two bits a pixel, from where the drawer's own pictures end, and clears them to paper.
  It keeps its record of the picture at the end of the same bytes, and shortens the bytes that the drawer has left by the record, so that the drawer makes no capital or marker there.
  So the page's own pictures take none of the viewer's memory but the record that they share while `PagePictures` makes each one.
  A picture that the page has at the same size already takes no more bytes, and the drawer places it again from the same bytes.
  So a symbol that a book draws as a picture takes its bytes once, however often the page has it.
  `AddOwn()` rejects pictures wider than the page, since `PagePictures` reads each row from the cache into a buffer as wide as the page.
  It also rejects pictures wider or higher than 255 pixels, the largest the glyph panel can place from those bytes, and pictures that do not fit with their records.
  It adds none past 32 that differ (`kMostOwn`), which bounds its search for a picture that the page has already.
  When `AddOwn()` declines a picture, the drawer tries to place it as a box.
  For each picture that `AddOwn()` accepts, `PagePictures` reads the rows from the cache into the page's own bytes, one row per step, with the same ink it would return for a box (below).
  So the glyph panel places the picture with the page's glyphs, and `PagePictures` reads nothing for it while the panel shows the page: a page of small pictures costs one read of each from the cache, and none for each band that the panel makes.
  A page's own pictures take none of its eight boxes.
  Where `PagePictures` cannot show such a picture, it leaves its bytes paper, as it leaves a box's space blank.
- **A picture fitted to a box**: `AddFitted()` adds a picture to be shown as large as fits in a box with its own proportions, scaled down or enlarged until it is as wide or as tall as the box, as the book viewer shows a book's cover while the device sleeps ([The sleep drawer](sleep-drawer.md)), and as the library shows the covers of a page of books ([Covers in the library](library-cover.md)).
  `PagePictures` looks for such a picture in the cache by the box ([The picture cache](picture-cache.md#a-picture-that-fits-a-box)), so where the cache has it, the EPUB stays closed, and `PagePictures` allocates no memory for making a picture.
  Where the cache does not have it, `PagePictures` reads the picture's header in the EPUB, which gives the size, and makes the picture.
- **Its rows**: `PagePictures` reads a picture's rows back from the cache as the glyph panel requests them, in the order of the page's rows, each time the panel requests the page's strips (once for black and white, and on a panel of four levels once more for the grays), and returns each pixel's level as ink, with black, level 0, as the most ink.
  It keeps a mark for each box, from when it finds the picture in the cache or stores it there, and begins each pass from that mark.
  So while the book's file stays open, the first read of a box in each pass reads the box's rows and nothing else.
  The panel's own rules turn the ink into a light or dark gray ([The glyph panel](glyph-panel.md#showing-a-page)).
  The glyph panel makes a page 16 rows at a time, so where pictures stand side by side it requests 16 rows of one, then 16 of the next, and so on down the page.
  When the panel moves from one picture to another, `PagePictures` records where the first picture's read stands, and when the panel returns to that picture, the cache resumes the read from there (`PictureCache::Resume()`).
  The resumed read reads only the whole sectors that hold the band's 16 rows, since the panel moves on after them.
  So each return to a picture costs a read of the sectors that hold its rows, and no row is read again from the picture's top.
- **Damaged pictures**: the cache finds out that its copy of a picture is damaged only when it reads the picture's last row, and then no longer finds that copy for the picture's key ([The picture cache](picture-cache.md)).
  `PagePictures` reads the rows of the page's own pictures before the page is shown, so it makes such a picture again at once.
  It does that once a visit: if a picture that it has just made reads back damaged, it leaves the picture's bytes paper and tries again on the next visit.
  The panel reads a box's rows as it shows the page, so by the time `PagePictures` finds the damage, the panel already has the other rows.
  The panel needs the same strips in each of its passes, or it would write planes that do not match what it shows.
  So for the rest of that visit `PagePictures` returns every row but the last in each pass, damaged as they are, and it makes the picture again the next time a page needs it.
  `Note()` then states that the cache's copy is damaged.
- **What it does not show**:
  - a drawing that `AddFitted()` adds: a book's cover that is a drawing usually holds its picture as an `image` element, which the renderer leaves out;
  - a drawing whose recording would be larger than 2 MB, or that would take more than four million lines ([Making a drawing](svg.md#making-a-drawing));
  - a file that is not a picture, or is not in the book;
  - a picture whose EPUB it cannot find;
  - a picture with more pixels than the picture maker accepts, which would take minutes ([Making a picture](pictures.md#making-a-picture));
  - a picture that the JPEG, PNG, or GIF reader stops on, among them an interlaced PNG or GIF;
  - a picture that the cache rejects.

  For each of these, `PagePictures` returns no rows, so the glyph panel leaves the picture's space blank, and `Note()` returns what happened to the picture, in the words that the book viewer's log line for each picture uses ([How it works a turn at a time](book-viewer.md#how-it-works-a-turn-at-a-time)).
- **Abandoned pages**: if the viewer abandons a page while `PagePictures` is making its pictures, the picture in progress stays unfinished in the cache.
  No search finds it, so `PagePictures` makes it again when a page next needs it.
- **The book's file of pictures**: the cache keeps the file open from page to page, and `PagePictures` closes it when another book opens, when no book is open, and when it frees its memory.
  When a page's pictures are done with, `PagePictures` also closes a file that the cache has open for writing, because a card can jump about in a large file quickly only while it is open for reading ([The picture cache](picture-cache.md#the-open-file)).

## Memory and work

`MakeUntil()` advances at least one step and returns whether the picture needs another turn.
It stops at the deadline or when the worker has a batch and the next buffer is full or the image has ended.
`WaitingForJob()` reports that wait so that the [library](library-cover.md) can end its turn even though it calls `Step()` directly.
A busy executor leaves the caller to advance the batch locally.
The viewer can wait for a wakeup only when the executor accepted the batch and promises to wake it.
The current page, a page drawn ahead, and the sleep cover all use the same rule.

Reading a page's pictures from the cache allocates about 4.5 KB: the buffer in which the cache gathers its sectors into 4 KB reads, and one row in the cache's format.
Making a picture that the cache does not have allocates about 106 KB more:

- the EPUB's 4 KB block and the ZIP reader's 32 KB window;
- PNG's 32 KB window, which for a GIF holds the tables that the GIF reader decodes the compressed data with, for a progressive JPEG what the JPEG reader records of its scans, and for a drawing what the drawing defines;
- 16 KB for a picture's rows as they are read, or more on a page wider than 512 pixels (`RowBytesFor()`, below);
- the picture maker or the drawing maker, 13,904 bytes, the size of the larger one;
- the scaler's and the ditherer's rows for a picture as wide as the page.

`PagePictures` allocates each of these the first time it needs it, and keeps it.
A drawing uses the same memory: it reads its file into the scaler's rows, and draws its bands in the ZIP reader's window, once the ZIP reader has finished with it.
The [reader workspace](import-memory.md) reserves the buffers for both reading and making pictures alongside page layout.
The 4 KiB EPUB file block shares a separate allocation with the character set that the importer needs while the picture buffers are free.
Other callers allocate the buffers on the heap.
On a device where the importer's memory does not fit beside these buffers, the viewer has `PagePictures` free them while it imports a chapter or makes a book's bundle, and `PagePictures` allocates them again when it next needs them.
The room for rows is enough for a 4:2:0 JPEG twice as wide as the page, and at least 16 KB: 16,384 bytes on an X4, 16,896 on an X3, 17,408 on a T5, and 27,136 on a page 684 pixels wide.
On that last page a drawing as high as the page determines the size, and on the others the JPEG does.
A wider JPEG is at least as wide as the page at half its size, so the picture maker never has to read a 4:2:0 JPEG smaller than the page shows it.
It reads any other JPEG whose rows do not fit at a smaller size, and enlarges it ([Making a picture](pictures.md#making-a-picture)).
`PagePictures` does not show a PNG or a GIF whose rows need more than that room: the rows of every PNG picture in `corpus/` fit in 16 KB, and the largest need 6,624 bytes ([Real books](real-books.md)).

No call waits.
A step does one of these:

- one look for the EPUB: reading a file's size and, for a file of the right length, opening the file and opening it as a ZIP file; or one read of that ZIP file's directory;
- reading one record from the bundle and looking for its picture in the cache;
- one read of a progressive JPEG's entry into the 4 KB in which the cache gathers its sectors, and, once that is full or the entry has ended, one write of it to the copy;
- one step of the picture maker or of the drawing maker, together with storing the row that step produces, or with the recording's reads and writes in `scans.tmp`, with at most one write of up to 4 KB per step;
- one row of one of the page's own pictures, read from the cache into its bytes, and, where the cache finds at the last row that the rows are damaged, one write of a sector;
- one read of up to 4 KB of what the picture's reader left of its entry, into the room for the picture's rows, which the picture maker has finished with.

The copy uses memory that `PagePictures` already has, and costs a read of the whole entry and a write of the whole file before the picture maker begins.
For a picture made from a copy, the viewer reports on a separate line how long the copying took and how many scans the JPEG reader decoded and left out ([The book viewer](book-viewer.md)).
The step that finishes reading a picture's header also begins storing the picture, for which the cache opens the book's file for writing and searches it: a read of the file's header, one of a list's entry, and at most eight of a picture's header ([The picture cache](picture-cache.md#the-file)).
For the first picture of a book, it makes the file in that step instead, which writes 1 KB, or up to 16.5 KB for a book of thousands of pictures.

The object occupies about 2.6 KB on the device, most of it the records of the pictures that a page can have.
The record of each of the page's own pictures takes 20 bytes at the end of the page's own bytes.

## Tests

`tests/unit/reader/book_epub_test.cpp` checks the search for the EPUB, what it does with a file that is not the EPUB, and its memory.

The tests in `tests/unit/reader/page_pictures_test.cpp` build books whose pictures are PNG, GIF, JPEG, and SVG files in an EPUB, with their bundles, and check:

- that `PagePictures` makes a picture from its book's EPUB and returns it row by row as the levels it was made from, for a PNG and for a GIF;
- that it uses the EPUB even though the EPUB's file was written at another time;
- that it does not show a picture where the file at the EPUB's path is a different EPUB of the same length, or is gone;
- that it shows a picture that the cache holds after the picture's EPUB is gone, also one fitted to a box;
- that it fits a picture to a box with the picture's proportions, makes it once for each box, and reads nothing of the EPUB for a box that it has made the picture for;
- what it reports for each kind of picture it does not show, among them an interlaced GIF, and a GIF of a few bytes whose screen is too large;
- that it does not store a truncated picture;
- that it returns the right rows for two pictures side by side, whose rows all differ, read 16 rows of each in turn, after a pass that stops halfway as well as after a whole pass, and reads from the card no more than those rows and two sectors more for each return to a picture, and one gathering of rows for each picture;
- that it rebuilds a picture whose making its caller abandoned;
- that recording thousands of round dashes takes at most one 4 KB write per step and that abandoning the page removes the recording before a retry;
- that a progressive JPEG, stored or deflated in the EPUB, gives the same rows as a baseline JPEG with the same coefficients;
- that it removes the copy when the picture is made, when its caller abandons the page, and when it is destroyed;
- that a read error or a bad checksum during the copy leaves no picture in the cache that it can use;
- that a wrong byte after the last byte that the picture's reader reads keeps the picture out of the cache, for a JPEG, for a progressive JPEG read by its first scan, and for a PNG, and that the picture is made and stored once the card returns the right byte;
- that a read of the rest of the entry that fails keeps the picture out of the cache too;
- that it makes the next picture of the page, and the same picture for a later page, after a read of the EPUB that failed;
- that it reads the rest of an entry 4 KB per step, stored or deflated, and reads none of it for a picture that the cache failed to store;
- that the viewer can still read every box of a page that has more sizes of one picture than a search looks at, including a box already in the cache;
- that it keeps every picture of a book of many pages, and makes none of them again at a second visit;
- that each book's pictures go into a file of its own, that another EPUB at the same path starts the file over, and that the file stays open from page to page until `PagePictures` frees its memory;
- that a page shows two unlisted copies of one picture, and that the next visit stores no more of them;
- that it keeps the records of a page's own pictures when it frees its memory, and opens the EPUB again for the next picture that the cache does not have;
- that it makes the page's own pictures in their bytes as the glyph panel reads a glyph's picture, with the same ink as a box's rows, whether it makes them or finds them in the cache, from the cache a row a step;
- that it adds a picture that the page has at the same size again without taking more bytes, and adds none that is too large, past 32 that differ, or that the bytes have no room for;
- that it leaves the bytes of an own picture that it cannot show as paper;
- that it makes an own picture again at once where the cache's copy is damaged, only once a visit even if the card damages every read, and leaves it as paper where the EPUB is gone;
- that it returns the same rows in every pass for a box whose rows are damaged, and makes the box again on the next visit;
- that it searches the cache for a picture once, however often the panel reads it;
- that it makes a drawing, in memory or from a recording, with the ink of the drawing rendered in one strip, stores it, and makes a small one among the words in the page's own bytes;
- that it removes a drawing's recording when the drawing is made or its caller abandons the page, and stores no drawing whose entry has the wrong checksum;
- that the first scan suffices when the copy cannot be opened or written, the cache takes the last file handle, or the JPEG is too large to copy;
- that a box or an own picture whose copy failed is made again on the next visit, from every scan once the card takes the copy, and that the cache keeps a JPEG too large to copy.

```
./build/host/tests/reader_tests --gtest_filter='PagePictures.*'
```
