# Footnotes

The [book viewer](book-viewer.md#read-a-footnote) shows a footnote over the page that refers to it, in the same way as the menu.
The page of the book stays the current page, so a footnote changes neither the saved place nor the page count.

`reader::FootnoteStack` (`books/footnote_stack.h`) keeps the open notes, and the references on the page or the note that the panel shows.
It decides which page of a note to find, where the note ends, and where a press leads.
The viewer finds, draws, and shows those pages.

## Opening and closing notes

The [page drawer](page-drawer.md) collects the references of each page as it places their markers.
The [book menu](book-menu.md) lists them, and the viewer opens the one that the reader chooses.
A reference in a note opens another note over it, up to `FootnoteStack::kMostOpen` notes.
In a note, the stack removes two kinds of reference: one that returns to the place from which the reader opened the note, and one to a note that is already open.
In the last of these notes, it removes every reference, because it cannot open another note.

When the reader closes a note, the viewer shows the page or the note below it again.
For each note, the stack stores the start or the end of the page that it showed, and the direction in which the [page finder](page-finder.md) filled that page.
The finder can then lay out the same page again.
A press that goes past the start or the end of a note closes the note.

The line below a note's page tells the reader what a press does: open the page's references, turn to the next page, or go back.

## Where a note ends

`reader::FootnoteRange` (`books/footnote_range.h`) finds the first block after the note.
It reads only the chapter's indexes, in steps of the segment reader.

- If the book marks the note, the note ends at the end of its element, or at the start of another marked note.
- In a list of notes that the book does not mark, a note ends at the next block that begins with an id, and the last note ends with the chapter.
  `FootnoteRange` recognizes such a list if the note's id and the id of another block in the chapter both have a common form for notes, such as `endnote_text_5`.
- Any other note is the paragraph to which the reference points.

If only the start of the chapter is imported, it may lack the second id that identifies such a list.
The viewer then imports the rest of the chapter, and looks for the end again.
The stack also looks for the end again if the chapter has gained blocks since the last search.

If the finder fills a page upward, the page can begin before the note.
The viewer then finds the note's first page instead.
It never draws the lines after the note's end.

If the chapter does not have the id, or the viewer cannot import or read the chapter, the viewer shows that the footnote is unavailable, and the next press closes it.
[The limits](limits.md#pages-and-the-menu) list the footnotes that the viewer cannot recognize.

## Tests

`tests/unit/reader/footnote_stack_test.cpp` tests the stack, partly with a real page finder.
`tests/unit/reader/book_viewer_footnotes_test.cpp` checks where notes end, how their pages turn, and that the viewer restores the page below.
