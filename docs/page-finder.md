# Finding a book's page

`reader::PageFinder` (`reader/page_finder.h`) finds the page the [book viewer](book-viewer.md) is asked for, and sets it: the chapter the page is in looked for in the open bundle and opened, and the page chosen by the [pager](chapter-pager.md).
It is given a goal, a chapter and how the page is to be come into, and says what looking has come to: the page, with a copy of its lines that the viewer has it [drawn](page-drawer.md) from, or that there is none.
It also sets the page after the one shown ahead, while the viewer shows it.

## What it does

- **A chapter** is a document of the book's spine that was imported and has something in it.
  The others, but a chapter refused (below) and a document not imported yet, are passed over, in whichever direction is being gone: the page after a chapter's last is the first of the next chapter there is, and the page before its first is the last of the one before.
  At a document not imported yet, looking stops and says so, for the viewer to import it; looked for again once it is (`Again()`), the page is found as it would have been, the place a book was left at among them.
  Where there is no chapter further that way, it says so, and the viewer keeps the page shown.
- **A chapter the import could not take all of** has a note, which the viewer draws and shows ([A book on the panel](book-viewer.md)), as the chapter's record in the bundle says ([Importing a chapter](chapter-import.md)).
  A chapter refused is found as its note, whichever way it is come into.
  A chapter cut short has its note as the page after its last: found when the chapter is come into at its end, or asked for down from its last line or about its end.
  A note has no lines, and nothing is set ahead from it.
- **A page is the pager's** ([A chapter in pages, on a device](chapter-pager.md)): filled down from a place, which for the next page is the line after the page shown; filled up to a place, which for the page before is the line before the page shown, and where it comes to a line that starts a page is that line's page; the first or the last page of a chapter; or the page about a place, for a page set again where the size or the face has changed.
  A page has 128 lines at the most.
- **A block is set as its record asks** ([A book's blocks in an image's faces](face-setting.md)): its size, the height of its lines, its margins and its first line's indent, the space above and below it, and each run in the face its style comes to, its spacing held to what a small page can give.
  A run's words are broken by the built-in table of its language, and not at all where no table is of it ([Where a word may be broken](hyphenation.md), "Which text a table is for"): the book's own language, which the viewer reads from its bundle as the book is opened, stands for a run that names none, and the reader's default language for a book that names none either; which table each of a chapter's languages has is worked out as the chapter is opened.
- **The faces a page is set in** are held by the setting, which gives none up: when a page is begun with more than eight held, set ahead or asked for, all are given up, and the page holds its own again.
- **Where a book was left** is found again in its chapter as it was saved ([Where a book was left](place-file.md)), and the page is the one that begins with the line that holds it; in a bundle made again under other text rules, by where it began in the source.
- **A page that cannot be set again**, of a goal that goes nowhere (the page shown set again in another size, whose chapter now has nothing), is said to be so, and the viewer shows an empty page.

## The page after, set ahead

The page after the one shown is set by the same pager, from where the page shown ends, a turn at a time (`AheadStep()`), as it would be after the press: begun with more than eight faces held, it gives them up first.
The pager gives a page's lines in records of its own, and the page found is a copy of them, so that the page after can be set while the one found is drawn and shown.
Once the page after is set (`AheadSet()`), its lines can be copied into the page found before it is asked for (`CopyAhead()`), for the viewer to draw it ahead once the page shown no longer needs its own; it stays set ahead, to be taken or given up as before.
It is set in the page shown's chapter only: the first page of the chapter after is not set ahead.
A page asked for that is the one set ahead is taken as it is, set or still being set (`TakeAhead()`), and the viewer's line for it says how long setting it took before it was asked for; looking for any other page gives it up, and so does anything that changes how pages are set (`Forget()`).
Giving it up gives up the pager's work on it, if it is still being set, and so does looking for a page while another is left part of the way set, as a page on its way is when a press the other way gives it up: the pager refuses to begin a page while another is under way, and every page after would be refused.
When it is set ahead, and for how long a turn, is the viewer's to say ([How it works a turn at a time](book-viewer.md#how-it-works-a-turn-at-a-time)).

## A step at a time

Nothing in it waits.
`SeekStep()` does one step of looking for a chapter or opening it: a record of the bundle read, or a step of the chapter's reader ([A chapter's bytes](segment.md)); and `PageStep()` one step of the pager.
Each says what looking has come to: still looking, the pager setting the page, the page found, a note found, no chapter further the way it was going, or a page that cannot be set again.
A line of log text says why a chapter could not be read, opened or set.
The viewer steps it for its turn's worth, about 20 ms, and times opening a chapter and paging apart, as the page's line has them.

## Its limits

- **Memory**: the finder is about 5 KB on the device, a part of the viewer, most of it the 4 KB page a chapter is read through; and it takes about 24 KB from the heap at `Start()`: the breaker's nodes and the setter's records, the pager's entries, and records for 128 lines twice, the pager's and the page found's.
  It gives them back at `Stop()`, for the viewer to import a chapter in, and takes them again at the next `Start()`.
- **Flash**: about 7 KB, as compiled for the device.
- **What a book can do to it**: have a page set wrong, and nothing worse.
  A chapter that cannot be opened or set is said and passed over.

## Checked

Its unit tests write bundles and step it as the viewer does: a chapter with nothing in it passed over; a chapter not imported said, and its page found once it is, the page where a book was left among them; a chapter refused found as its note from either side, and the note after a chapter cut short found down from its last line and at its end; no chapter further either way, and a page that cannot be set again, each said; a page set ahead, a turn at a time, taken as the page asked for, and the same, line for line, as the page set when asked for; what was set ahead given up when how pages are set changes; and the page where a book was left found in its chapter.
The book viewer's tests press Up, Right and Left while the page after the one shown is part of the way set ahead, and Left while the chapter after is being opened or its first page set, and then turn pages as ever.
The rest of what it does is checked through the book viewer's tests, which find every page through it ([A book on the panel](book-viewer.md#checked)).
