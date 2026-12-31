# Footnotes

The [book viewer](book-viewer.md#read-a-footnote) shows a footnote over the page that refers to it, as it shows the menu.
`reader::FootnoteStack` (`books/footnote_stack.h`) holds the notes that are open, and the references of the page or the note on the panel.
It decides which page of a note to find, where the note ends, and where a press leads.
The viewer finds, draws, and shows those pages.
The page of the book stays underneath, so reading a note changes neither the saved place nor the page count.

## Opening and closing notes

The [page drawer](page-drawer.md) collects the references of each page as it places their markers.
The [book menu](book-menu.md) lists them, and the viewer opens the one that the reader chooses.
A reference in a note opens another note over it, up to eight (`FootnoteStack::kMostOpen`).
The stack leaves out two kinds of reference in a note: one that leads back to where the note was opened from, and one to a note that is already open.
The references of the eighth note lead nowhere, so the stack keeps none of them.

Closing a note shows what was under it again.
For each note, the stack keeps where the page that it showed begins or ends, and the direction in which the [page finder](page-finder.md) filled that page.
The finder then lays out the same page again.
A press past either end of a note closes it.

The line below a note's page names what a press does: it opens the page's references, goes on to the next page, or goes back.

## Where a note ends

`reader::FootnoteRange` (`books/footnote_range.h`) finds the first block after the note, in the chapter's own indexes and one step of the segment reader at a time.

- A note that the book marks as one ends where its container ends, or where another note begins.
- In a list of notes that the book does not mark, a note ends at the next block with an id, and the last note ends with the chapter.
  The range recognizes such a list by its ids: the note's own id and that of another block in the chapter must both have a common name for a note, such as `endnote_text_5`.
- Any other note is the paragraph that the reference points to.

If only the start of the chapter is imported and the range finds no other such id, the viewer imports the rest of the chapter and looks for the end again.
The stack also looks for the end again when the chapter has gained blocks since it last did.

A page that the finder filled upward can begin in the note before.
The viewer then finds the note's first page instead, and it never draws the lines after the note's end.

If the chapter lacks the id, or the viewer cannot import or read the chapter, the viewer states that the footnote is unavailable, and the next press closes it.

## Tests

`tests/unit/reader/footnote_stack_test.cpp` checks the order of the notes, the references that the stack leaves out, its limit, and its words.
With a real [page finder](page-finder.md), it also checks a page filled upward past the note's first line, the return to such a page, a note whose chapter gains blocks, and a card that fails to read.
`tests/unit/reader/book_viewer_footnotes_test.cpp` checks where notes end, how their pages turn, and that closing one restores the page under it.
[The limits](limits.md#pages-and-the-menu) list what the viewer can miss.
