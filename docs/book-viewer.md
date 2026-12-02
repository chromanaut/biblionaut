# A book on the panel

In place of the test pattern, the application can show a book (`reader/book_viewer.h`): the chapters imported into the bundles in the card's `/pages` ([The file a book is imported into](bundle.md)), a page at a time, set in the faces of the fonts image as the book's styles ask.
It is the first place every piece between a bundle and the panel works together in the application's loop: the reader of a chapter's segment, the pager, the setting of a block in an image's faces, the placing of a line's glyphs, the making of a book's pictures and the showing of them all in the panel's grays.
It is not the reader: it imports nothing, opens a book's EPUB only for a picture it has not made before, and of what a reader would keep from one run to the next it keeps only where each book was left and the pictures it has made.

A bundle is made on a computer, by `bn-bundle` ([A bundle made from a book](bundle.md#a-bundle-made-from-a-book)):

```
bn-bundle make book.epub card/pages/book.bundle
bn-bundle import book.epub card/pages/book.bundle all
cp book.epub card/pages/book.epub        # for its pictures
```

Or on a device, by the import check told to make its bundles there (`-DBN_IMPORT_CHECK_FOLDER=/pages`, [Importing books on a device](import-check.md)), from the books in the card's `/books`.
A bundle has no picture in it, and its pictures are read from the book's EPUB, beside the bundle or where the import check found it ([The pictures of a book's pages](page-pictures.md)).

On the desktop, with `BN_BOOK` naming an image `bn-font` made and `BN_STORAGE` the folder that stands for the card:

```
BN_STORAGE=card BN_BOOK=build/host/fonts/fonts.bnfn ./build/window/app/desktop/biblionaut-desktop --window
```

On a device, a firmware built for it shows the bundles on the card in the faces of the image in its `fonts` partition ([Fonts on a device](fonts.md#fonts-on-a-device) says how an image gets there):

```
tools/idf --device x4 -DBN_BOOK_VIEWER=ON build flash        # back to normal: -DBN_BOOK_VIEWER=OFF
```

| Button | What it does |
|---|---|
| Down | The next page, by a fast refresh (every fifteenth by a half refresh) |
| Up | The page before |
| Right | The chapter after, from its start |
| Left | The chapter before, from its start |
| Confirm | The next of the image's sizes, from where the page shown begins |
| Confirm, held | The sans in place of the serif, or the serif again, from the same place |
| Back | The next book, where it was left; after the last, the first |
| Back, held | The next way lines are justified: ragged, as the book says, justified, and round again, on the page shown |

Lines are ragged to begin with: a paragraph the book spreads to both sides stands at the left, as one it says nothing of does ([A book's blocks in an image's faces](face-setting.md)).
Held, Back has them as the book says, then justified, a paragraph the book sets at the left spread to both sides as well.
On the desktop, `BN_BOOK_JUSTIFY` set to `ragged`, `book` or `justified` chooses how they are to begin with.
Neither the way chosen nor the size nor the face is kept from one run to the next.

The page's text is as far in from each edge of the panel as the margin the viewer is given, the same on all four sides: the application gives it 8 pixels (`kBookMargin` in `reader/src/app.cpp`), which reads well on an X4, whose frame matches its paper.
On the desktop, `BN_BOOK_MARGIN` set to a number of pixels gives it that margin in place of 8, and one that is no number is refused.
A margin is held to a quarter of the panel's narrower side (`BookViewer::MostMargin()`), 120 pixels on an X4.

## What it does

- **The books** are the files of the folder, in the order of their names, 64 at the most; a name that begins with a dot is passed over, and so is one that ends in `.epub`, which is a book's, beside its bundle for its pictures.
  A file that is no bundle is shown as an empty page, and a line says why.
- **A chapter** is a document of the book's spine that was imported and has something in it.
  The others are passed over, in whichever direction is being gone: the page after a chapter's last is the first of the next chapter there is, and the page before its first is the last of the one before.
  At either end of the book the page shown stays, and a line says there is nothing further.
- **A page is the pager's** ([A chapter in pages, on a device](chapter-pager.md)): filled down from the line after the page shown; filled up to the line before it, which where it comes to a line that starts a page is that line's page; or, where the size or the face has changed, the page about the place the page shown began at.
  The page's text is the margin in from each edge of the panel (above): 464 by 784 on an X4, at 8 pixels.
  A page has 128 lines at the most.
- **A block is set as its record asks** ([A book's blocks in an image's faces](face-setting.md)): its size, the height of its lines, its margins and its first line's indent, the space above and below it, and each run in the face its style comes to, its spacing held to what a small page can give.
  A run's words are broken by the built-in table of its language, and not at all where no table is of it ([Where a word may be broken](hyphenation.md), "Which text a table is for"): the book's own language is read from its bundle as the book is opened, the reader's default language standing for it where the book names none, and which table each of a chapter's languages has is worked out as the chapter is.
- **A page is drawn from the chapter again.**
  The pager says which lines are on a page and not their text.
  So the blocks the lines are of are read again, the first by the chapter's index and the rest on from it, each asked of the setting in the order the pager asked; and each line's text is given to the placer ([Where a line's glyphs go](line-placer.md)) with the pen at the block's margin, its baseline where the line's top and the block's line height put it, and what a line set to both sides has over to spread.
  A line stands to the left, to the right or in the middle as its block says.
- **A row of a table set side by side** is drawn as the pager placed it: each line in its cell, the pen where its block's lines begin there (and as much further as its block's first line is indented), with as much room as they are wide, at its own top.
  A picture in such a row is drawn in its cell's columns, and one wider than they are is made as wide as they are and as much less high, at the top of its line, whose height is still the picture's across the page.
  A rule's line in such a row is drawn in its cell's columns.
  A marker is not drawn before an item of a list in such a row.
- **A capital that is dropped is drawn beside its lines**, as the setting says it comes to ([A book's blocks in an image's faces](face-setting.md#a-capital-that-is-dropped)): its characters are found in the block's text as the pager found them, its picture filled from its outline a strip of 16 rows a step ([Fonts](fonts.md), "Outlines, for letters larger than text"), and placed with the page's glyphs, its top level with the first line's capitals and standing on the last line beside it.
  The lines beside it begin as far on as it is wide, or, in a block read from right to left, end that far short of the right.
  A line of log text says what each came to and how long it took to fill.
  The pictures of a page's capitals take 16 KB at the most, one as large as a capital may be or several smaller; one there is no room left for is not drawn, and the page's line says so.
- **The marker before an item of a list** is placed with the item's first line, where that is on the page, as the setting says it comes to and where it stands ([A book's blocks in an image's faces](face-setting.md#a-lists-marker)): a space before where the line begins, on its baseline.
  It may reach into the margin as far as the panel's edge, and no further: the setting is told the margin, and the lines of an item whose marker would reach further are moved in by what it lacks.
  `bn-pages`, which sets a page with no panel round it, leaves such an item's lines where the book has them, so a page with one may end elsewhere there.
  A number, letters, or a shape the face has a character for are its glyphs; a circle or a square it has none for is drawn as a picture in the 16 KB the capitals' pictures are in, which a marker with no room left there is not drawn for, and the page's line says so.
- **A rule the book shows as a line** has its line drawn in the rule's empty line, as the setting says it comes to ([A book's blocks in an image's faces](face-setting.md#a-rules-line)).
  The line is a strip all ink (below); a rule with no room left for that is not drawn, and the page's line says so.
  A rule the book shows as space is its empty line, and so is every rule of a bundle made by an importer older than the fifth (`kImportVersion`), which did not read whether a rule is a line.
- **Text the book underlines or strikes through** has its line drawn under or through it, where the setting says the face of the text puts it ([A book's blocks in an image's faces](face-setting.md#lines-under-and-through-text)): the face's font's own line, as the fonts image says it, or one worked out from the face where the image says nothing of it.
  The placer tells where the text goes ([Where a line's glyphs go](line-placer.md)), and each stretch of a line that is underlined, or struck through, has one line of that kind: from its first glyph to the end of its last, its kerning, its spaces and what they are spread by among it, and no space after its last glyph, so a line of text ends at its last word.
  Text of two faces in one stretch has one line, as high and as thick as the face of the stretch's first text gives it, raised or lowered as that text is.
  As a book's sheets ask: Project Gutenberg's newer books underline every link, their tables of contents and their web addresses among them, as a browser shows them.
- **The lines of rules and of text are a strip all ink**, made in the same 16 KB as the capitals' pictures and the markers': one picture of the page's thickest line, 255 pixels wide, made again only for a thicker one, of which every line drawn is a part, placed along it as many times as it takes.
  A line with no room left for it is not drawn, and the page's line says so.
- **A picture standing by itself is drawn in its line**, which the pager made as high as the picture, or as the page's width or height makes it: as wide as that makes it, kept within the line's width, and across as the block's lines stand, spread to both sides being where they start from.
  Once its glyphs are placed, the page's pictures that the picture cache does not have are made from the book's EPUB, a step at a time, and the page is shown with them, their rows going into its bands as they are made ([The pictures of a book's pages](page-pictures.md)).
  A press while they are being made is done as one while the page is on its way is ([How it works a turn at a time](#how-it-works-a-turn-at-a-time)).
  A line of log text says what became of each picture, and one after them how many the page had and how long they took to be ready.
  A page has eight pictures at the most; one whose size the chapter does not know is not drawn, and a line after the page's counts it as not placed.
- **It reads the image a face at a time**, as a device has to ([Reading the image](fonts.md#reading-the-image)).
  The setting holds each face a page asks for and gives none up; when a page is begun with more than eight held, all are given up, and the page holds its own again.
  A line says what is held whenever that has changed.

What it does not draw yet: a picture among the words of a line, whose place is left empty but for the mark a face has for a character it lacks; a drawing (SVG) or a GIF, whose place is left empty; a line under or through a dropped capital, which is drawn as its picture alone; and small capitals, which are drawn as the text is written.

## Where a book was left

Where each book was left is saved on the card, in the folder's `.places`, a file for each book of the bundle's name ([Where a book was left](place-file.md)); the folder's name begins with a dot, so it is no book.
A page's place is where it begins, and it is saved:

- **once the page has been shown, grays and all, and half a second has gone by** with nothing else asked for.
  Pages turned one after another are not each saved, and the page stopped at is; the power going loses at most the page shown in the last half second;
- **before the panel is put to sleep**, and **before another book is opened**, if the page shown has not been saved by then;
- and only if it is not the place saved already.

A book is opened where it was left, if the place saved is of the same EPUB as its bundle and of a chapter the bundle has; otherwise from its start, and a line says why.
A bundle made again under other text rules has the place found again in it by where it began in the source.
A run begins in the first size and the serif, whatever a book was left in, and then a page begins with the line that holds the place: so a book left in another size has its place saved again as that line's.
On a tour no place is read or saved, so that a tour is the same every time.

## How it works a turn at a time

Nothing in it waits.
A turn of the loop works for about 20 ms: a bundle and a chapter are opened a step at a turn's worth, the pager stepped, a block read an item at a step and its text given to the placer 512 bytes at a step, and the panel given a band of the page at a step.

**The page after is set ahead.**
While nothing else is asked, and the panel is refreshing or has the page shown, the pager sets the page after the one shown, in turns of 5 ms.
Down then has only to draw it, and the setting, which in a long paragraph is the longest part of a page, is done while the page shown is read.
A press waits behind a turn of it for 5 ms at the most and a step of the pager.
The page is set as it would be after the press: one begun with more than eight faces held gives them up first, which waits until the panel has let go of the page shown, whose glyphs are in them.
The pager gives a page's lines in records of its own, and they are copied for the page to be drawn from, so that the page after can be set while it is shown.
Anything else asked leaves what was set ahead, and so does anything that changes how pages are set; the first page of the chapter after is not set ahead.

**A press while a page is on its way** is done at once:

- the same way as the press that asked for the page (Down after Down): the page is set, if it is not yet, since that is where the next begins, and gone past, neither drawn nor shown;
- the other way (Up after Down, Left after Right): the page is given up and the page shown stays, with nothing done to the panel, and a line says so;
- anything else (a chapter, a size, a face, a book): done from the page on its way if that is set, and from the page shown if it is not.

A refresh that has begun is let finish, and the page gives up its grays.
While a book's first page is on its way there is no page of the book to come back to: Back is done at once, and anything else once that page is drawn, from it.
If what was asked comes to nothing (the page after a book's last), a page given up or gone past for it is made and shown again.

The page is kept as the text viewer keeps one, and shown the same way (`reader/glyph_panel.h`): a list of its glyphs, 12 bytes each and 3,072 at the most, from which the bands of the panel are made, 16 rows at a time as the panel asks for them: once for its refresh in black and white, and on a panel of four levels once more for its gray pass ([Trying faces on the panel](text-viewer.md) says more).
The faces a page's glyphs are of stay held until the page is shown.
A page of the chapter on the panel is shown by a fast refresh, but every fifteenth by a half refresh; the first page of another chapter or of another book by a half refresh; and the first page of all by a full one.
After the gray pass, or, on a panel that swaps its planes as the X4's does, after every switch-off of the drive voltages, the panel asks for the page once more and writes it into the old-image plane in black and white before the next page is begun, so that the next fast refresh leaves nothing of this one.

A page with a picture is given in bands of the page's rows, from its top, so that each picture's rows are read from the cache once a pass, in order: on a panel turned a quarter, as the X4's is, a band of 16 of the page's rows is 16 of the panel's columns, its height, which the X4's panel writes as a window two bytes wide, at about 0.16 ms more than its bytes as part of whole rows ([Windows of a plane](panel-and-buttons.md#windows-of-a-plane)); a page with none is given in bands of the panel's rows.
A page's pictures are read once more if the panel asks for the page again.

For each page shown, a line says where it is and where the time went (the refresh that showed it in black and white, the old-image plane written again, if it was, and, for a page set ahead, how long setting it took before it was asked for, after what was left of paging it once it was); for a page a button asked for, how long after the press its refresh began and the page was on the panel in black and white, as the viewer saw it, which can be a turn of the loop after the panel was done; for a book, what it is; for a picture, what became of it; and for a place saved, how long saving took.
The trace has the same two times of a press as the spans `press_to_refresh` and `press_to_shown`.
From the desktop, with two books of `corpus/` on a card with no place saved and no picture kept, each EPUB beside its bundle, and the image of the `noto` preset: the first book's first page and the next, the first page of the chapter after and the one after that, that page again in the next size, and the second book:

```
book: 1-pg11-images-3.bundle: 15 chapters, its body serif; read in the serif at 30 px
book: its EPUB, for its pictures: /pages/1-pg11-images-3.epub
book: picture 1 of 1, 432x596: made from a JPEG, 4:2:0, read at 800x1104 in 190 ms: reading 113 ms, scaling 26 ms, dithering 40 ms, keeping 7 ms
book: 1 picture on the page, ready in 191 ms
book: chapter 1 at 0+0, 1 line, 0 glyphs: opened 0 ms, paged 0 ms, drawn 0 ms, planes 22 ms, full refresh 3586 ms, gray planes 14 ms, gray pass 222 ms, old plane 13 ms
book: 1 face held, 227 KB of the image; 384 KB mapped; 0 runs in another face for want of a number, 0 for want of room
book: its place is saved, chapter 1 at 0+0, in 20 ms
book: chapter 2 at 0+0, 13 lines, 227 glyphs: opened 0 ms, paged 1 ms, drawn 0 ms, planes 4 ms, half refresh 1589 ms, gray planes 5 ms, gray pass 216 ms, old plane 4 ms
book: from the press, 24 ms to the refresh and 1608 ms to the page
book: 3 faces held, 806 KB of the image; 1024 KB mapped; 0 runs in another face for want of a number, 0 for want of room
book: its place is saved, chapter 2 at 0+0, in 22 ms
book: chapter 3 at 0+0, 11 lines, 241 glyphs: opened 0 ms, paged 6 ms, drawn 3 ms, planes 26 ms, half refresh 1596 ms, gray planes 6 ms, gray pass 216 ms, old plane 4 ms
book: from the press, 65 ms to the refresh and 1637 ms to the page
book: 5 faces held, 1384 KB of the image; 1792 KB mapped; 0 runs in another face for want of a number, 0 for want of room
book: its place is saved, chapter 3 at 0+0, in 29 ms
book: chapter 3 at 1+266, 17 lines, 360 glyphs: opened 0 ms, paged 0 ms (set ahead in 16 ms), drawn 1 ms, planes 6 ms, fast refresh 428 ms, gray planes 7 ms, gray pass 211 ms, old plane 6 ms
book: from the press, 16 ms to the refresh and 439 ms to the page
book: its place is saved, chapter 3 at 1+266, in 1 ms
book: read in the serif at 34 px
book: chapter 3 at 1+256, 15 lines, 285 glyphs: opened 0 ms, paged 5 ms, drawn 0 ms, planes 5 ms, fast refresh 428 ms, gray planes 7 ms, gray pass 224 ms, old plane 6 ms
book: from the press, 26 ms to the refresh and 449 ms to the page
book: 2 faces held, 579 KB of the image; 768 KB mapped; 0 runs in another face for want of a number, 0 for want of room
book: its place is saved, chapter 3 at 1+256, in 17 ms
book: 2-jane-austen_pride-and-prejudice.bundle: 65 chapters, its body serif; read in the serif at 34 px
book: its EPUB, for its pictures: /pages/2-jane-austen_pride-and-prejudice.epub
book: picture 4 of 5, 430x135: made from a PNG, gray+alpha, read at 1400x440 in 98 ms: reading 37 ms, scaling 14 ms, dithering 6 ms, keeping 38 ms
book: 1 picture on the page, ready in 99 ms
book: chapter 1 at 0+0, 1 line, 0 glyphs: opened 0 ms, paged 0 ms, drawn 0 ms, planes 14 ms, half refresh 1582 ms, gray planes 9 ms, gray pass 224 ms, old plane 6 ms
book: from the press, 127 ms to the refresh and 1702 ms to the page
book: 1 face held, 279 KB of the image; 384 KB mapped; 0 runs in another face for want of a number, 0 for want of room
book: its place is saved, chapter 1 at 0+0, in 1 ms
```

The fourth page was set ahead while the third was shown, which is why the faces said after the third already count the one the fourth is set in.
The fourth's refresh began 16 ms after its press, and the fifth's, set after its press in the next size, 26 ms after.

And the next run, with nothing pressed: the first book where it was left, in the first size, where the page begins with the line that holds the place, and that line's place saved:

```
book: 1-pg11-images-3.bundle: 15 chapters, its body serif; read in the serif at 30 px
book: where it was left: chapter 3 at 1+256
book: chapter 3 at 1+234, 17 lines, 365 glyphs: opened 0 ms, paged 7 ms, drawn 1 ms, planes 10 ms, full refresh 3593 ms, gray planes 10 ms, gray pass 224 ms, old plane 9 ms
book: 2 faces held, 473 KB of the image; 704 KB mapped; 0 runs in another face for want of a number, 0 for want of room
book: its place is saved, chapter 3 at 1+234, in 17 ms
```

(In a build with the sanitizers: the refreshes are the simulated panel's, and the rest is no measure of a device.)
A place is a block of the chapter and how many characters into it, as [`bn-pages`](pages.md) has it, so a page shown here can be printed there.
The first page of each book is a picture standing by itself: Alice's cover, a JPEG of 800 by 1104 made as wide as the page, and Pride and Prejudice's title, a PNG of 1400 by 440 made a third of that.
Each is made from its EPUB the first time and shown from the cache after, as going back to the first book's cover in a third run has it:

```
book: picture 1 of 1, 432x596: from the cache
book: 1 picture on the page, ready in 0 ms
book: chapter 1 at 0+0, 1 line, 0 glyphs: opened 0 ms, paged 0 ms, drawn 0 ms, planes 23 ms, half refresh 1591 ms, gray planes 22 ms, gray pass 225 ms, old plane 20 ms
book: from the press, 39 ms to the refresh and 1622 ms to the page
```

A page with a picture takes longer over its planes, its bands being windows and its picture's rows read from the cache as they are written.

With `-DBN_BOOK_TOUR=ON` as well (`BN_BOOK_TOUR` on the desktop) the viewer goes through the books by itself, for timing it with nobody at the buttons: in each book six pages forward from its start and two back, and a line when it is done.
On an X4, with the image of the `noto` preset in its partition, the first of those books on its card as `alice.bundle` with its EPUB beside it, and its cover kept in the cache, as far as the first page shown by a fast refresh (the rest of its pages are said in the same lines):

```
book: alice.bundle: 15 chapters, its body serif; read in the serif at 30 px
book: picture 1 of 1, 432x596: from the cache
book: 1 picture on the page, ready in 7 ms
book: chapter 1 at 0+0, 1 line, 0 glyphs: opened 19 ms, paged 1 ms, drawn 0 ms, planes 242 ms, full refresh 3575 ms, gray planes 254 ms, gray pass 200 ms, old plane 215 ms
book: 1 face held, 227 KB of the image; 384 KB mapped; 0 runs in another face for want of a number, 0 for want of room
book: chapter 2 at 0+0, 13 lines, 227 glyphs: opened 8 ms, paged 21 ms, drawn 11 ms, planes 68 ms, half refresh 1569 ms, gray planes 77 ms, gray pass 200 ms, old plane 52 ms
book: 3 faces held, 806 KB of the image; 1024 KB mapped; 0 runs in another face for want of a number, 0 for want of room
book: chapter 2 at 1+214, 16 lines, 276 glyphs: opened 0 ms, paged 17 ms, drawn 12 ms, planes 54 ms, fast refresh 498 ms, gray planes 78 ms, gray pass 200 ms, old plane 53 ms
...
```

The pages are the ones the desktop shows for the same bundle, and so are the refreshes.
Over the tour's 16 pages of the two books of `corpus/` on that card, opening a chapter, choosing a page and placing its glyphs took 10 to 54 ms together; the panel took 39 to 102 ms to write a page of text into its planes, 64 to 114 ms for the marks of its grays, and 38 to 82 ms for the old-image plane after them.
A page with a picture takes longer, its rows read from the cache each time: Alice's cover, a picture across the page, 242 ms, and as long again for each of the other two.
The rest is the panel's own: a page of the chapter shown before by a fast refresh of 498 ms (longer than the panel's 417 ms by the drive voltages' coming on again, since they are switched off after each page), the first page of a chapter by a half refresh of 1.57 seconds, and a gray pass of 0.2.
A page up is set twice, up from its end to find where it begins and then down from there, and takes the pager up to twice as long: 6 to 41 ms above, against 1 to 24 below.

With somebody at the buttons, on the same X4: a page turned in a chapter with the panel at rest (36 presses) had its refresh begun 54 to 172 ms after the press, most of them 83 to 134, and was on the panel in black and white 561 to 671 ms after it.
A press that came while a page was still on its way waited for that page's refresh and its old-image plane, and its refresh began 0.24 to 0.59 seconds after it (1.7 behind a half refresh).
The first page of another chapter or book, by a half refresh, was on the panel 1.7 to 2.8 seconds after the press.

A dropped capital, on the same X4, in a book written for the purpose whose paragraphs float their first letters at five times their text and at three (its bundle `capitals.bundle`, beside the others on the card):

```
book: capitals.bundle: 1 chapter, its body serif; read in the serif at 30 px
book: a capital dropped beside 3 lines, 150 pixels across at 144 to the em: filled in 13001 us
book: chapter 1 at 0+0, 16 lines, 329 glyphs: opened 18 ms, paged 12 ms, drawn 17 ms, planes 76 ms, half refresh 1571 ms, gray planes 74 ms, gray pass 204 ms, old plane 61 ms
book: a capital dropped beside 2 lines, 62 pixels across at 87 to the em: filled in 3906 us
book: a capital dropped beside 2 lines, 100 pixels across at 87 to the em: filled in 5870 us
book: chapter 1 at 1+404, 18 lines, 372 glyphs: opened 0 ms, paged 23 ms, drawn 16 ms, planes 63 ms, fast refresh 503 ms, gray planes 76 ms, gray pass 202 ms, old plane 63 ms
```

Filling a capital beside three lines of text at 30 pixels took 13.0 ms, and one beside two 3.9 to 5.9 ms; a page with one is drawn in 7 to 17 ms, where its like without is 1 to 4.
The pages are the ones the desktop shows for the same bundle.

## Its limits

- **Memory**: the viewer is about 17 KB on the device, most of it the three pages a bundle's file, its records and a chapter are read through, and about 0.6 KB the file of a book's place is read and saved through; and it takes about 90 KB more from the heap for the X4's panel: the list of glyphs and a band, which are about 40 KB of it, the setter's nodes and records, the pager's entries, records for 128 lines twice (the pager's, and the page drawn's), for dropped capitals 16 KB of their pictures and 12 KB that the painter fills them in, and under 2 KB for a page's pictures and a row of one; and about 0.5 KB besides for the hyphenator of each built-in table.
  A page's pictures take about 4.5 KB more the first time one is shown, and about 106 KB more the first time one is made, which are kept ([The pictures of a book's pages](page-pictures.md)).
- **Flash**: about 50 KB, as compiled for the device, and the 4 KB or so of the glyph panel, which the text viewer shares; what fills a dropped capital: the painter, the reader of an outline, and the flattener and the filler the drawings are made with ([Fonts](fonts.md), "Outlines, for letters larger than text"); about 1 KB for the file of a book's place; and about 9 KB for a page's pictures, with the picture maker and the readers, the scaler and the ditherer it puts together, and the reader of the ZIP file's entries.
  A firmware built with it and its tour is a little over half a megabyte.
- **What a book can do to it**: be shown wrong, and nothing worse.
  A chapter that cannot be opened or set is said and passed over, as one not imported is; one that cannot be read again to be drawn is shown as far as it could be; a page of more glyphs than the list holds has the rest left out, which the page's line says.

## Checked

Its unit tests give it images and bundles written for them, on a simulated panel: each line's glyphs where its block's margin, indent and alignment and the line's top put them, by pens worked out in the test; pages set at a margin of 24, of 8 and of none, and a margin held to a quarter of the panel's narrower side; an item whose marker would pass the panel's edge moved in, its marker beginning at the edge, at either margin; each run in the face its style asks for; a page that begins part of the way down a block; pages on and back across chapters and over documents with nothing to show; the chapters, the sizes, the kinds and the books gone round; a page of the chapter shown by a fast refresh, and the first of another chapter or book by a half one; the times from a press, and none on a tour; a page given up for what was asked meanwhile, and shown again when that came to nothing; faces given up and held again; a card that stops reading; and a tour.
Of pages set ahead: each page of a book whose lines end inside long words, set ahead, the same, line for line and glyph for glyph, as when it is set after its press; and setting one far down a long block in turns of no more than 5 ms and a step.
Of presses while a page is on its way: a page gone past for Down while it was being looked for, its picture never made; one given up for Up while it was being drawn, and while its rows were being written, the page shown staying with no refresh; the chapter after a page on its way gone to from it; and Back while a book's first page is on its way going to the next book at once, where Down waits for that page.
Of where a book was left: its place saved half a second after its page is shown and not before, none for the pages turned through on the way, before the panel sleeps and before another book is opened, once, and not on a tour; the book opened there at the next start, part of the way down a block too, by its source under other text rules, from its start for a place of another EPUB or of a chapter the bundle has not, and at the chapter after where the one it was left in has nothing now; and a card that will not take the place.
Of pictures, from books whose pictures are PNG files in an EPUB beside their bundles: a picture standing by itself shown pixel for pixel in its line, in the middle, at the right and at the left as its block stands, with nothing beside it; one wider than the page made as wide as the page; one made once and shown from the cache after; one whose EPUB cannot be found not shown, and the text after it where it would be; a page given up for a press while its pictures are being made, and the picture made when the page comes again; what each line says; and an EPUB beside a bundle not taken for a book.

`e2e.BookViewer` runs the desktop application on an image `bn-font` makes of Courier Prime, over a bundle `bn-bundle` writes, and presses its buttons.
The pages the viewer says it showed are the pages `bn-pages` gives for the same bundle in the same image, each beginning where the one before ended there and with as many lines; and the ink in each picture the simulated panel saves, added up, is the ink `bn-font info` gives for every character `bn-pages` prints for that page, in the regular or the bold as its block is, and of a hyphen for each line that ends with one, and nothing else.
A heading stands in the middle, a paragraph set to both sides reaches the right margin on every line but its last, and one with a margin and an indent begins where they put it.
Back opens the book again where it was left; the next run, with nothing pressed, opens it there; and after Down twice and Power at once, the run woken from sleep opens it at the page last shown before the sleep.
A book of one picture, a PNG of the panel's four grays standing in the middle of its page, which the test writes, as it does the EPUB, is made and imported by `bn-bundle` and its EPUB put beside the bundle: the picture is shown at the page's top margin, which `BN_BOOK_MARGIN` makes 20 pixels, and in the middle across, each pixel the level it was and nothing else on the page, and the viewer says it made it; and the next run shows it the same from the cache, and says so.
A `BN_BOOK_MARGIN` that is no number is refused.
