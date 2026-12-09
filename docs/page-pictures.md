# Page pictures

`PagePictures` (`reader/page_pictures.h`) shows a page's pictures for the book viewer ([The book viewer](book-viewer.md)).
It makes each picture at the size it is shown and in the panel's levels ([Making a picture](pictures.md#making-a-picture)), stores it in the picture cache on the card ([The picture cache](picture-cache.md)), and passes its rows from there to the glyph panel as the glyph panel makes the page's bands.

## Where a picture comes from

A bundle holds no pictures.
It records only where each picture is in the book's EPUB ([The bundle](bundle.md)): the picture's entry in the EPUB's ZIP file, from which `PagePictures` reads the picture without searching the ZIP directory.
So `PagePictures` reads a picture that the cache does not have from the EPUB.
It finds the EPUB by the bundle's name, from the way the import check names a bundle after its book ([Importing books on a device](import-check.md)).
`NextEpubPath()` (`reader/book_epub.h`) returns the names; the viewer also uses them to find the EPUB from which it imports a chapter that has not been imported yet, or from which it remakes a book's bundle ([Importing a book](book-importer.md)).
For a bundle `NAME.bundle`, or `NAME`, `PagePictures` tries these in turn:

- `NAME.epub` beside it;
- `/books/NAME.epub`, and `/books/A/B.epub` for a name of the form `A-B`, which is how the import check names the bundle of a book one folder down; `PagePictures` tries each `-` in the name in turn as the end of the folder's name;
- the same names from the top of the card, where the import check looks when `/books` has no book.

`PagePictures` uses as the EPUB the first of these files whose length is the EPUB length that the bundle records, and whose ZIP directory has the checksum that the bundle records.
`PagePictures` does not check the file's last-modified time: a bundle made on a computer records the computer's time for its EPUB, which a card's file system stores in another form, and the directory's checksum covers the name, size and checksum of every file in the EPUB.
It checks one name per step and lists no folder.
It does not open the EPUB for a book whose pictures the cache already has.
It keeps the EPUB open while the book is open, except while it has freed its memory (`GiveBackMemory()` closes the EPUB), and looks for the EPUB again when it next needs it.

A picture's key in the cache comes from what the bundle records about it: the key's source is the checksum of the EPUB's directory and where the picture's entry begins, and the key's size and time are the entry's size and checksum.
So a picture made for one bundle serves every bundle of the same EPUB, and `PagePictures` rebuilds a picture whose file changes.

## What it does

- **A page's pictures**: the page drawer adds a page's pictures, up to eight, as it draws the page, each with the size it is shown at ([The page drawer](page-drawer.md)).
  Then `PagePictures` makes the ones the cache does not have, one after another: it reads the picture's record from the bundle, looks in the cache, finds the EPUB, reads the picture's header, and then makes the picture and stores it a row at a time.
  It does not store a picture that it did not read in full, since the card may have failed.
- **Its rows**: `PagePictures` reads a picture's rows back from the cache as the glyph panel requests them, in the order of the page's rows, each time the panel requests the page's strips (once for black and white, and on a panel of four levels once more for the grays), and returns each pixel's level as ink, with black, level 0, as the most ink.
  The panel's own rules turn the ink into a light or dark gray ([The text viewer](text-viewer.md)).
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
- PNG's 32 KB window, which for a GIF holds the tables that the GIF reader decodes the compressed data with;
- 16 KB for a picture's rows as they are read;
- the picture maker, 13,344 bytes;
- the scaler's and the ditherer's rows for a picture as wide as the page.

`PagePictures` allocates each of these the first time it needs it, and keeps it.
On a device where the importer's memory does not fit beside these buffers, the viewer has `PagePictures` free them while it imports a chapter or makes a book's bundle, and `PagePictures` allocates them again when it next needs them.
`PagePictures` does not show a picture whose rows, as they are read, need more than 16 KB: the rows of every PNG picture in `corpus/` fit, and the largest need 11,202 bytes ([Real books](real-books.md)).

No call waits.
A step does one of these:

- one look for the EPUB: reading a file's size and, for a file of the right length, opening the file and opening it as a ZIP file; or one read of that ZIP file's directory;
- reading one record from the bundle and looking for its picture in the cache;
- one step of the picture maker, together with storing the row that step produces.

The object occupies 1,296 bytes on the device, and its code 8.7 KB.

## Tests

The unit tests build books whose pictures are PNG and GIF files in an EPUB, with their bundles, and check:

- that `PagePictures` makes a picture from the EPUB beside its bundle and returns it row by row as the levels it was made from, for a PNG and for a GIF;
- that it finds the EPUB by each of the names that the import check assigns to a bundle, even though the EPUB's file was written at another time;
- that it skips a file with the right name and length that is a different EPUB, and does not show a picture whose EPUB it cannot find;
- that it shows a picture that the cache holds after the picture's EPUB is gone;
- what it reports for each kind of picture it does not show, among them an interlaced GIF, and a GIF of a few bytes whose screen is too large;
- that it does not store a truncated picture;
- that it rebuilds a picture whose making its caller abandoned.

```
./build/host/tests/reader_tests --gtest_filter='PagePictures.*'
```
