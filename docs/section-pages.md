# Numbering pages by section

The [book viewer](book-viewer.md) uses the same contents entry for [the title](page-chrome.md#the-title-of-a-pages-part) and the page number in the footer.
A section runs from that entry to the next distinct entry in reading order, or to the end of the book.
The chapter buttons still move between spine documents.
The [book percentage](book-progress.md) is independent of the section count.

Suppose the first file has four pages and the second has three.
One heading starts the book and another starts page three of the first file.
There are no more headings.

| File | Pages in the file | Footer title | Footer numbers |
| --- | --- | --- | --- |
| First | 1 to 2 | One | 1/2, 2/2 |
| First | 3 to 4 | Two | 1/5, 2/5 |
| Second | 1 to 3 | Two | 3/5, 4/5, 5/5 |

## Which pages belong to a section

`ChapterTitles::SectionAt` uses the first line of the displayed page.
A heading partway down a page leaves that page with the earlier title and number.
Such a page can end on a counted page that belongs to the next section, and then has the last number of its own section.
Several contents entries at the same place make one boundary and the title lookup breaks the tie.
A missing id follows the title lookup's fallback to the start of the document.
With no preceding entry, each document's untitled pages form their own run, ending at its first heading if it has one.
With no entries in the book, the footer therefore numbers each document separately.

`PageCount` records the pages that Down would show starting at the beginning of each document.
`StartsBefore` counts the starts strictly before a heading.
Subtracting the ranks of two headings counts exactly the starts between them, including a start at the first heading.
A section crossing a file boundary can include the end of the first document, any whole documents in between, and the beginning of the last document.
Empty and refused documents contribute no pages.

`SectionPages::Number` adds the earlier documents' contributions to the page number within the current document after subtracting the starts before the section.
A jump can open a heading between counted starts, even in a section so short that it has no counted starts.
The viewer treats a page that ends before the section's first counted start as page one and shows 1/1 if the entire section has no counted starts.
It leaves the page breaks alone.

## When the number is available

[Page preparation](page-preparation.md#sections-that-span-documents) uses the open document's count directly.
A boundary in a gap between saved starts can use a [saved heading rank](contents-places.md).
If the rank is missing or outside the possible range, the viewer may need to lay out a few pages again.
The viewer does this on a temporary copy of the count to keep the starts near the displayed page.

For other documents, the viewer tries each document's own [saved count](page-index.md) and [layout key](pagination-key.md).
It reads one additional segment directory at a time to verify the languages that choose the hyphenation tables.
It counts missing pages in idle turns.
Where the document, or all but its start, has not been imported yet, the viewer waits until the importer has imported it.
The page index saves completed document counts and their retained starts.
A walk through the saved counts of several documents [opens their file once](page-index.md#using-the-index).

`SectionPages` keeps the contributions of 128 consecutive documents (`SectionPages::kMostKept`), in two bytes each.
The 128 cover the whole section and the documents around it, or, in a longer section, the documents nearest to the one shown.
It also keeps the section's totals, and adjusts them when the reader moves to another document of the same section: it adds or subtracts the contributions of the documents between the two.
So once a section has its number, a move within it reads no other document's count, except a move past documents whose contributions it no longer keeps in a section of more than 128.
Changing the book or layout clears the contributions and the totals.
A document can end one section and begin another, and its one entry then holds its pages in the section used last.

The [page index](page-index.md) checks every sector in a neighboring document's record while keeping only a summary.
A whole document needs just its total.
For a partial document it also needs the number of starts before the heading.
Only a miss or a gap that hides the heading's rank needs a second `PageCount` and pager.

With the [reader workspace](import-memory.md#reader-workspace), these operations use memory that the ZIP and image decoders have released.
The section reader returns it before starting a picture or an import.
A plain text turn can keep the partial count and abandon just the page in progress.
With individual allocations the same objects use the heap.
If an allocation fails, the viewer leaves the number out and can try again on a later drawing.

Some documents cannot be counted: one with [more pages than a count can have](limits.md#pages-and-the-menu), one whose text the viewer cannot read, or one with a page that it cannot lay out.
A section with such a document has no numbers.
`SectionPages` tries a document that failed once more, on a later drawing, because the card may have failed a single read, or the page shown may have needed too many faces.
It counts a document that is too long only once.
Then it logs a line such as `book: chapter 2: its pages are not counted for its section, since it is too long`, and does not count the document again until the book or the layout changes.
When the reader opens the document itself, the viewer counts it as it counts any other.

The footer leaves the number blank while a required count or boundary is unknown.
The viewer can use a newly completed number on the next drawing without refreshing the page already on the panel.

## Tests

`tests/unit/reader/book_viewer_page_numbers_test.cpp` checks the drawn numbers across file boundaries, turns, jumps, restarts, imports, and interruptions.
One test moves at random through a book with sections of every kind, changes the size and the margins, and starts the viewer again; it compares each number with one worked out from where all the pages begin.
Another counts the reads of the card in sections of 30 documents and of more than `kMostKept`: a move within the section reads no more than the same move in a book where each document is its own section.
`tests/unit/reader/page_count_test.cpp` checks the ranks at and between page starts.
Run `build/host/tests/reader_tests --gtest_filter='BookViewer.*Section*:BookViewer.*Count*:BookViewer.*Heading*:BookViewer.*Continuation*:PageCount.*'`.
