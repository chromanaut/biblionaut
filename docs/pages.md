# A chapter in pages

`bn-pages` (`tools/pages`) sets a chapter of a bundle in pages and prints them as text, and draws a page as the book viewer draws it on a device.
The pages are the pager's ([A chapter in pages, on a device](chapter-pager.md)): the chapter comes through the reader of its segment ([A chapter's bytes](segment.md)), each block is set in lines by the paragraph setter ([Setting a paragraph's text in lines](paragraph-setter.md)), and pages are chosen among the lines by the page chooser ([Choosing the lines of a page](page-chooser.md)).
What the tool adds is what a block's record comes to on a page, which the pager asks: the tool answers with rules made up for the purpose in the made-up face, or, given a fonts image, has the firmware's own answer for a page set in the image's faces ([A book's blocks in an image's faces](face-setting.md)); the text of each line, which the pager does not give and the tool reads again; and the printing.
It is how the format, its reader and the layout are tried together on the desktop before there is a reader on a device, and how many pages a book comes to in real faces is found.

## What it does

- **It reads a chapter only in the ways a device has**, since what reads it is what a device will read it with.
- **It checks the pager against itself as it goes**: every line of a page has to be a line of its block as the pager gives the block's lines when asked for those alone, with the same width, height, space above and marks.
- **A page is known by its first line**, and a line by its block and the character of the block it begins with.
  So a place in a chapter is a block and how many characters into it, however the place was given: as that, as a count of the chapter's characters, as a place in the source document with so many characters after it (which is what a saved position is), or as an id.
- **Three ways to a page**, each the page chooser's own:
  - *down* from a line, taking lines until one does not fit;
  - *up* to a line, for the page above one that was not come to from above.
    Where filling it up comes to a line that starts a page, it is that line's page filled down, as a reader going back to a chapter's start is shown the chapter's first page.
    Above a chapter's first line it is the last page of the chapter before that was imported;
  - *about a place* the chapter is entered at: the page begins with the line the place is on, or a little above it where that line is kept with those before.
- **`walk` tries them against each other** over a chapter or a whole book: every page going down from the first line, which have to hold every line once; then the page above each, which has to end there and to hold the page before; then the page each of a great many places is entered at, which has to hold the place and to begin with its line if a page may.
- **`figures` goes through a book as the pages check does** ([Timing pages on a device](pages-check.md)), three ways, and prints the pages, the lines and the checksum of the pages each came to, which that check prints for the same bundle: down from each chapter's first line, each page from where the one before ended; up from its end, each page the one above the page before; and the pages going down came to, each as the chapter entered at its first line is shown.

## How a block's record becomes a page's measures

Without a fonts image, these are rules made up for the purpose, in the made-up face (`layout/made_up_setting.h`); the pages check sets by them too:

- Widths are in quarters of a pixel, as the made-up face has them, and heights in pixels.
  The page's text is 440 pixels wide and 760 high unless told otherwise, and the reader's text size is 16 pixels.
- A length is its three amounts added: so much of the reader's text size, so many pixels, and so much of the page's width.
  What a book wrote in em is of the reader's size by the time a block is written, whatever the size of the block's own text.
- A block's lines are as wide as the page's text less its margins, and its first line less its indent as well.
  Each margin, and the indent, is held to its limit, as in an image's faces ([A book's blocks in an image's faces](face-setting.md), "A book's spacing on a small page").
- A line is as high as the block's line height says (a multiple of its text size, or a length), held to its limits; and one and a quarter times its text size where the block says nothing, or says `line-height: normal`.
  In a block that is a picture, where the picture comes before any text, a line is as high as the picture made to fit the page's width and at the most its height; as high as it is declared, where its size is not known; and 100 pixels where neither is said.
- Above a block's first line is the block's space before and the space after of the block before it, each held to its limit.
- A block's first line starts a page if the block asks for a page to end before it, and so does a chapter's first line.
  It is kept with the line before if the block before asks to be kept with the next, and every other line of a block that asks to be kept together is kept with the line before it.
  Whatever a block asks, its second line and its last are kept with the line before ([A chapter in pages, on a device](chapter-pager.md)): no page ends after a block's first line nor begins with its last.
- A paragraph carried on in blocks after it is one paragraph ([A chapter in pages, on a device](chapter-pager.md)): a block carried on in the next ends no paragraph, and its last line is set as any other and kept with nothing; the first line of a block that carries on another has no space above it and is kept with the line before only where the block keeps its lines together, its second line is not kept, and its last, where the paragraph ends, is kept with the line before, in the block before or not.
- A run's style, to the made-up face, is 1 if it is bold, 2 if italic and 3 if both.
  A picture among words is one character.
- A capital that a block's record says is dropped is read by the size its style item gives it, of the block's text: under 1.8 times, it is not dropped, and stays in its line; up to four times, it stands beside two of the block's lines; over that, beside three.
  Those lines are narrower by its characters' widths in the made-up face, once for each line it stands beside, and by 16 quarters more.
  It is not dropped where that would leave a line narrower than a tenth of the page.
- A row of a table is set side by side as the pager sets one ([A chapter in pages, on a device](chapter-pager.md)): its table's columns, as many as its first row has, share the page's text, less 32 quarters (half the reader's text size) between each two, by what their cells come to, a character being as wide as the made-up face's `etaoinshrdlu` on the average (32 quarters); none may be narrower than a tenth of the page, or the table is set in order; and a block's own margins are inside its cell.

With `--fonts`, a block's widths, heights and spaces and each run's face are `layout::FaceSetting`'s, in real pixels of the size text is read at, and its text is measured in the image's faces, kerned and with its letters joined ([Fonts](fonts.md)).
The page is still given in quarters of a pixel across and pixels down.
What the pager makes of the answers (the space above a block, what starts a page, what is kept with what) is as above.
A capital is dropped in an image's faces as [A book's blocks in an image's faces](face-setting.md) says, beside lines narrower by its ink and the space after it.

What it does not do, either way: set text as written where a block asks for its white space to be kept, which the setter does not do either; show a link or a list's marker as anything but text; or break words, unless it is given a hyphenation table, and then only those of text in the language the table says it is of, and never a heading's.

## Running it

```
./build/host/tools/pages/bn-pages page book.bundle 0 start
./build/host/tools/pages/bn-pages page book.bundle 0 id the-road
./build/host/tools/pages/bn-pages forward book.bundle 0 1 62
./build/host/tools/pages/bn-pages back book.bundle 0 2 0
./build/host/tools/pages/bn-pages walk book.bundle --pages
./build/host/tools/pages/bn-pages figures book.bundle
./build/host/tools/pages/bn-pages lines book.bundle 0
./build/host/tools/pages/bn-pages contents book.bundle 3
./build/host/tools/pages/bn-pages walk book.bundle --fonts build/host/fonts/fonts.bnfn --face sans --size 26
./build/host/tools/pages/bn-pages figures book.bundle --spacing 200,none,300,none,none
./build/host/tools/pages/bn-pages page book.bundle 2 start --fonts build/host/fonts/fonts.bnfn --image page.png
```

`--width` and `--height` set the page (in quarters of a pixel, and in pixels), and `--table` gives a hyphenation table, the output of `bn-hyphen make`.
The table says which language it is of, and a run's words are broken by it only where the run is in that language ([Where a word may be broken](hyphenation.md), "Which text a table is for").
`--default-language` gives the language a book that names none is taken to be in, as the reader's default language stands for it on a device; unless it is given, the table's own.
`--fonts` gives a fonts image to set the text in, the output of `bn-font build`; with it `--face serif` or `--face sans` is the kind of face the book's own text is read in, and `--size` the size in pixels, of which the nearest the image has is taken.
`--spacing M,I,S,L,X` gives the limits a book's spacing is held to, in the made-up face and in an image's faces alike, each a number of thousandths or `none`: the most a margin and an indent may be, of the page's width; the most the space above or below a block may be, of its height; and the least and the most a line's height may be, of its text's size; unless it is given, the reader's ([A book's blocks in an image's faces](face-setting.md), "A book's spacing on a small page").

A page is printed as a line that says the chapter, where the page begins and where it ends (a block and a character of it, or `end`), how many lines it has, how high they stand, and whether it was filled `down` or `up`.
Then its lines: the block, the characters of the block that are on the line (from, and up to), how wide they are, how high the line is, the space above it, letters for what it is (`k` kept with the line before, `s` starts a page, `h` a hyphen is shown at its end, `l` the last of its paragraph, a figure for how many lines beside a dropped capital there are from it down, `r` one line with the line before as pages are chosen, being of the same row of a table, or `-`), for a line of a row of a table set side by side `cell` and where its block's lines begin in its cell and how wide they may be (`left+width`, in quarters of a pixel), and after a bar its text.
This is the first page of a short chapter, on a page 250 pixels wide and 120 high (`--width 1000 --height 120`, as in all that follows): a heading, which is kept with what follows, and three lines of the first paragraph.
A fourth would fit, but the paragraph's last line, after it, would then begin the next page by itself: so the page ends before the fourth, and the two go over together.

```
page chapter 0 from 0+0 to 1+99 lines 4 height 92 down
0 0 18 618 20 0 sl |The Second Chapter
1 0 31 908 20 12 k |It was a bright cold day in the
1 32 65 990 20 0 k |middle of the month, and the road
1 66 98 954 20 0 - |ran on between the fields as far
```

A table of two rows of three cells, the page down from its first row (`forward book.bundle 0 2 0`).
Each row is set side by side, in three columns with 32 quarters between them, each at least as wide as its longest word: 312, 288 and 336 quarters, the first taking the little that is over, its longest cell being far the longest.
The second row is as high as its first cell, of three lines; the cells beside it are of one.
The chapter's first page holds the heading, the paragraph and the first row, and ends there (`to 5+0`): the second row does not fit below them, and a page breaks between rows, never inside one.

```
page chapter 0 from 2+0 to end lines 9 height 100 down
2 0 4 170 20 0 l cell 0+312 |Town
3 0 6 224 20 0 lr cell 344+288 |Leaves
4 0 7 242 20 0 lr cell 664+336 |Arrives
5 0 6 234 20 0 - cell 0+312 |Marlow
5 7 13 180 20 0 r cell 0+312 |on the
5 14 19 162 20 0 lr cell 0+312 |river
6 0 6 162 20 0 lr cell 344+288 |at six
7 0 7 234 20 0 lr cell 664+336 |by noon
8 0 20 584 20 0 l |And then it went on.
```

`lines` prints each block of a chapter, and then its lines as a page's are printed: which block it is, its kind, its level, how many characters it has and how many come before it, how many lines, and, for the first block of an item of a list, `marker` and the text of the marker before it, as CSS writes it ([A book's blocks in an image's faces](face-setting.md), "A list's marker").
Four blocks of a chapter of lists, the last of three nested lists and the first of a numbered one:

```
block 4 kind 3 level 0 characters 12 before 133 lines 1 marker ◦
4 0 12 378 20 0 l |and another.
block 5 kind 3 level 0 characters 23 before 145 lines 2 marker ▪
5 0 9 296 20 0 - |A square,
5 10 23 360 20 0 kl |deeper still.
block 6 kind 3 level 0 characters 27 before 168 lines 1 marker •
6 0 27 728 20 0 l |The last of the outer list.
block 7 kind 3 level 0 characters 9 before 195 lines 1 marker 1.
7 0 9 332 20 16 l |Numbered,
```

The page that begins with the paragraph's second line (`forward ... 1 62`, the line that holds its 63rd character), as asked, though that line is kept with the one before it and a page going down from the chapter's start would not begin there:

```
page chapter 0 from 1+32 to 2+54 lines 6 height 120 down
1 32 65 990 20 0 k |middle of the month, and the road
1 66 98 954 20 0 - |ran on between the fields as far
1 99 126 872 20 0 - |as anyone could see. Nobody
1 127 137 288 20 0 kl |was on it.
2 0 20 692 20 0 - |The second paragraph
2 21 53 918 20 0 k |begins a little way in, and says
```

And the page above the second paragraph (`back ... 2 0`).
The page has room for five lines, but the paragraph's first line is kept with the heading and its second with its first: so the page begins with the first line below them that a page may begin with.

```
page chapter 0 from 1+66 to 2+0 lines 3 height 60 up
1 66 98 954 20 0 - |ran on between the fields as far
1 99 126 872 20 0 - |as anyone could see. Nobody
1 127 137 288 20 0 kl |was on it.
```

`walk --pages` prints where each page going down begins, and then what it found: how many capitals were dropped, of the blocks whose records say they begin with one, and what the three ways of coming to a page came to:

```
page chapter 0 from 0+0 lines 4 height 92
page chapter 0 from 1+99 lines 5 height 100
page chapter 0 from 2+84 lines 3 height 60
page chapter 0 from 4+0 lines 3 height 60
capitals dropped 0, of 0 blocks that say they begin with one
chapters 1, pages 4, lines 15, blocks 5, characters 359
pages above a page 4, and places entered at 9: all agree with the pages
checksum of where the pages begin 28e5b440
```

It ends with 1, and says which, if a page above a page or a place entered at does not agree with the pages going down, or if the chapter cannot be read.

`figures` prints what each of its three ways came to over the whole bundle (`layout/page_digest.h` says what the checksum is of):

```
chapters 1 of 3, blocks 5, characters 359
down: pages 4, lines 15, checksum b76bc1aa
up: pages 4, lines 16, checksum 83196b25
entered: pages 4, lines 15, checksum b76bc1aa
```

A capital that is dropped: the first paragraph of *Die Verwandlung* as `corpus/` has it, whose first letter the book floats at two and three quarter times the size of its text, on the usual page (`lines verwandlung.bundle 1`, of which these are the first four lines of block 17).
By the made-up rules the capital stands beside two lines, which are 2 x 44 + 16 = 104 narrower than the block's others and kept together (the first is kept with the heading above it besides).
The first begins with the capital's own character, and is as wide as the rest of its text:

```
17 0 44 1438 20 36 k2 |Als Gregor Samsa eines Morgens aus unruhigen
17 45 94 1514 20 0 k1 |Träumen erwachte, fand er sich in seinem Bett zu
17 95 146 1636 20 0 - |einem ungeheueren Ungeziefer verwandelt. Er lag auf
17 147 197 1596 20 0 - |seinem panzerartig harten Rücken und sah, wenn er
```

In an image's faces: the first page of the first chapter of *Alice's Adventures in Wonderland* as `corpus/` has it, imported with `bn-bundle import`, on the page an X4 held upright has with 24 pixels left round the text (432 pixels across, 752 down), in the image a build makes unless told otherwise, with words broken by the table for American English (`page alice.bundle 2 start --fonts fonts.bnfn --width 1728 --height 752 --table american_english.bnhy`).
The heading is set at the image's largest size, 38 pixels, and the paragraph at 30:

```
page chapter 2 from 0+0 to 1+266 lines 11 height 709 down
0 0 10 836 57 173 sl |CHAPTER I.
0 11 31 1604 57 0 kl |Down the Rabbit-Hole
1 0 26 1500 41 53 k |Alice was beginning to get
1 27 59 1728 41 0 kh |very tired of sitting by her sis
1 59 86 1588 41 0 h |ter on the bank, and of hav
1 86 112 1468 41 0 - |ing nothing to do: once or
1 113 142 1720 41 0 - |twice she had peeped into the
1 143 171 1628 41 0 - |book her sister was reading,
1 172 201 1672 41 0 h |but it had no pictures or con
1 201 233 1652 41 0 - |versations in it, “and what is
1 234 266 1728 41 0 h |the use of a book,” thought Al
```

And `walk` over the whole book, which says first what the text was set in, how many times one of the measure's numbers was given a face, and how many runs were set in their block's own face because the block had eight already or because their face could not be held; the book has no block that says it begins with a dropped capital:

```
set in the serif at 30 px, the book's body serif: a number was given a face 7 times,
and 0 runs were set in their block's own face for want of a number, 0 for want of room
capitals dropped 0, of 0 blocks that say they begin with one
chapters 15, pages 386, lines 6404, blocks 879, characters 168838
pages above a page 386, and places entered at 4120: all agree with the pages
checksum of where the pages begin c01786c0
```

## Drawing a page

With `--image FILE`, `page`, `forward`, `back` and `contents` also draw the page they print as the book viewer draws it on a device ([The book viewer](book-viewer.md)), and write it to FILE as a PNG.
The drawing is the viewer's own code: the page drawer places the page's glyphs, capitals, markers, rules, lines under text and pictures in the glyph panel, and the panel gives the page in strips, which the tool keeps where a device would send them to its panel.
So it needs `--fonts`, and the page is the device's panel, held as a book is read on it, less the margin left round the text on every side: `--width` and `--height` are refused with it.
`--device` names the device, of those the desktop simulates ([The panel and the buttons](panel-and-buttons.md)): `x4`, 480 by 800 and the default, `x3`, 528 by 792, or `t5`, 540 by 960.
`--margin` is the room left round the text, in pixels: 8 unless it is given, which is the reader's, and at most a quarter of the panel's narrower side, as the viewer holds it.
The image is in four levels of gray, as both panels show a page; on a panel of two, the darker two would be black and the lighter two white.
`--justify` says how lines stand that the book sets at the side lines start from or spreads to both sides, with `--fonts`: `ragged`, `book` (as the book says, the tool's default) or `justified`; the reader's own default is `ragged`.

A book's pictures are made from its EPUB, found beside the bundle as the viewer finds it on a card ([A page's pictures](page-pictures.md)), the size they are shown and in the panel's levels, and kept in `.picture-cache` in the bundle's folder, where the viewer keeps them on the card.
A picture that cannot be had is left out of the page, as on a device, and the tool says why.

After the page it prints a line for the image: its file, its size, the device, the margin and the levels, the glyphs placed, the pictures shown of those on the page, and a checksum of the image, the CRC-32 of each pixel's level as a byte (0 black to 3 white), row after row.
Then a line for what had no room (`left out:`) and one for each picture not shown, if there are any; and, with `--glyphs`, a line for each glyph placed: where its picture's top left corner is on the panel, how wide and high it is, and what it is.
That is the face of the image it is of, by its role, style and size, and the character the face draws it for, `U+` and the character's number; or `#` and its number among the face's glyphs, for a glyph that is no character's of the Basic Multilingual Plane in its face, such as a ligature some fonts have of letters no one character stands for; or `own` for a picture the drawer made itself, such as a capital, a marker or a line of ink.
The first page of the chapter above, on the X4 with the reader's margin and ragged lines (`page alice.bundle 2 start --fonts fonts.bnfn --table american_english.bnhy --justify ragged --image alice.png --glyphs`), and a page with a picture whose EPUB is not beside the bundle:

```
page chapter 2 from 0+0 to 2+0 lines 12 height 750 down
0 0 10 836 57 173 sl |CHAPTER I.
...
1 290 310 1068 41 0 kl |or conversations?”
image alice.png: 480x800, x4, margin 8, 4 levels: glyphs 274, pictures 0 of 0, checksum 8c0f78ed
glyph 137 197 21 27 serif regular 38 U+0043
...
image nobook.png: 480x800, x4, margin 8, 4 levels: glyphs 317, pictures 0 of 1, checksum 02c7004c
picture 7, 71x75: not shown, its EPUB was not found
```

A handful of pages of the books in `corpus/`, drawn so, are kept in a baseline that `e2e.DrawnPages` holds every change to ([Pages as a device draws them](drawn-pages.md)).

## Checked

`e2e.PagesTool` (`tests/e2e/pages_tool.py`) writes chapters with `bn-bundle write-chapter`, some made up at random and one written for particular things, and sets what `bn-pages` prints beside a second working-out in Python:

- the lines of every block against the block as the script has it: their characters, in order and with nothing but spaces left out; their widths, added up in the made-up face in each character's own style; their heights, the spaces above them, and what is kept and what starts a page, worked out from the block's record by the rules above, of blocks that carry others on and blocks carried on among them;
- a capital that is dropped, worked out from the block's characters and those rules: which of the block's first characters it is, the lines beside it narrower by it, marked and kept together, the first of them beginning with it and as wide as the rest of its text, and a block with fewer lines than its capital stands beside made as high; and how many `walk` says were dropped, of how many blocks that say they have one;
- every page going down, the page above a line, and the page entered at a place (by its block, by a count of characters, by a place in the source, by an id), against pages the script chooses by adding the lines' heights up over the whole chapter; and the same on a page of another size;
- the page an entry of the table of contents leads to, the page above a chapter's first line, and a saved place found again after its chapter is written anew;
- the pages and lines `figures` says each of its ways came to, against the pages the script chooses the same three ways.

Whether a paragraph's lines are the best there are is not checked there: that is `e2e.LinesTool`'s, on the setter itself.

`e2e.PagesInFaces` (`tests/e2e/pages_in_faces.py`) does the same with `--fonts`, in an image `bn-font` makes of three real fonts that the build downloads for its tests: Noto Sans as the serif's regular, Noto Serif Italic as its italic and Courier Prime as the sans, so that no two faces of a size are as wide.
Its second working-out has:

- the face each run of a block is in, from the book's body class, the reader's choice, the run's class, its italic and its size; and the block's own face for a run that would be the block's ninth.
  It shows in how wide each line is: its characters added up, each as `bn-font info` says its face moves the pen, to the nearest pixel.
  The text is of letters no face of the image kerns or joins, which the test looks at first;
- what each block's record comes to in pixels of the reader's size, and the pages chosen by adding the lines' heights up;
- a book whose body is serif, one whose body is sans and one with a chapter not imported, read in the serif and in the sans at three sizes; and what `walk` says the body class is, against a count made in the test;
- words broken with a hyphenation table, where a line that ends inside a word is as wide as its letters and the face's hyphen; in the book's own English and in English written as another country's or by its three-letter code, and not in German or in Middle English, of which the table is not;
- with `--image`, a page of plain paragraphs drawn for the X4, at two margins, and for the X3, and read back from the PNG with Python's `zlib`: as large as the device's panel; a glyph for each character of the page's lines and each hyphen, in the order of the text, each named as that character in the text's face and inside the margin; ink only in glyphs' boxes and in every one of them; the same character looking the same wherever it stands; and the checksum printed that of the image's pixels; and `--image` refused without `--fonts`, with `--width`, for a device the desktop does not simulate, and with `walk`.

`tools/check-books.py` has `walk` go through chapters imported from real books, the first short ones of each or with `--walk-all` every one ([Real books](real-books.md)).
