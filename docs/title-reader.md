# The title of a book that has not been opened

`reader::TitleReader` (`reader/title_reader.h`) reads the title and the author of a book from its EPUB.
The [library](screens.md#the-library) uses it for the row of a book that has never been opened, or whose EPUB has been replaced by another, and its [index](library-index.md) keeps what it finds.

It makes no bundle and writes nothing.
A bundle needs the whole package, a record of every file and several writes to the card; a row needs two lines of text.

## How it reads a book

The caller borrows the memory with `Take()`, calls `Begin()` with the name of a file in `/books`, and calls `Step()` until it returns false.
It can then begin another book, and calls `Release()` after the last one.

Each step does one of these:

1. opens the file;
2. finds the ZIP file's directory;
3. does one step of the [package reader](package.md#the-title-and-the-author-alone), which looks for `container.xml` and the package file, and reads the package file as far as the title and the author.

So a step reads at most five blocks of 4 KB from the card.
For each of the books in `corpus/`, the whole reading takes at most seven such reads.

`Ended()` returns how the reading ended:

- `kRead`: `Title()` and `Author()` return what the book names, or nothing where it names none;
- `kUnreadable`: the file is not an EPUB, or is a damaged one, so reading it again would end in the same way;
- `kCardFailed`: the card failed or the file is gone, so the caller can try again later.

## Its memory

It borrows about 66 KB between `Take()` and `Release()`: a window of 32 KB and the ZIP entry's reader, and then a 4 KB block for the file, the package, and 24 KB for the XML parser.
It uses one file for the ZIP file's directory and for the entries, unlike the code that opens a book to read it, because it needs only two entries.

On a device without PSRAM, the memory is the first block of the [reader workspace](import-memory.md#reader-workspace), where the book viewer makes pictures and imports chapters.
The viewer frees that block as it leaves for the library, and the library calls `Release()` before it returns to a book.
The library also calls `Release()` before it makes the [open book's cover](library-cover.md), which uses that block too.
Without a workspace, the memory comes from the heap.
Where the memory is not free, `Take()` returns false, and the library shows the names of the files.

## Tests

`tests/unit/reader/title_reader_test.cpp` reads books from a simulated card, one after another.
It checks the bound on each step's reads, that a failure of the card at any read is not reported as a fault of the book, and that the reader returns all the memory it borrowed, also in the middle of a book.
