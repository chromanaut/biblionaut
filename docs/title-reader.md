# The title of a book that has not been opened

`reader::TitleReader` (`books/title_reader.h`) reads the title and the author of a book from its EPUB, and finds the book's cover there.
The [library](screens.md#the-library) uses `TitleReader` for the row of a book that has never been opened, or whose [EPUB has been replaced](library-index.md#an-epub-replaced-by-another), and stores the result in its [index](library-index.md).
After a firmware update that changes the [rules for finding covers](library-index.md#a-cover-that-other-rules-looked-for), the library also uses `TitleReader` for books whose index record has no cover.

It makes no bundle and writes nothing.
A bundle needs a record of every file and several writes to the card; a row needs two lines of text, and to know which file is the cover.

## How it reads a book

The caller borrows the memory with `Take()`, calls `Begin()` with the name of a file in `/books`, and calls `Step()` until it returns false.
It can then begin another book, and calls `Release()` after the last one.

Each step does one of these:

1. opens the file;
2. finds the ZIP file's directory;
3. does one step of the [package reader](package.md#the-title-the-author-and-the-cover-alone), which looks for `container.xml` and the package file, reads the package file, and looks for the cover in the ZIP file's directory;
4. reads a block of the directory for its checksum, once the package reader has found a cover that a row can show.

So a step reads at most five blocks of 4 KB from the card.
For each of the books in `corpus/`, the whole reading takes at most 13 such reads.

`Ended()` returns how the reading ended:

- `kRead`: `Title()`, `Author()`, and `Cover()` return what the book names, or nothing where it names none;
- `kUnreadable`: the file is not an EPUB, or is a damaged one, so reading it again would end in the same way;
- `kCardFailed`: the card failed or the file is gone, so the caller can try again later.

## The cover

`Cover()` returns an `EpubCover` (`books/epub_cover.h`): what the book's [bundle](bundle.md) would record of the cover's file, how many pictures the book has, the size of the EPUB, and the checksum of its ZIP directory.
The reader does not decode the picture.
The [library's index](library-index.md) keeps it in the book's record, and [`PagePictures`](page-pictures.md#the-books-epub) later makes the cover from them, without another reading of the package.
Because they are what the bundle records, the reader of the book finds the same picture in the [picture cache](picture-cache.md) once the book has been opened.

`Shown()` is false where the book has no cover that a row can show:

- the package reader finds [no cover](package.md#which-file-is-the-cover), or the EPUB lacks the cover's file;
- the cover is an SVG file, or has no media type that the firmware can show;
- the package file or the ZIP directory is damaged past the title and the author;
- the metadata names the cover but comes after the manifest, which the EPUB format does not allow, and the manifest does not mark the cover.

## Its memory

It borrows about 66 KB between `Take()` and `Release()`: a window of 32 KB and the ZIP entry's reader, and then a 4 KB block for the file, the package, and 24 KB for the XML parser.
It uses one file for the ZIP file's directory and for the entries, unlike the code that opens a book to read it, because it needs only two entries.
The checksum is read into the ZIP window, which the package reader has finished with by then.

On a device without PSRAM, the memory is the first block of the [reader workspace](import-memory.md#reader-workspace), where the book viewer makes pictures and imports chapters.
The viewer frees that block as it leaves for the library, and the library calls `Release()` before it returns to a book.
The library also calls `Release()` before it makes [covers](library-cover.md), which uses that block too.
Without a workspace, the memory comes from the heap.
Where the memory is not free, `Take()` returns false, and the library shows the names of the files.

## Tests

`tests/unit/reader/title_reader_test.cpp` reads books from a simulated card, one after another.
It checks the bound on each step's reads, that a failure of the card at any read is not reported as a fault of the book, and that the reader returns all the memory it borrowed, also in the middle of a book.
It checks that the cover is the one that the book's bundle records, with the same number and checksum, and that a book has none where a row could not show it.
