# A book on the panel

In place of the test pattern, the application can show a book
(`reader/book_viewer.h`): the chapters imported into the bundles in the
card's `/pages` ([The file a book is imported
into](bundle.md)), a page at a time, set
in the faces of the fonts image as the book's styles ask. It is the first
place every piece between a bundle and the panel works together in the
application's loop: the reader of a chapter's segment, the pager, the
setting of a block in an image's faces, the placing of a line's glyphs
and the showing of them in the panel's grays. It is not the reader: it
opens no EPUB and imports nothing, and of what a reader would keep from
one run to the next it keeps only where each book was left.

A bundle is made on a computer, by `bn-bundle` ([A bundle made from a
book](bundle.md#a-bundle-made-from-a-book)):

```
bn-bundle make book.epub card/pages/book.bundle
bn-bundle import book.epub card/pages/book.bundle all
```

Or on a device, by the import check told to make its bundles there
(`-DBN_IMPORT_CHECK_FOLDER=/pages`, [Importing books on a
device](import-check.md)), from the books in the card's `/books`.

On the desktop, with `BN_BOOK` naming an image `bn-font` made and
`BN_STORAGE` the folder that stands for the card:

```
BN_STORAGE=card BN_BOOK=build/host/fonts/fonts.bnfn ./build/window/app/desktop/biblionaut-desktop --window
```

On a device, a firmware built for it shows the bundles on the card in the
faces of the image in its `fonts` partition ([Fonts on a
device](fonts.md#fonts-on-a-device) says how an image gets there):

```
tools/idf --device x4 -DBN_BOOK_VIEWER=ON build flash        # back to normal: -DBN_BOOK_VIEWER=OFF
```

| Button | What it does |
|---|---|
| Down | The next page, by a half refresh |
| Up | The page before |
| Right | The chapter after, from its start |
| Left | The chapter before, from its start |
| Confirm | The next of the image's sizes, from where the page shown begins |
| Confirm, held | The sans in place of the serif, or the serif again, from the same place |
| Back | The next book, where it was left; after the last, the first |
| Back, held | The next way lines are justified: ragged, as the book says, justified, and round again, on the page shown |

Lines are ragged to begin with: a paragraph the book spreads to both sides
stands at the left, as one it says nothing of does ([A book's blocks in an
image's faces](face-setting.md)). Held, Back has them as the book says,
then justified, a paragraph the book sets at the left spread to both sides
as well. On the desktop, `BN_BOOK_JUSTIFY` set to `ragged`, `book` or
`justified` chooses how they are to begin with. Neither the way chosen nor
the size nor the face is kept from one run to the next.

## What it does

- **The books** are the files of the folder, in the order of their names,
  64 at the most; a name that begins with a dot is passed over. A file
  that is no bundle is shown as an empty page, and a line says why.
- **A chapter** is a document of the book's spine that was imported and
  has something in it. The others are passed over, in whichever direction
  is being gone: the page after a chapter's last is the first of the next
  chapter there is, and the page before its first is the last of the one
  before. At either end of the book the page shown stays, and a line says
  there is nothing further.
- **A page is the pager's** ([A chapter in pages, on a
  device](chapter-pager.md)): filled down from the line after the page
  shown; filled up to the line before it, which where it comes to a line
  that starts a page is that line's page; or, where the size or the face
  has changed, the page about the place the page shown began at. The
  page's text is 24 pixels in from each edge of the panel: 432 by 752 on
  an X4. A page has 128 lines at the most.
- **A block is set as its record asks** ([A book's blocks in an image's
  faces](face-setting.md)): its size, the height of its lines, its
  margins and its first line's indent, the space above and below it, and
  each run in the face its style comes to. Words are broken by the
  built-in table for American English, whatever a book's language.
- **A page is drawn from the chapter again.** The pager says which lines
  are on a page and not their text. So the blocks the lines are of are
  read again, the first by the chapter's index and the rest on from it,
  each asked of the setting in the order the pager asked; and each line's
  text is given to the placer ([Where a line's glyphs
  go](line-placer.md)) with the pen at the block's margin, its baseline
  where the line's top and the block's line height put it, and what a
  line set to both sides has over to spread. A line stands to the left,
  to the right or in the middle as its block says.
- **A capital that is dropped is drawn beside its lines**, as the setting
  says it comes to ([A book's blocks in an image's
  faces](face-setting.md#a-capital-that-is-dropped)): its characters are
  found in the block's text as the pager found them, its picture filled
  from its outline a strip of 16 rows a step ([Fonts](fonts.md),
  "Outlines, for letters larger than text"), and placed with the page's
  glyphs, its top level with the first line's capitals and standing on
  the last line beside it. The lines beside it begin as far on as it is
  wide, or, in a block read from right to left, end that far short of
  the right. A line of log text says what each came to and how long it
  took to fill. The pictures of a page's capitals take 16 KB at the
  most, one as large as a capital may be or several smaller; one there
  is no room left for is not drawn, and the page's line says so.
- **It reads the image a face at a time**, as a device has to
  ([Reading the image](fonts.md#reading-the-image)). The setting holds
  each face a page asks for and gives none up; when a page is begun with
  more than eight held, all are given up, and the page holds its own
  again. A line says what is held whenever that has changed.

What it does not draw yet: a picture, whose place is left empty but for
the mark a face has for a character it lacks; a rule; a list's marker;
and anything under or through text.

## Where a book was left

Where each book was left is saved on the card, in the folder's
`.places`, a file for each book of the bundle's name ([Where a book was
left](place-file.md)); the folder's name begins with a dot, so it is no
book. A page's place is where it begins, and it is saved:

- **once the page has been shown, grays and all, and half a second has
  gone by** with nothing else asked for. Pages turned one after another
  are not each saved, and the page stopped at is; the power going loses
  at most the page shown in the last half second;
- **before the panel is put to sleep**, and **before another book is
  opened**, if the page shown has not been saved by then;
- and only if it is not the place saved already.

A book is opened where it was left, if the place saved is of the same
EPUB as its bundle and of a chapter the bundle has; otherwise from its
start, and a line says why. A bundle made again under other text rules
has the place found again in it by where it began in the source. A run
begins in the first size and the serif, whatever a book was left in, and
then a page begins with the line that holds the place: so a book left in
another size has its place saved again as that line's. On a tour no place
is read or saved, so that a tour is the same every time.

## How it works a turn at a time

Nothing in it waits. A turn of the loop works for about 20 ms: a bundle
and a chapter are opened a step at a turn's worth, the pager stepped, a
block read an item at a step and its text given to the placer 512 bytes
at a step, and the panel's rows written a band at a step. What a button
asks for is done once the page under way is on its way to the panel: a
page whose rows are still being written is given up for what was asked,
and one already shown gives up its grays. If what was asked comes to
nothing (the page after a book's last), a page given up for it is made
and shown again.

The page is kept as the text viewer keeps one, and shown the same way
(`reader/glyph_panel.h`): a list of its glyphs, 12 bytes each and 3,072
at the most, from which the panel's rows are made a band of 16 at a time,
first in black and white and then, on a panel of four levels, the marks
for its gray pass ([Trying faces on the panel](text-viewer.md) says
more). The faces a page's glyphs are of stay held until the page is shown.

For each page shown, a line says where it is and where the time went;
for a book, what it is; and for a place saved, how long saving took.
From the desktop, with two books of `corpus/` on a card with no place
saved and the image of the `noto` preset: the first book's first page and
the next, the first page of the chapter after and the one after that,
that page again in the next size, and the second book:

```
book: 1-pg11-images-3.bundle: 15 chapters, its body serif; read in the serif at 30 px
book: chapter 1 at 0+0, 1 line, 1 glyph: opened 0 ms, paged 0 ms, drawn 0 ms, planes 1 ms, refresh 3598 ms, gray planes 2 ms, gray pass 221 ms
book: 1 face held, 227 KB of the image; 384 KB mapped; 0 runs in another face for want of a number, 0 for want of room
book: its place is saved, chapter 1 at 0+0, in 0 ms
book: chapter 2 at 0+0, 14 lines, 268 glyphs: opened 0 ms, paged 2 ms, drawn 0 ms, planes 7 ms, refresh 1584 ms, gray planes 7 ms, gray pass 217 ms
book: 3 faces held, 806 KB of the image; 1024 KB mapped; 0 runs in another face for want of a number, 0 for want of room
book: its place is saved, chapter 2 at 0+0, in 0 ms
book: chapter 3 at 0+0, 11 lines, 241 glyphs: opened 0 ms, paged 2 ms, drawn 1 ms, planes 7 ms, refresh 1586 ms, gray planes 7 ms, gray pass 223 ms
book: 4 faces held, 1139 KB of the image; 1472 KB mapped; 0 runs in another face for want of a number, 0 for want of room
book: its place is saved, chapter 3 at 0+0, in 0 ms
book: chapter 3 at 1+266, 17 lines, 360 glyphs: opened 0 ms, paged 7 ms, drawn 1 ms, planes 9 ms, refresh 1592 ms, gray planes 8 ms, gray pass 224 ms
book: 5 faces held, 1384 KB of the image; 1792 KB mapped; 0 runs in another face for want of a number, 0 for want of room
book: its place is saved, chapter 3 at 1+266, in 0 ms
book: read in the serif at 34 px
book: chapter 3 at 1+256, 15 lines, 285 glyphs: opened 0 ms, paged 8 ms, drawn 1 ms, planes 8 ms, refresh 1581 ms, gray planes 8 ms, gray pass 213 ms
book: 2 faces held, 579 KB of the image; 768 KB mapped; 0 runs in another face for want of a number, 0 for want of room
book: its place is saved, chapter 3 at 1+256, in 0 ms
book: 2-jane-austen_pride-and-prejudice.bundle: 65 chapters, its body serif; read in the serif at 34 px
book: chapter 1 at 0+0, 1 line, 1 glyph: opened 0 ms, paged 0 ms, drawn 0 ms, planes 1 ms, refresh 1588 ms, gray planes 2 ms, gray pass 222 ms
book: 1 face held, 279 KB of the image; 384 KB mapped; 0 runs in another face for want of a number, 0 for want of room
book: its place is saved, chapter 1 at 0+0, in 0 ms
```

And the next run, with nothing pressed: the first book where it was
left, in the first size, where the page begins with the line that holds
the place, and that line's place saved:

```
book: 1-pg11-images-3.bundle: 15 chapters, its body serif; read in the serif at 30 px
book: where it was left: chapter 3 at 1+256
book: chapter 3 at 1+234, 17 lines, 365 glyphs: opened 0 ms, paged 4 ms, drawn 1 ms, planes 6 ms, refresh 3598 ms, gray planes 12 ms, gray pass 217 ms
book: 2 faces held, 473 KB of the image; 704 KB mapped; 0 runs in another face for want of a number, 0 for want of room
book: its place is saved, chapter 3 at 1+234, in 0 ms
```

(In a build with the sanitizers: the refreshes are the simulated panel's,
and the rest is no measure of a device.) A place is a block of the
chapter and how many characters into it, as [`bn-pages`](pages.md) has
it, so a page shown here can be printed there. The first page of each
book is its cover, a picture standing by itself: one line, and the one
mark.

With `-DBN_BOOK_TOUR=ON` as well (`BN_BOOK_TOUR` on the desktop) the
viewer goes through the books by itself, for timing it with nobody at the
buttons: in each book six pages forward from its start and two back, and
a line when it is done. On an X4, with the image of the `noto` preset in
its partition and the first of those books on its card as `alice.bundle`:

```
book: alice.bundle: 15 chapters, its body serif; read in the serif at 30 px
book: chapter 2 at 0+0, 14 lines, 268 glyphs: opened 19 ms, paged 22 ms, drawn 11 ms, planes 67 ms, refresh 4704 ms, gray planes 65 ms, gray pass 210 ms
book: 3 faces held, 806 KB of the image; 1024 KB mapped; 0 runs in another face for want of a number, 0 for want of room
book: chapter 2 at 1+261, 15 lines, 251 glyphs: opened 0 ms, paged 16 ms, drawn 12 ms, planes 61 ms, refresh 1577 ms, gray planes 60 ms, gray pass 209 ms
book: chapter 2 at 5+56, 14 lines, 191 glyphs: opened 0 ms, paged 14 ms, drawn 11 ms, planes 58 ms, refresh 1573 ms, gray planes 57 ms, gray pass 201 ms
book: 4 faces held, 1139 KB of the image; 1472 KB mapped; 0 runs in another face for want of a number, 0 for want of room
book: chapter 2 at 10+0, 2 lines, 29 glyphs: opened 0 ms, paged 3 ms, drawn 9 ms, planes 40 ms, refresh 1574 ms, gray planes 39 ms, gray pass 209 ms
book: chapter 2 at 11+0, 4 lines, 45 glyphs: opened 0 ms, paged 5 ms, drawn 9 ms, planes 43 ms, refresh 1579 ms, gray planes 42 ms, gray pass 206 ms
book: chapter 2 at 14+0, 12 lines, 140 glyphs: opened 0 ms, paged 16 ms, drawn 12 ms, planes 51 ms, refresh 1577 ms, gray planes 50 ms, gray pass 208 ms
book: chapter 2 at 11+0, 4 lines, 45 glyphs: opened 0 ms, paged 9 ms, drawn 10 ms, planes 42 ms, refresh 1575 ms, gray planes 42 ms, gray pass 206 ms
book: chapter 2 at 7+0, 13 lines, 187 glyphs: opened 0 ms, paged 23 ms, drawn 11 ms, planes 59 ms, refresh 1573 ms, gray planes 58 ms, gray pass 200 ms
```

The pages are the ones the desktop shows for the same bundle. Over the
tour's 24 pages of three books of `corpus/`, opening a chapter, choosing a
page and placing its glyphs took 9 to 53 ms together; making the page's
rows and writing them to the panel 35 to 77 ms, and as long again for the
marks of its grays; and the rest of the 1.9 seconds from one page to the
next is the panel's own, a half refresh of 1.58 seconds and a gray pass of
0.2. A page up is set twice, up from its end to find where it begins and
then down from there, and takes the pager up to twice as long: 9 to 41 ms
above, against 1 to 24 below.

A dropped capital, on the same X4, in a book written for the purpose
whose paragraphs float their first letters at five times their text and
at three (its bundle `capitals.bundle`, beside the others on the card):

```
book: capitals.bundle: 1 chapter, its body serif; read in the serif at 30 px
book: a capital dropped beside 3 lines, 150 pixels across at 144 to the em: filled in 12924 us
book: chapter 1 at 0+0, 16 lines, 329 glyphs: opened 18 ms, paged 12 ms, drawn 17 ms, planes 75 ms, refresh 1577 ms, gray planes 73 ms, gray pass 205 ms
book: a capital dropped beside 2 lines, 62 pixels across at 87 to the em: filled in 3880 us
book: a capital dropped beside 2 lines, 100 pixels across at 87 to the em: filled in 5827 us
book: chapter 1 at 1+404, 18 lines, 372 glyphs: opened 0 ms, paged 24 ms, drawn 16 ms, planes 78 ms, refresh 1579 ms, gray planes 76 ms, gray pass 203 ms
```

Filling a capital beside three lines of text at 30 pixels took 12.9 ms,
and one beside two 3.7 to 5.8 ms; a page with one is drawn in 7 to 17 ms,
where its like without is 2 to 4. The pages are the ones the desktop
shows for the same bundle.

## Its limits

- **Memory**: the viewer is 17 KB on the device (17,416 bytes), most of
  it the three pages a bundle's file, its records and a chapter are read
  through, and 632 bytes the file of a book's place is read and saved
  through; and it takes about 89 KB more from the heap for the X4's
  panel: the list of glyphs and the bands, which are 42 KB of it, the
  setter's nodes and records, the pager's entries and records for 128
  lines, and for dropped capitals 16 KB of their pictures and 12 KB that
  the painter fills them in.
- **Flash**: 36.8 KB, as compiled for the device, and the 3.0 KB of the
  glyph panel, which the text viewer shares; what fills a dropped
  capital: the painter, the reader of an outline, and the flattener and
  the filler the drawings are made with ([Fonts](fonts.md), "Outlines,
  for letters larger than text"); and the 1.2 KB of the file of a book's
  place. A firmware built with it is 429 KB.
- **What a book can do to it**: be shown wrong, and nothing worse. A
  chapter that cannot be opened or set is said and passed over, as one
  not imported is; one that cannot be read again to be drawn is shown as
  far as it could be; a page of more glyphs than the list holds has the
  rest left out, which the page's line says.

## Checked

Its unit tests give it images and bundles written for them, on a
simulated panel: each line's glyphs where its block's margin, indent and
alignment and the line's top put them, by pens worked out in the test;
each run in the face its style asks for; a page that begins part of the
way down a block; pages on and back across chapters and over documents
with nothing to show; the chapters, the sizes, the kinds and the books
gone round; a page given up for what was asked meanwhile, and shown again
when that came to nothing; faces given up and held again; a card that
stops reading; and a tour. Of where a book was left: its place saved
half a second after its page is shown and not before, none for the pages
turned through on the way, before the panel sleeps and before another
book is opened, once, and not on a tour; the book opened there at the
next start, part of the way down a block too, by its source under other
text rules, from its start for a place of another EPUB or of a chapter
the bundle has not, and at the chapter after where the one it was left
in has nothing now; and a card that will not take the place.

`e2e.BookViewer` runs the desktop application on an image `bn-font` makes
of Courier Prime, over a bundle `bn-bundle` writes, and presses its
buttons. The pages the viewer says it showed are the pages `bn-pages`
gives for the same bundle in the same image, each beginning where the one
before ended there and with as many lines; and the ink in each picture
the simulated panel saves, added up, is the ink `bn-font info` gives for
every character `bn-pages` prints for that page, in the regular or the
bold as its block is, and of a hyphen for each line that ends with one,
and nothing else. A heading stands in the middle, a paragraph set to both
sides reaches the right margin on every line but its last, and one with
a margin and an indent begins where they put it. Back opens the book
again where it was left; the next run, with nothing pressed, opens it
there; and after Down twice and Power at once, the run woken from sleep
opens it at the page last shown before the sleep.
