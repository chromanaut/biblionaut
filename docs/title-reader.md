# The title of a book that has not been opened

The [library](screens.md#the-library) shows the title, the author, and the [cover](library-cover.md) of every book, including books that the reader has never opened.
Such a book has no [bundle](bundle.md), and making one requires a record of every file in the EPUB and several writes to the card.
So `TitleReader` (`books/title_reader.h`) reads only the title, the author, and the location of the cover from the EPUB.
It writes nothing to the card.

The library uses `TitleReader` for three kinds of book, and stores each result in its [index](library-index.md):

- a book that has never been opened;
- a book whose [EPUB has been replaced](library-index.md#an-epub-replaced-by-another);
- a book without a cover in its index record, after a firmware update that changes the [rules for finding covers](library-index.md#a-cover-that-other-rules-looked-for).

## How it reads a book

`Step()` does one of these in each call:

1. It opens the file.
2. It advances the [ZIP directory search](zip.md) one step, even for a long ZIP comment.
3. It does one step of the [package reader](package.md#the-title-the-author-and-the-cover-alone), which finds and reads the package file, and then looks for the cover's file in the ZIP directory.
4. If the package reader has found a cover that a row can show, it reads one block of the ZIP directory for the checksum.

A step reads at most five blocks of 4 KB from the card.

`Ended()` distinguishes a damaged book from a failed card.
After `kUnreadable`, another attempt would end in the same way, so the library stores a record without a title.
After `kCardFailed`, the library stores nothing and tries again later.

## The cover

`Cover()` returns an `EpubCover` (`books/epub_cover.h`), which holds what a bundle would record about the cover.
`TitleReader` does not decode the picture.
[`PagePictures`](page-pictures.md#the-books-epub) later makes the cover from the `EpubCover`, without reading the package again.
Once the reader has opened the book, `PagePictures` finds the same cover in the [picture cache](picture-cache.md), because the bundle records the same facts.

`EpubCover::Shown()` returns false if the library cannot show a cover for the book:

- The package reader finds [no cover](package.md#finding-the-cover), or the EPUB lacks the cover's file.
- The cover is not a JPEG, a PNG, or a GIF.
- The package file or the ZIP directory is damaged, but the title and the author are still readable.
- Only the metadata identifies the cover, and it comes after the manifest, which the EPUB format does not allow.

## Memory

`TitleReader` borrows about 66 KB between `Take()` and `Release()`.
Most of that is the 32 KB window of the ZIP reader, 24 KB for the XML parser, and a 4 KB block for the file.
One `BlockFile` serves both the ZIP directory and the entries, because the package reader reads only two entries.
The code that opens a book uses two `BlockFile`s.
`TitleReader` reads the directory for the checksum into the ZIP window, which the package reader no longer needs by then.

On a device without PSRAM, the memory is in the first block of the [reader workspace](import-memory.md#reader-workspace), which the book viewer uses to make pictures and import chapters.
The viewer frees the block before it shows the library, and the library calls `Release()` before it returns to a book.
The library also calls `Release()` before it makes covers, because `PagePictures` uses the same block.
Without a workspace, `TitleReader` allocates the memory on the heap.
If the memory is not free, `Take()` returns false, and the library shows the file names of the books whose titles it could not read.

## Tests

```
./build/host/tests/reader_tests --gtest_filter='TitleReader.*'
```

The tests in `tests/unit/reader/title_reader_test.cpp` read books from a simulated card.
They make each read from the card fail, and check the limit on each step's reads and that `EpubCover` matches the book's bundle.
