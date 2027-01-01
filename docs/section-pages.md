# Numbering pages by section

The footer of the [book viewer](book-viewer.md) shows the title of a section and the number of the page in that section.
A section begins at an entry of the book's table of contents.
It ends where the next entry at a later place begins, or at the end of the book.
It can begin and end in the middle of a document of the spine, and it can span several documents.
The viewer counts the pages of each document separately, and `SectionPages` (`books/section_pages.h`) combines these counts.

For example, a book has two files and two entries in its contents.
The first entry points to the start of the first file, and the second points to the third page of that file.

| File | Pages in the file | Footer title | Footer numbers |
| --- | --- | --- | --- |
| First | 1 to 2 | One | 1/2, 2/2 |
| First | 3 to 4 | Two | 1/5, 2/5 |
| Second | 1 to 3 | Two | 3/5, 4/5, 5/5 |

The chapter buttons move between documents, not between sections, and the [book percentage](book-progress.md) does not use the sections.

## Which pages belong to a section

The page number uses the same entry as [the title](page-chrome.md#the-title-of-a-pages-part).
`ChapterTitles::SectionAt()` returns the section of the page's first line.

- A heading that begins in the middle of a page does not change that page's title or number.
- Entries at the same place are one boundary.
- An entry whose id the document does not have counts as an entry at the start of the document.
- The pages of a document before the book's first entry have no title, and are numbered as a separate section.
  In a book without a table of contents, each document is therefore numbered separately.

A document's count holds the places where the pages begin if the reader turns forward from the document's start.
`PageCount::StartsBefore()` returns how many of them are before a heading.
For a section within one document, the difference between the two headings' results is the number of pages.
For a longer section, `SectionPages` adds the end of the first document, all documents between, and the beginning of the last document.
Empty documents and refused documents add no pages.

If the reader goes to an entry, the page begins at the heading, which need not be the start of a counted page.
So two cases need a rule:

- A page that ends before the section's first counted page has the number 1.
  If the section has no counted pages at all, the footer shows 1/1.
- A page that ends in a counted page of the next section has the last number of its own section.

## When the number is available

The footer shows no number until every count and boundary of the section is known.
If the viewer finds the number after it has drawn the page, it shows the number at the next drawing, and does not refresh the page only for the number.

**The open document.**
[Page preparation](page-preparation.md#sections-that-span-documents) provides its count.
The count of a long document keeps only some of the page starts, so a heading can be between two of them.
In that case, `SectionPages` needs the entry's [rank](contents-places.md), the number of the document's pages that begin before the heading.
It uses the rank on the card if the count allows that number.
Otherwise, it lays out the missing pages while the viewer is idle, and saves the rank.
It uses a copy of the count for this, so that the count keeps the starts near the page shown.

**Another document of the section.**
`SectionPages` reads the document's [saved count](page-index.md) from the card.
The [key](pagination-key.md) of that count depends on the document's languages, so it first opens the document's segment.
If the card has no count, it lays out the document's pages while the viewer is idle, and saves the count.
If the importer has not imported the whole document, `SectionPages` waits for it.
While it reads the saved counts of whole documents, one after another, [the file stays open](page-index.md#using-the-index).

`SectionPages` remembers how many pages each of up to `SectionPages::kMostKept` consecutive documents adds to its section.
These are the documents of the section and around it or, if the section has more documents, the ones nearest to the document shown.
When the reader moves to another document of the same section, `SectionPages` adjusts its totals by the pages between the two documents.
It reads counts again only if it does not remember one of the documents between them.
It remembers only one number for each document.
For a document that ends one section and begins another, this is the number for the section that it counted last.
A change of the book or of the layout clears all of these numbers.

## Documents that cannot be counted

If one document of a section cannot be counted, the section has no numbers.
This happens if the document has [more pages than a count can have](limits.md#pages-and-the-menu), or if the viewer cannot read its text or lay out one of its pages.

`SectionPages` tries a failed document once more, at a later drawing.
The card may have failed only one read, or the page shown may have needed too many [faces](page-finder.md#releasing-faces).
After a second failure, or if the document is too long, it logs the reason, and does not try again until the book or the layout changes:

```
book: chapter 2: its pages are not counted for its section, since it is too long
```

If the reader opens that document, the viewer counts it as usual.

## Memory

To read or count another document, `SectionPages` allocates a segment reader with its page buffer, and a `PageIndex`.
It also allocates a `PageCount` and a pager if the card has no count, or if it has to lay out pages near a heading.
With the [reader workspace](import-memory.md#reader-workspace), these objects use the memory of the ZIP and picture decoders.
So `SectionPages` frees them before the viewer draws a picture or begins an import.
Without the workspace, they are on the heap.
If an allocation fails, the footer shows no number, and `SectionPages` can try again at a later drawing.

When the reader turns the page during a count, `SectionPages` keeps the pages that it has counted, and abandons only the page that it is laying out.

## Tests

```
./build/host/tests/reader_tests --gtest_filter='BookViewer.*Section*:BookViewer.*Count*:BookViewer.*Heading*:BookViewer.*Continuation*:PageCount.*'
```

`tests/unit/reader/book_viewer_page_numbers_test.cpp` checks the numbers that the viewer draws.
One test moves at random through a book with every kind of section, and compares each number with a second calculation from the starts of all the pages.
Others count the reads of the card for moves within a long section.
