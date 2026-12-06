# The pictures of a book's pages

`PagePictures` (`reader/page_pictures.h`) is how the book viewer ([A book on the panel](book-viewer.md)) shows a page's pictures: each is made the size it is shown and the panel's levels ([Making a picture](pictures.md#making-a-picture)), kept in the cache of pictures on the card ([Keeping what is shown](picture-cache.md)), and its rows given to the glyph panel from there as the page's bands are made.

## Where a picture comes from

A bundle has no picture in it, only where each is in the book's EPUB ([The file a book is imported into](bundle.md)): the entry in the EPUB's ZIP file, from which it is read without the directory being searched.
So a picture the cache does not have is read from the EPUB, and the EPUB is found by the bundle's name, as the import check names a bundle after its book ([Importing books on a device](import-check.md)); `reader/book_epub.h` gives the names, which the viewer looks under too for the EPUB a chapter not imported yet is imported from ([Importing a book](book-importer.md)).
For a bundle `NAME.bundle`, or `NAME`, these are looked at in turn:

- `NAME.epub` beside it;
- `/books/NAME.epub`, and `/books/A/B.epub` for a name that is `A-B`, which is what the import check calls the bundle of a book one folder down, each `-` in the name tried in turn for where the folder's name ended;
- the same from the top of the card, which the import check looks in when `/books` has no book.

The first that is as long as the bundle says its EPUB is, and whose ZIP directory has the checksum the bundle says, is it.
When the file was last written is not looked at: a bundle made on a computer has the computer's time for its EPUB, which a card's file system keeps in another form, and the directory's checksum covers the name, size and checksum of every file in the EPUB.
One name is looked at a step and no folder is listed; and nothing of the EPUB is opened for a book whose pictures the cache has.
The EPUB is kept open while its book is.

A picture is known to the cache by what the bundle says of it: its source is the checksum of its EPUB's directory and where its entry begins, and its size and time are the entry's size and checksum.
So a picture made for one bundle serves every bundle of the same EPUB, and one whose file changes is made again.

## What it does

- **A page's pictures**, up to eight, are added as the page is drawn, each with the size it is shown; then those the cache does not have are made, one after another: its record read from the bundle, the cache looked in, the EPUB found, the picture's header read and then the picture made and kept a row at a time.
  A picture not read whole is not kept, the card having perhaps failed.
- **Its rows** are read back from the cache as the glyph panel asks for them, in the order of the page's rows, once in black and white and once for the grays, and each pixel's level given as ink: black, level 0, the most.
  The panel's own rules make a light or dark gray of the ink ([Trying faces on the panel](text-viewer.md)).
- **What it does not show**: a drawing, which is not drawn in a page yet; a file that is not a picture, or is not in the book; one whose EPUB is not found; one of more pixels than the picture maker takes, which would take minutes ([Making a picture](pictures.md#making-a-picture)); and one its reader stops on, an interlaced PNG or GIF among them, or the cache will not keep.
  Each is shown as nothing, and what became of it is said, in the words the book viewer's line uses (below).
- **Given up**: a page given up while its pictures are being made leaves the one in hand unfinished in the cache, which is found damaged and made again when it is next wanted.

## Memory and work

Reading a page's pictures from the cache takes about 4.5 KB from the heap: the cache's sectors gathered into reads of 4 KB, and a row as it keeps it.
Making one the cache does not have takes about 106 KB more: the EPUB's block of 4 KB and the ZIP reader's window of 32 KB, PNG's window of 32 KB, in which a GIF's tables are undone, 16 KB for the rows of a picture as it is read, the picture maker of 13,344 bytes, and the scaler's and the ditherer's rows for a picture as wide as the page.
Each is taken the first time it is wanted, and kept; the viewer has them given back while it imports a chapter where the importer cannot have its memory beside them, and they are taken again as they are next wanted.
A picture whose rows as it is read need more than 16 KB is not shown: of the public books' 2,435 PNG files all but 73 fit.

Nothing waits.
A step is one of: a look for the EPUB (a file's size, opening it as a ZIP file, or one read of its directory), a record read from the bundle, a look in the cache, or a step of the picture maker and the row it gives being kept.
The object is 1,296 bytes on the device, and its code 8.7 KB.

## Checked

The unit tests make books whose pictures are PNG and GIF files in an EPUB, with their bundles, and hold it to a picture made from the EPUB beside its bundle and given back row by row as the levels it was made of, a PNG and a GIF; to the EPUB found by each of the names the import check gives a bundle, and found though its file was written at another time; to a file of the right name and length that is another EPUB passed over, and a picture whose EPUB is nowhere not shown; to a picture the cache has shown with its EPUB gone; to what it says of each kind of picture it does not show, an interlaced GIF among them, and a GIF of a few bytes whose screen is too large; to a picture cut short not kept; and to a picture whose making was given up made again.

```
./build/host/tests/reader_tests --gtest_filter='PagePictures.*'
```
