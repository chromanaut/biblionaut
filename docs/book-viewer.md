# A book on the panel

In place of the test pattern, the application can show a book (`reader/book_viewer.h`): the chapters imported into the bundles in the card's `/pages` ([The file a book is imported into](bundle.md)), a page at a time, set in the faces of the fonts image as the book's styles ask.
It is the first place every piece between a bundle and the panel works together in the application's loop: the reader of a chapter's segment, the pager, the setting of a block in an image's faces, the placing of a line's glyphs, the making of a book's pictures and the showing of them all in the panel's grays.
It is not the reader: it imports a book only as it is read, a chapter when it is come to, and of what a reader would keep from one run to the next it keeps only where each book was left and the pictures it has made.

A book's EPUB put in the card's `/pages` is enough: the viewer makes its bundle when it is first opened, and imports each chapter when it is come to ([Books that have no bundle it can use](#books-that-have-no-bundle-it-can-use)).

```
cp book.epub card/pages/book.epub
```

A bundle can also be made on a computer, by `bn-bundle` ([A bundle made from a book](bundle.md#a-bundle-made-from-a-book)), with every chapter imported:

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

It is gone through by actions (`reader/actions.h`), which each device gives its buttons to; on an X4 or an X3:

| Button | Action | On a page | In the menu |
|---|---|---|---|
| Down | next | The next page, by a fast refresh (every fifteenth by a half refresh) | The mark to the item below; from the last, the first |
| Up | previous | The page before | The mark to the item above; from the first, the last |
| Right | next chapter | The chapter after, from its start | As Confirm |
| Left | previous chapter | The chapter before, from its start | As Back |
| Confirm | select | The menu | The item marked: a list opened, or an option chosen |
| Back | back | Nothing yet | Up a list; from the top, the menu closed |

A button does what it does as it is pressed: held, or let go, it does nothing more.
The T5's two buttons act as Right and Left.

## The menu

The menu is a page of its own, drawn in the size and the face chosen ([Drawing a menu](menus.md#drawing-a-menu)), and shown by a fast refresh: its list's title in bold with a line under it, and below them a line for each item, a square before the one marked and the option in force in bold.
A list longer than the page has room for is shown a page of its items at a time, the one that holds the mark.
Its lists (`reader/menu.h` has the menu, which any screen can have lists of its own in, one inside another, six deep):

- **Font**: Size, the sizes the image has; and Typeface, the serif or the sans.
- **Alignment**: left, as in the book, or justified.
- **Books**: the books on the card, the one open among them.

An option chosen is taken at once, and the menu goes up a list, shown again in what was chosen; a typeface the image has no face of is marked "(not available)" in its list, and choosing it leaves the list as it was.
A book chosen is opened where it was left, and the menu closed.
Once it is closed, by Back from the top, the page shown before it is shown again by a fast refresh: the same page, or, where something chosen changes how pages are set, the page about the place it began at.
The menu opened while a page is on its way waits for that page, and opens from it once it is on the panel.

Lines are set at the left to begin with: a paragraph the book spreads to both sides stands at the left, as one it says nothing of does ([A book's blocks in an image's faces](face-setting.md)).
As in the book, a paragraph the book spreads to both sides is spread; justified, one it sets at the left is spread to both sides as well.
On the desktop, `BN_BOOK_JUSTIFY` set to `ragged`, `book` or `justified` chooses how they are to begin with.
Neither the way chosen nor the size nor the face is kept from one run to the next.

The page's text is as far in from each edge of the panel as the margin the viewer is given, the same on all four sides: the application gives it 8 pixels (`kBookMargin` in `reader/src/app.cpp`), which reads well on an X4, whose frame matches its paper.
On the desktop, `BN_BOOK_MARGIN` set to a number of pixels gives it that margin in place of 8, and one that is no number is refused.
A margin is held to a quarter of the panel's narrower side (`BookViewer::MostMargin()`), 120 pixels on an X4.

## What it does

- **The books** are the bundles in the folder, and the EPUBs there with no bundle beside them, in the order of their names, listed and opened by the shelf ([The book viewer's books](book-shelf.md)).
  A book with no bundle it can use has one made as it is opened (below).
  A file that is no bundle, with no EPUB of its name to make one from, is a note that it cannot be opened, "This file is not a book the device can read".
  So is a book whose bundle cannot be read from the card, or whose chapters have nothing to show, each saying so in a sentence; and a page that cannot be set again is a note, "This page cannot be shown".
  On each, the buttons that go about a book do nothing, and closing the menu tries again; a line of the log says why in the code's terms.
  A folder with no books is a note, "No books", that says to copy EPUB files to the `pages` folder of the card; closing the menu on it looks in the folder again.
  Where the viewer cannot start, the fonts image no good or no memory for it, nothing can be drawn, and only the log says why.
- **A page is found and set** ([Finding a book's page](page-finder.md)): of a chapter, a document of the book's spine that was imported and has something in it, the others being passed over but for a note and a chapter not imported yet (below); filled down from the line after the page shown; going back, the page shown before it, as it was (below), or, where none was, filled up to the line before it; or, where the size or the face has changed, the page about the place the page shown began at; and set as each block's record asks ([A book's blocks in an image's faces](face-setting.md)), a run's words broken by the built-in table of its language.
  At either end of the book the page shown stays, and a line says there is nothing further.
- **Up shows the page shown before, as it was shown.**
  The viewer keeps the last 32 pages of the book open that it has shown, each once: where each began and ended, and whether it was filled down from its first line or up from its last.
  The page before the one shown is the one of them that ended where it begins, set again the same way, which sets the same lines; from a chapter's start, the page that ended the chapter just before, where that chapter was imported whole, so that the note after a chapter cut short is come to as always.
  Filled up anew, it could hold a line or two more at its top, where the page shown there going down ended early to keep lines together ([Choosing the lines of a page](page-chooser.md)).
  Another book, or another size, typeface or justification, empties the history, and nothing of it is kept across a sleep: the page before is then filled up, as one never shown is.
  The page's text is the margin in from each edge of the panel (above): 464 by 784 on an X4, at 8 pixels.
- **A note says where the import could not take all of a chapter**, and why, as the chapter's record in the bundle gives it ([Importing a chapter](chapter-import.md)): a page of the viewer's own words, drawn as the menu is ([Drawing a menu](menus.md#drawing-a-menu)), its title naming the chapter by its place in the book's spine.
  A chapter refused, of which nothing could be imported, is its note and nothing else ("Chapter 2 of 3 cannot be shown"); a chapter cut short has its note as the page after its last ("Chapter 1 of 2 is incomplete").
  The note says which of four things it was: more memory needed than the device has, the chapter's file in the book not written as it should be or damaged, or the book without the file.
  Paging comes to a note and goes past it as to any page: the page after it is the first of the chapter after, the page before the note of a chapter refused is the last of the chapter before, and the page before the note after a chapter cut short is that chapter's last.
  The menu closed on a note, or a size chosen there, shows the note again.
- **A chapter not imported yet is imported when it is come to** ([Importing a book](book-importer.md)), the chapter of the place a book was left at first, and its page then looked for again.
  It is imported from the book's EPUB, found by the bundle's name as the pictures find it ([The pictures of a book's pages](page-pictures.md)): the first file of those names that is as long as the bundle says, and whose ZIP directory has the checksum the bundle says.
  The bundle is closed while the importer adds the chapter to it, and opened again after.
  A note tells the reader that the chapter is being prepared ("Preparing chapter 2 of 3") until its page appears.
  On a device with PSRAM, the importer's memory fits beside the viewer's, and the viewer shows the note only once the import has taken a second.
  On a device without PSRAM, the viewer shows the note at once with a fast refresh, as for a page turn, and then frees its memory to import the chapter (below).
  The viewer then shows the chapter's page with a half refresh, which clears what the fast refresh left.
  A chapter that cannot be imported, its EPUB not on the card, the memory not free, or the import failing, is a note that says so and why ("Chapter 2 of 3 cannot be opened"), and, where its EPUB is not on the card, to copy it back, paged to and past as the others are; nothing is recorded of it, and it is tried again when it is next come to.
  While a chapter is imported, a press the other way gives the import up, as it gives up a page on its way, and so does the panel being put to sleep; anything else waits for its page.
- **A book with no bundle it can use has one made as it is opened** ([Books that have no bundle it can use](#books-that-have-no-bundle-it-can-use)), and is then opened as any other: at the place it was left, if one was saved of the same EPUB, and from its start otherwise.
- **A page is drawn from the chapter again** ([Drawing a book's page](page-drawer.md)): the pager says which lines are on a page and not their text, so the blocks the lines are of are read again, and each line's glyphs placed where the block and the line's top put them, with a capital dropped beside its lines, the marker before an item of a list, a rule's line, the lines under and through text, and a picture standing by itself, each as the setting says it comes to.
  A capital, a marker or a line there is no room left for is not drawn, and a line after the page's says so.
- **A page's pictures are made before it is shown.**
  Once its glyphs are placed, the page's pictures that the picture cache does not have are made from the book's EPUB, a step at a time, and the page is shown with them, their rows going into its bands as they are made ([The pictures of a book's pages](page-pictures.md)).
  A press while they are being made is done as one while the page is on its way is ([How it works a turn at a time](#how-it-works-a-turn-at-a-time)).
  A line of log text says what became of each picture, and one after them how many the page had and how long they took to be ready.
  A page has eight pictures at the most; one whose size the chapter does not know is not drawn, and a line after the page's counts it as not placed.
- **It reads the image a face at a time**, as a device has to ([Reading the image](fonts.md#reading-the-image)).
  When a page is begun with more than eight held, all are given up ([Finding a book's page](page-finder.md)), and the page holds its own again.
  A line says what is held whenever that has changed.

What it does not draw yet is said in [Drawing a book's page](page-drawer.md).

## Where a book was left

Where each book was left is kept by the shelf, in a file on the card for each book ([The book viewer's books](book-shelf.md)), which saves no place that is the place saved already.
A page's place is where it begins, and it is saved:

- **once the page has been shown, grays and all, and half a second has gone by** with nothing else asked for.
  Pages turned one after another are not each saved, and the page stopped at is; the power going loses at most the page shown in the last half second;
- **before the panel is put to sleep**, and **before another book is opened**, if the page shown has not been saved by then.

A note is no place in the book, and none is saved on it: the place saved stays that of the page shown before it.

A book is opened where it was left, if the place saved is one of the book's ([The book viewer's books](book-shelf.md)), the place found again in its chapter ([Finding a book's page](page-finder.md)); otherwise from its start, and a line says why.
A run begins in the first size and the serif, whatever a book was left in, and then a page begins with the line that holds the place: so a book left in another size has its place saved again as that line's.
On a tour no place is read or saved, so that a tour is the same every time.

## Books that have no bundle it can use

A book has a bundle made for it by the book importer as it is opened ([Importing a book](book-importer.md)), with none of its chapters imported, where the bundle it has cannot be used (`BookShelf::ToBeMade()`):

- **an EPUB in `/pages` with no bundle beside it**: its bundle is made beside it, its name with `.bundle` for `.epub`;
- **a bundle of another version of the format, or damaged**: it is made again from the first EPUB of its name that is found, beside it or where the import check would have found it, as a chapter's EPUB is found (above);
- **a bundle that is not of the EPUB beside it**: the EPUB is not as long as the bundle says, or its ZIP directory has another checksum, and the bundle is made again from it.
  The shelf looks at the EPUB beside a bundle each time the book is chosen ([The book viewer's books](book-shelf.md)).

The book is then opened as any other: where it was left, if a place was saved of the same EPUB, and its chapters imported as they are come to.
A place is of the same EPUB if the EPUB is as long and its directory has the same checksum, whenever it was written ([Where a book was left](place-file.md)): so a book whose bundle was made on a computer, made again on the device from the same EPUB, is opened at its place, though the card gives the EPUB another time than the computer did.
The bundle says the book viewer made it, and that the EPUB was last written when the card says.

The memory, the note once it has taken a second ("Preparing" and the book's title, or "Preparing the book" before its package has been read whole) and sleep are as for a chapter (above); anything else asked waits, as it does while any book's first page is on its way, since there is no page of the book to go back to.
A bundle begun and not finished, given up for sleep or failing part of the way, is taken away, so as not to be taken for one.
A book whose bundle cannot be made is a note, with no page of the book, "This book cannot be opened", saying why: for want of the memory, for the import failing, or, for a bundle that cannot be used whose EPUB is not on the card, which is left as it was, that the EPUB is needed and is to be copied back to the card.
The notes call importing "preparing": a reader is not to be asked to know what importing a book is.
The buttons that go about a book do nothing on it, and closing the menu on it tries again.
A file that is no bundle at all, with no EPUB of its name, is no book, and is a note that says so (above).

## How it works a turn at a time

Nothing in it waits.
A turn of the loop works for about 20 ms: a bundle and a chapter are opened a step at a turn's worth, the pager stepped, a block read an item at a step and its text given to the placer 512 bytes at a step, and the panel given a band of the page at a step.

**The page after is set, drawn and written ahead.**
While nothing else is asked, and the panel is refreshing or has the page shown, the finder sets the page after the one shown, in turns of 5 ms ([Finding a book's page](page-finder.md#the-page-after-laid-out-ahead)).
Once it is set, and the panel has let go of the page shown, it is drawn in the same turns, into the list of glyphs the page shown is done with ([Drawing a book's page](page-drawer.md)), and its pictures made; and once the panel is at rest, if the next page turned would be shown by a fast refresh, it is written into the panel's new-image plane ahead of its showing ([Trying faces on the panel](text-viewer.md)).
Down then has only to start the refresh, or to go on from as far as the page after had got: setting it, which in a long paragraph is the longest part of a page, drawing it, making its pictures and writing its planes are done while the page shown is read.
A press waits behind a turn of it for 5 ms at the most and a step of the pager, of the drawer or of the picture maker, or a band of the panel.
A page set ahead that would give up the faces held waits until the panel has let go of the page shown, whose glyphs are in them.
The fifteenth page turned, shown by a half refresh that writes both planes whatever they held, is drawn ahead but not written ahead.
Anything else asked leaves what was set or drawn ahead, and so does anything that changes how pages are set: the list is drawn again for what was asked, and the panel, if it is still writing the page after, writes no more of it and writes the page asked for as any other.
The first page of the chapter after is not set ahead, nor any page after a note.
A tour asks for its next page once nothing more is to be done ahead, as somebody reading would turn it.
`DrawAhead(false)` keeps the list for the page shown, for the tests that look at it.

**Every press counts.**
The viewer takes presses in the order they arrive, and keeps up to 16 presses waiting while it cannot take them yet.
It drops a press that arrives while 16 wait, and logs `book: a press is dropped: 16 presses already wait`.
While a page is on its way, the viewer takes a press as soon as it can:

- A press the same way as the one that asked for the page (Down after Down) waits until the pager has set the page, because the next page begins where that page ends.
  The viewer then goes past the page without drawing or showing it.
- A press for a chapter waits until the page on its way is set, and the viewer takes it from that page.
- A press the other way (Up after Down, Left after Right) abandons the page on its way, and the viewer logs a line.
  If the viewer went past pages on the way to it, it sets the last of them again, as it set that page before, and shows it.
  Otherwise it keeps the page shown and leaves the panel alone.
  If the panel shows the note that a chapter is being prepared, as after the viewer imported a chapter for the abandoned page, the viewer draws and shows the current page again.
- The menu waits until the page is on the panel, and opens from it.

So presses made during a refresh end where the reader expects them to.
Down three times shows the third page on, Down and Up show nothing new, and Down, Down and Up show the page after the one shown.
The viewer keeps the goal it set the page on its way from, and the goals of up to 15 pages it went past before that page.
A press that would go past more pages waits until the page on its way is shown.

The viewer lets a refresh that has begun finish, and gives up the page's grays.
While a book's first page is on its way, there is no page of the book to return to, so the viewer takes a press once that page is drawn, from it.
While the menu is open, the menu takes each press in order once the panel is at rest, and the viewer then draws and shows the menu once.
For example, Down twice and Confirm choose the item two below the mark.
A press after the one that closes the menu waits for the page that the menu closes on.
If what was asked comes to nothing, as the page after a book's last does, the viewer sets again the page it gave up or went past for it, and shows that page.

The page is kept as the text viewer keeps one, and shown the same way (`reader/glyph_panel.h`): a list of its glyphs, 12 bytes each and 3,072 at the most, from which the bands of the panel are made, 16 rows at a time as the panel asks for them: once for its refresh in black and white, and on a panel of four levels once more for its gray pass ([Trying faces on the panel](text-viewer.md) says more).
The faces a page's glyphs are of stay held until the page is shown.
A page of the chapter on the panel is shown by a fast refresh, but every fifteenth by a half refresh; the first page of another chapter or of another book by a half refresh; and the first page of all by a full one.
After the gray pass, or, on a panel that swaps its planes as the X4's does, after every switch-off of the drive voltages, the panel asks for the page once more and writes it into the old-image plane in black and white before the next page is begun, so that the next fast refresh leaves nothing of this one.

A page with a picture is given in bands of the page's rows, from its top, so that each picture's rows are read from the cache once a pass, in order: on a panel turned a quarter, as the X4's is, a band of 16 of the page's rows is 16 of the panel's columns, its height, which the X4's panel writes as a window two bytes wide, at about 0.16 ms more than its bytes as part of whole rows ([Windows of a plane](panel-and-buttons.md#windows-of-a-plane)); a page with none is given in bands of the panel's rows.
A page's pictures are read once more if the panel asks for the page again.

For each note shown, a line says of which chapter it is, which note, the reason the chapter's record gives, as `bn-bundle` names it, and how long finding the chapter took: `book: chapter 2: the note that it is refused (no memory), made in`, and the milliseconds.
For each chapter imported, lines say that it is not imported, which EPUB it is imported from, and how long importing it took and what became of it (`book: chapter 2 imported in`, the milliseconds, `whole` and its blocks); or why it could not be imported; and whether the memory of the pages was given up for it, and the import given up for a press or for sleep.
For each book whose bundle is made, lines say why (`book: book.bundle: no bundle yet: making it from its EPUB`), which EPUB it is made from, and how long making it took and of how many documents (`its bundle made in`, the milliseconds, `of 3 documents, none imported yet`); or why it could not be made, and that a bundle begun was taken away.
For each page shown, a line says where it is and how long making it took (opening its chapter, paging it and drawing it; for a page shown before and set again as it was, that it was; and, for a page set ahead, how long setting it took before it was asked for, after what was left of paging it once it was, and for one drawn ahead the same of drawing it), and the line after it what the panel took (writing its planes, and for a page written ahead how long writing them took before it was asked for, after what was left of them once it was; the refresh that showed it in black and white, its grays, and the old-image plane written again, if it was): the two together would be more than a line of log text holds (192 bytes); for a page a button asked for, how long after the press its refresh began and the page was on the panel in black and white, as the viewer saw it, which can be a turn of the loop after the panel was done, and for a page a tour asked for, the same from when the tour asked for it; for a book, what it is; for a picture, what became of it, said with the page it is on, and for a page's pictures made ahead how long making them took before it was asked for; and for a place saved, how long saving took.
A capital dropped beside a page's lines has a line of its own when it is filled, with how long filling it took: it is said as the page is drawn, so for a page drawn ahead before the page is asked for, whether the page is then shown or given up.
The trace has the same two times of a press as the spans `press_to_refresh` and `press_to_shown`, and of a tour's asking as `asked_to_refresh` and `asked_to_shown`.
From the desktop, with two books of `corpus/` on a card with no place saved and no picture kept, each EPUB beside its bundle, and the image of the `noto` preset: the first book's first page and the next, the first page of the chapter after and the one after that, that page again in the next size, and the second book:

```
book: 1-pg11-images-3.bundle: 15 chapters, its body serif; read in the serif at 30 px
book: its EPUB, for its pictures: /pages/1-pg11-images-3.epub
book: picture 1 of 1, 464x640: made from a JPEG, 4:2:0, read at 800x1104 in 203 ms: reading 100 ms, scaling 25 ms, dithering 42 ms, keeping 6 ms
book: 1 picture on the page, ready in 204 ms
book: chapter 1 at 0+0, 1 line, 0 glyphs: opened 0 ms, paged 0 ms, drawn 0 ms
book: the panel: planes 19 ms, full refresh 3594 ms, gray planes 27 ms, gray pass 226 ms, old plane 23 ms
book: 2 faces held, 397 KB of the image; 576 KB mapped; 0 runs in another face for want of a number, 0 for want of room
book: its place is saved, chapter 1 at 0+0, in 11 ms
book: chapter 2 at 0+0, 14 lines, 264 glyphs: opened 0 ms, paged 3 ms, drawn 1 ms
book: the panel: planes 10 ms, half refresh 1586 ms, gray planes 12 ms, gray pass 225 ms, old plane 10 ms
book: from the press, 35 ms to the refresh and 1613 ms to the page
...
book: 8 faces held, 2038 KB of the image; 2560 KB mapped; 0 runs in another face for want of a number, 0 for want of room
book: its place is saved, chapter 3 at 0+0, in 0 ms
book: chapter 3 at 2+0, 18 lines, 440 glyphs: opened 0 ms, paged 0 ms (set ahead in 4 ms), drawn 0 ms (drawn ahead in 1 ms)
book: the panel: planes 0 ms (written ahead in 6 ms), fast refresh 427 ms, gray planes 15 ms, gray pass 221 ms, old plane 14 ms
book: from the press, 7 ms to the refresh and 430 ms to the page
book: its place is saved, chapter 3 at 2+0, in 1 ms
book: menu: Menu, 3 items, the mark on 1
...
book: read in the serif at 34 px
...
```

The fourth page was set, drawn and written ahead while the third was shown, and its lines say so: once Down came, the panel had only to refresh it.
The faces said after the third already count the one the fourth is set in.

And the next run, with nothing pressed: the first book where it was left, in the first size, where the page begins with the line that holds the place:

```
book: 1-pg11-images-3.bundle: 15 chapters, its body serif; read in the serif at 30 px
book: where it was left: chapter 3 at 2+0
book: chapter 3 at 2+0, 18 lines, 440 glyphs: opened 0 ms, paged 3 ms, drawn 1 ms
book: the panel: planes 6 ms, full refresh 3586 ms, gray planes 7 ms, gray pass 211 ms, old plane 6 ms
book: 2 faces held, 473 KB of the image; 704 KB mapped; 0 runs in another face for want of a number, 0 for want of room
```

(In a build with the sanitizers: the refreshes are the simulated panel's, and the rest is no measure of a device.)
A place is a block of the chapter and how many characters into it, as [`bn-pages`](pages.md) has it, so a page shown here can be printed there.
The first page of each book is a picture standing by itself: Alice's cover, a JPEG of 800 by 1104 made as wide as the page, and Pride and Prejudice's title, a PNG of 1400 by 440 made a third of that.
Each is made from its EPUB the first time and shown from the cache after, as going back to the first book's cover in a third run has it:

```
book: picture 1 of 1, 464x640: from the cache
book: 1 picture on the page, ready in 6 ms
book: chapter 1 at 0+0, 1 line, 0 glyphs: opened 0 ms, paged 0 ms, drawn 0 ms
book: the panel: planes 17 ms, half refresh 1591 ms, gray planes 26 ms, gray pass 226 ms, old plane 17 ms
book: from the press, 43 ms to the refresh and 1629 ms to the page
```

A page with a picture takes longer over its planes, its bands being windows and its picture's rows read from the cache as they are written.

With `-DBN_BOOK_TOUR=ON` as well (`BN_BOOK_TOUR` on the desktop) the viewer goes through the books by itself, for timing it with nobody at the buttons: in each book six pages forward from its start and two back, and a line when it is done.
Each page but the first of all is timed from when the tour asked for it, as a page a button asks for is from the press, so a tour says how long after its asking each page's refresh began.
On an X4, with the image of the `noto` preset in its partition and the books of its card made bundles in `/pages` by the [import check](import-check.md), Alice among them as `core-pg11-images-3.bundle`, its cover in the cache from an earlier run, as far as its first page shown by a fast refresh (the rest of its pages are said in the same lines):

```
book: core-pg11-images-3.bundle: 15 chapters, its body serif; read in the serif at 30 px
book: picture 1 of 1, 464x640: from the cache
book: 1 picture on the page, ready in 12 ms
book: chapter 1 at 0+0, 1 line, 0 glyphs: opened 19 ms, paged 2 ms, drawn 0 ms
book: the panel: planes 280 ms, half refresh 1565 ms, gray planes 296 ms, gray pass 202 ms, old plane 246 ms
book: from the tour's asking, 331 ms to the refresh and 1896 ms to the page
book: 2 faces held, 397 KB of the image; 576 KB mapped; 0 runs in another face for want of a number, 0 for want of room
book: chapter 2 at 0+0, 14 lines, 264 glyphs: opened 8 ms, paged 18 ms, drawn 12 ms
book: the panel: planes 68 ms, half refresh 1565 ms, gray planes 77 ms, gray pass 202 ms, old plane 52 ms
book: from the tour's asking, 109 ms to the refresh and 1674 ms to the page
book: 5 faces held, 1196 KB of the image; 1536 KB mapped; 0 runs in another face for want of a number, 0 for want of room
book: chapter 2 at 1+256, 16 lines, 273 glyphs: opened 0 ms, paged 0 ms (set ahead in 22 ms), drawn 0 ms (drawn ahead in 13 ms)
book: the panel: planes 0 ms (written ahead in 38 ms), fast refresh 503 ms, gray planes 75 ms, gray pass 202 ms, old plane 51 ms
book: from the tour's asking, 0 ms to the refresh and 503 ms to the page
...
```

The pages are the ones the desktop shows for the same bundle, and so are the refreshes but the first, which there is the first page of all, shown by a full refresh.
Over the tour's 16 pages of Alice and of Pride and Prejudice, opening a chapter, choosing a page and placing its glyphs took 0 to 71 ms together once the page was asked for, nothing for the seven turned forward in a chapter, which came set, drawn and written ahead; the panel took 37 to 86 ms to write a page of text into its planes once it was asked for, and 28 to 46 ms to write one ahead, 58 to 89 ms for the marks of its grays, and 34 to 64 ms for the old-image plane after them.
Over the whole tour, 256 pages, each of the 99 turned forward in a chapter came written ahead, had its refresh begun in the turn the tour asked for it, and was on the panel in black and white 503 or 504 ms after; the 50 pages up shown by a fast refresh had theirs begun 51 to 228 ms after the asking, 108 in the middle.
A page with a picture takes longer, its rows read from the cache each time: Alice's cover, a picture across the page, 280 ms, and about as long again for each of the other two.
The rest is the panel's own: a page of the chapter shown before by a fast refresh of 503 ms (longer than the panel's 417 ms by the drive voltages' coming on again, since they are switched off after each page), the first page of a chapter by a half refresh of 1.57 seconds, and a gray pass of 0.2.
A page up filled up anew is set twice, up from its end to find where it begins and then down from there, and takes the pager up to twice as long: 13 to 57 ms above, against 1 to 43 below, where a page set ahead counts what setting it took; a page up shown before is set once, the way it was.

With somebody at the buttons, on an X4: a page turned forward in a chapter with the panel at rest came set ahead, had its refresh begun 54 to 92 ms after the press (24 presses, most of them 75 to 82), and was on the panel in black and white 0.56 to 0.6 seconds after it; a page up, which is not set ahead, 109 to 213 ms after the press (5 presses).
A press that came while a page was still on its way waited for that page's refresh and its old-image plane, and its refresh began up to 0.68 seconds after it (0.94 behind a half refresh).
The first page of another chapter or book, by a half refresh, was on the panel 1.7 to 2.5 seconds after the press.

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

- **Memory**: the viewer object is about 21 KB on the device.
  Most of it is the three pages through which the viewer reads a bundle's file, its records and a chapter: the first two are the shelf's ([The book viewer's books](book-shelf.md)), and the third is the finder's.
  The object also holds about 0.6 KB through which the shelf reads and saves the file of a book's place, about 0.8 KB for the pages shown that the viewer keeps for going back, and about 0.8 KB for the presses that wait and the route of pages gone past.
  The viewer allocates about 90 KB more from the heap for the X4's panel.
  The list of glyphs and a band take about 40 KB of it, and the finder sets pages in about 24 KB (the breaker's nodes and the setter's records, the pager's entries, and records for 128 lines twice, [Finding a book's page](page-finder.md)).
  The viewer makes a page's own pictures (its dropped capitals', its markers' and its strip of ink) in 16 KB, and the drawer's painter fills a capital in 12 KB ([Drawing a book's page](page-drawer.md)).
  A page's pictures and a row of one take under 2 KB.
  The viewer also allocates about 0.5 KB for the hyphenator of each built-in table.
  The importer a chapter not imported yet, or a book's bundle, is made by is made for it and let go after it: 173 KB on a device without PSRAM, and 20 KB more for what reads pictures' sizes ([Importing a book](book-importer.md)).
  On a device without PSRAM, such as the X4 and the X3, the importer's memory does not fit beside the viewer's, and the application tells the viewer so (`GiveUpMemoryToImport()`).
  Before each import, the viewer shows the note that it is preparing the chapter or the book, and waits until the panel has started that note's refresh.
  It then frees all the memory it holds except its own object: the finder's 24 KB, the painter's 12 KB, the memory for a page's pictures, the list of glyphs and the band, and the 16 KB for a page's own pictures.
  After the import, the viewer allocates that memory again, and lays out and draws the page as usual.
  On other devices, the viewer allocates the importer beside its own memory, and frees its memory first only if that allocation fails.
  If the importer still cannot be allocated, the viewer shows a note that says there is not enough memory.
  The shelf takes about 8 KB more for a moment each time a book is chosen, to look at the EPUB beside its bundle.
  A page's pictures take about 4.5 KB more the first time one is shown, and about 106 KB more the first time one is made, which are kept ([The pictures of a book's pages](page-pictures.md)).
- **Flash**: about 63 KB, as compiled for the device, of which the menu's lists are about 6 KB; about 16 KB for its books and where each was left, with about 1 KB for the file of a book's place ([The book viewer's books](book-shelf.md)); about 7 KB for finding its pages ([Finding a book's page](page-finder.md)); about 8 KB for drawing its pages, with what fills a dropped capital besides ([Drawing a book's page](page-drawer.md)); about 2 KB for the menu, its drawing and the actions ([Actions and menus](menus.md)); the 4 KB or so of the glyph panel, which the text viewer shares; and about 9 KB for a page's pictures, with the picture maker and the readers, the scaler and the ditherer it puts together, and the reader of the ZIP file's entries.
  A firmware built with it is about 860 KB.
- **What a book can do to it**: be shown wrong, and nothing worse.
  A chapter refused or cut short by its import has a note on the panel that says so (above); one that cannot be opened or set is said in a line and passed over; one that cannot be read again to be drawn is shown as far as it could be; a page of more glyphs than the list holds has the rest left out, which the page's line says.

## Checked

Its unit tests give it images and bundles written for them, on a simulated panel: each line's glyphs where its block's margin, indent and alignment and the line's top put them, by pens worked out in the test; pages set at a margin of 24, of 8 and of none, and a margin held to a quarter of the panel's narrower side; an item whose marker would pass the panel's edge moved in, its marker beginning at the edge, at either margin; each run in the face its style asks for; a page that begins part of the way down a block; pages on and back across chapters and over documents with nothing to show; the chapters, the sizes, the kinds and the books gone round; a chapter refused shown as its note, and a chapter cut short as its pages and then its note, each note's words for its reason, paged to and past either way, shown again when the menu is closed on it and after a change of size, its words on lines between the margins, and no place saved on it; a page of the chapter shown by a fast refresh, and the first of another chapter or book by a half one; the times from a press, and none on a tour; a page given up for what was asked meanwhile, and shown again when that came to nothing; faces given up and held again; a card that stops reading; and a tour.

The tests of chapters that have not been imported yet use bundles that the book importer makes from EPUBs that the tests write.
They check that:

- the viewer imports each chapter when the reader reaches it, and only once;
- the viewer imports the chapter that holds the saved place first, and opens the book at that place;
- the viewer finds the EPUB that the bundle was made from where the import check would have put it, and skips another file with the same name and length;
- a chapter whose EPUB is not on the card shows a note, the reader can page past it, and the viewer tries the import again when the reader returns to the chapter;
- the viewer frees all the memory it can for each chapter after the panel has refreshed the chapter's note, allocates the memory again afterward, and lays out and draws pages as before;
- the viewer shows the note that it is preparing a chapter once the import has taken a second;
- a press in the other direction cancels a chapter's import, and the viewer draws the current page again; sleep also cancels the import.

Of pages up: each page back, and down again, the page shown there going down, glyph for glyph, where one ended early to keep a block together, and the line that says so; a page filled up where none was shown before it, after a start, and shown again as it was; the last page of the chapter before as it was shown, and the note after a chapter cut short come to before the chapter's last page; the pages shown forgotten with another size; and as many pages back as it keeps, less the one shown, however far it is gone back.
Of pages set ahead: each page of a book whose lines end inside long words, set ahead, the same, line for line and glyph for glyph, as when it is set after its press; and setting one far down a long block in turns of no more than 5 ms and a step.

The tests of pages drawn ahead check that:

- the panel's first command after Down starts the refresh;
- after pages turned down and up, chapters changed in either direction, and a size chosen in the menu, the panel shows the same pixels as with nothing drawn ahead;
- Down shows the same page, pixel for pixel, whether the viewer was setting the page after, drawing it, making its picture, or writing it, or had finished;
- when Down abandons a page that it took from the work ahead while that page was still being drawn, the viewer does not log that the page after it came drawn ahead;
- Up while the panel writes the page after ahead stops that writing, and the viewer writes and shows the page before as it would with nothing written ahead;
- the viewer draws the fifteenth page turned ahead, but does not write it ahead;
- the viewer logs a page's pictures when it takes the page, before the page's own line, and not when it abandons the page;
- pages turned through chapters that the viewer imports as the reader reaches them, freeing all the memory it can for each import, match the pages with nothing drawn ahead;
- a tour asks for each page once the viewer has drawn the page after ahead.

The tests of presses while a page is on its way check that:

- Down while the viewer is still looking for a page skips that page, and the viewer never makes its picture;
- Up while the viewer draws a page, or while the panel writes its rows, abandons the page, and the page shown stays without a refresh;
- when a press in the other direction abandons the page that follows a chapter's import, with the import's note on the panel, the viewer shows the current page again;
- Right while a page is on its way goes to the chapter after that page, and waits until the viewer has set that page;
- Down three times during a refresh shows only the third page on, and Down and Up during a refresh show nothing new;
- Down, Down and Up during a refresh show the page after the one shown, and Up, Up and Down the page before, as it was shown;
- the viewer drops a press that arrives while 16 wait, and shows the page on its way once it has gone past 15 pages;
- Up while the viewer imports a chapter that it went past a page to reach abandons the import and shows that page;
- the menu takes each press made before it is on the panel, in order, and the viewer shows the menu once after them; a press after the one that closes the menu turns the page;
- the menu, asked for while a book's first page is on its way, opens once that page is shown;
- the viewer takes Up, Right and Left pressed while it has set part of the page after the one shown, and Left pressed while it opens the chapter after or sets its first page, and turns pages as usual afterward.

Of the menu: each of its lists gone through, sizes, typefaces, lines and books chosen in it and the page set again in them; a typeface the image has not marked as not available and refused; and Back on a page, a button held and one let go asking for nothing.
Of notes in place of a page: a file that is no book and a book with nothing in it each a note that it cannot be opened, saying why; and a card with no books a note that says so, the menu closed on it looking in the folder again and opening a book put there since.

The tests of books that have no bundle the viewer can use check that:

- the viewer makes a bundle for an EPUB that has none when it opens the book, imports its first chapter, records in the bundle what made it and when the card says the EPUB was written, and at the next start opens the book where it was left without making the bundle again;
- the viewer makes a bundle of another version again from its EPUB, and opens the book where it was left, even though the card gives the EPUB a different time than the bundle recorded;
- the viewer makes the bundle again when the EPUB beside it is another book;
- an EPUB that is not a ZIP file shows a note and leaves no bundle behind, the buttons do nothing on the note, and closing the menu on it tries again;
- a bundle of another version whose EPUB is not on the card shows a note and stays as it was, and the viewer makes it from the EPUB once the EPUB is where the import check would have put it;
- a file that is not a bundle and has no EPUB of its name shows an empty page;
- the viewer shows the note that it is preparing a book once making the bundle has taken a second;
- sleep cancels the making of a bundle and leaves nothing of it;
- the viewer frees all the memory it can to make a bundle, after it has shown the book's note.

Of where a book was left: its place saved half a second after its page is shown and not before, none for the pages turned through on the way, before the panel sleeps and before another book is opened, once, and not on a tour; the book opened there at the next start, part of the way down a block too, by its source under other text rules, from its start for a place of another EPUB or of a chapter the bundle has not, and at the chapter after where the one it was left in has nothing now; and a card that will not take the place.
Of pictures, from books whose pictures are PNG files in an EPUB beside their bundles: a picture standing by itself shown pixel for pixel in its line, in the middle, at the right and at the left as its block stands, with nothing beside it; one wider than the page made as wide as the page; one made once and shown from the cache after; one whose EPUB cannot be found not shown, and the text after it where it would be; a page given up for a press while its pictures are being made, and the picture made when the page comes again; what each line says; and an EPUB beside a bundle not taken for a book.

`e2e.BookViewer` runs the desktop application on an image `bn-font` makes of Courier Prime, over a bundle `bn-bundle` writes, and presses its buttons.
The pages the viewer says it showed are the pages `bn-pages` gives for the same bundle in the same image, each beginning where the one before ended there and with as many lines; and the ink in each picture the simulated panel saves, added up, is the ink `bn-font info` gives for every character `bn-pages` prints for that page, in the regular or the bold as its block is, and of a hyphen for each line that ends with one, and nothing else.
A heading stands in the middle, a paragraph set to both sides reaches the right margin on every line but its last, and one with a margin and an indent begins where they put it.
Back opens the book again where it was left; the next run, with nothing pressed, opens it there; and after Down twice and Power at once, the run woken from sleep opens it at the page last shown before the sleep.
A book of one picture, a PNG of the panel's four grays standing in the middle of its page, which the test writes, as it does the EPUB, is made and imported by `bn-bundle` and its EPUB put beside the bundle: the picture is shown at the page's top margin, which `BN_BOOK_MARGIN` makes 20 pixels, and in the middle across, each pixel the level it was and nothing else on the page, and the viewer says it made it; and the next run shows it the same from the cache, and says so.
With that EPUB alone on a card, the viewer makes its bundle and imports its chapter, says so, and shows the picture the same, pixel for pixel; the next run opens the bundle it made, makes nothing again, and shows the picture from the cache.
A `BN_BOOK_MARGIN` that is no number is refused.
