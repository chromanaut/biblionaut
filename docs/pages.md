# A chapter in pages

`bn-pages` (`tools/pages`) lays out a chapter of a bundle in pages and prints the pages as text.
It can also draw a page as the book viewer draws it on a device.
The pages are the pager's ([A chapter in pages, on a device](chapter-pager.md)): the pager reads the chapter through its segment's reader ([A chapter's bytes](segment.md)), the paragraph setter lays out each block in lines ([Laying out a paragraph's text in lines](paragraph-setter.md)), and the page chooser chooses the pages among those lines ([Choosing the lines of a page](page-chooser.md)).
The tool adds three things:

- The measures of a block on a page, worked out from its record, which the pager asks for.
  Without a fonts image, the tool answers with rules made up for the purpose, in the made-up face.
  Given a fonts image, it uses the firmware's own answer for a page laid out in the image's faces ([A book's blocks in an image's faces](face-setting.md)).
- The text of each line, which the pager does not return, so the tool reads it a second time.
- The printing.

With it, the project tests the format, its reader and the layout together on the desktop, and finds how many pages a book comes to in real faces.

## What it does

- **It reads a chapter only in the ways a device can**, because the code that reads it is the code a device will read it with.
- **It checks the pager against itself as it goes**: every line of a page must be a line of its block as the pager returns that block's lines when asked for them alone, with the same width, height, space above and marks.
- **A page is identified by its first line**, and a line by its block and the character of the block that the line begins with.
  So a place in a chapter is a block and a number of characters into it, however the place was given: as a block and characters, as a count of the chapter's characters, as a place in the source document and a number of characters after it (which is what a saved position is), or as an id.
- **There are three ways to reach a page**, and each is the page chooser's own:
  - *down* from a line, taking lines until one does not fit;
  - *up* to a line, for the page above a page that was not reached from above.
    Where filling the page upward reaches a line that starts a page, the result is that line's page filled down, just as a reader who goes back to a chapter's start is shown the chapter's first page.
    Above a chapter's first line, the result is the last page of the nearest earlier chapter that has been imported;
  - *about a place* where the reader enters the chapter: the page begins with the line that holds the place, or a little above it where that line is kept with the lines before it.
- **`walk` tests the three ways against each other** over a chapter or a whole book.
  First it takes every page going down from the first line, and together these pages must hold every line exactly once.
  Then it takes the page above each of them, which must end where that page begins and must hold the page before it.
  Then it takes the page that each of a great many places is entered at, which must hold the place and must begin with the place's line if a page may begin there.
- **`figures` goes through a book in three ways, as the pages check does** ([Timing pages on a device](pages-check.md)), and prints the pages, the lines and the checksum of the pages that each way came to, which that check prints for the same bundle:
  - down from each chapter's first line, each page starting where the one before ended;
  - up from each chapter's end, each page being the one above the page before;
  - each page that going down came to, as the chapter is shown when entered at that page's first line.

## How a block's record becomes a page's measures

Without a fonts image, the tool uses rules made up for the purpose, in the made-up face (`layout/made_up_setting.h`).
The pages check lays out pages by the same rules.

- Widths are in quarters of a pixel, as the made-up face gives them, and heights are in pixels.
  The page's text is 440 pixels wide and 760 high unless `--width` and `--height` say otherwise.
  The reader's text size is 16 pixels.
- A length is the sum of three amounts: a multiple of the reader's text size, a number of pixels, and a fraction of the page's width.
  By the time a block is written, a length that the book gave in em is a multiple of the reader's text size, whatever the size of the block's own text.
- A block's lines are as wide as the page's text less the block's margins, and its first line is narrower by its indent as well.
  A block that the book centers gets half of the room its width leaves on each side, as in an image's faces.
  Each margin, and the indent, stays within its limit, as in an image's faces ([A book's blocks in an image's faces](face-setting.md), "A book's spacing on a small page").
- A line's height is what the block's line height says (a multiple of its text size, or a length), within its limits.
  Where the block says nothing, or says `line-height: normal`, a line is one and a quarter times the block's text size.
  In a block that is a picture, where the picture comes before any text, a line is as high as the picture, scaled down to the page's width if it is wider, and at most the page's height.
  Where the picture's size is not known, the line is as high as the picture's declared height, and where neither is given, it is 100 pixels.
- The space above a block's first line is the block's space before plus the space after of the block before it, each within its limit.
- A block's first line starts a page if the block asks for a page break before it, and a chapter's first line always starts a page.
  A block's first line is kept with the line before if the block before asks to be kept with the next.
  In a block that asks to be kept together, every line after the first is kept with the line before it.
  Whatever a block asks, its second line and its last line are kept with the line before ([A chapter in pages, on a device](chapter-pager.md)): no page ends after a block's first line, and no page begins with its last.
- A paragraph that continues in the blocks after it is one paragraph ([A chapter in pages, on a device](chapter-pager.md)):
  - A block that continues in the next block ends no paragraph, and its last line is laid out like any other line and is kept with nothing.
  - The first line of a block that continues another has no space above it, and is kept with the line before only where the block keeps its lines together.
  - That block's second line is not kept with the line before.
  - That block's last line, where the paragraph ends, is kept with the line before, whether that line is in the block before or not.
- To the made-up face, a run's style is 1 if the run is bold, 2 if it is italic, and 3 if it is both.
  A picture among words counts as one character.
- For a capital that a block's record marks as dropped, the made-up rules read the capital's size from its style item, as a multiple of the block's text size.
  Under 1.8 times, the capital is not dropped and stays in its line; up to four times, it stands beside two of the block's lines; above that, it stands beside three.
  Each of those lines is narrower by the width of the capital's characters in the made-up face, once for each line the capital stands beside, plus 16 quarters.
  The capital is not dropped where dropping it would leave a line narrower than a tenth of the page.
- The pager lays out a row of a table side by side ([A chapter in pages, on a device](chapter-pager.md)).
  The table's columns, as many as its first row has, share the page's text width, less 32 quarters (half the reader's text size) between each two columns.
  They share it according to what their cells come to, taking a character to be as wide as the average of the made-up face's `etaoinshrdlu` (32 quarters).
  No column may be narrower than a tenth of the page; if one would be, the table is laid out in order, each block below the one before.
  A block's own margins are inside its cell.

With `--fonts`, a block's widths, heights and spaces and each run's face come from `layout::FaceSetting`, in real pixels of the size the text is read at.
`layout::FaceMeasure` measures the text in the image's faces, with kerning and with letters joined ([Fonts](fonts.md)).
The page is still given in quarters of a pixel across and in pixels down.
The pager uses those answers (the space above a block, what starts a page, what is kept with what) as described above.
A capital is dropped in an image's faces as [A book's blocks in an image's faces](face-setting.md) describes, beside lines that are narrower by its ink and the space after it.

In either case, the tool does not:

- lay out text as written where a block asks for its white space to be preserved, which the setter does not do either;
- show a link as anything but text, or a list's marker as anything but text except on a page that `--image` draws;
- break words unless it is given a hyphenation table; even then, it breaks only words of text in the language that the table declares, and never a heading's words.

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

`--width` and `--height` set the page's size, in quarters of a pixel and in pixels respectively.
`--table` gives a hyphenation table, the output of `bn-hyphen pack`.
The table declares its language, and the tool breaks a run's words with it only where the run is in that language ([Choosing a table by language](hyphenation.md#choosing-a-table-by-language)).
`--default-language` gives the language that a book that names none is assumed to be in, as the reader's default language does on a device; without it, the tool uses the table's language.
`--fonts` gives a fonts image to lay out the text in, the output of `bn-font build`.
With it, `--face serif` or `--face sans` sets the kind of face that the book's own text is read in, and `--size` sets the size in pixels; the tool uses the nearest size the image has.
`--spacing M,I,S,L,X` gives the limits on a book's spacing, in the made-up face and in an image's faces alike.
Each limit is a number of thousandths, or `none`:

- the most a margin and an indent may be, as thousandths of the page's width;
- the most the space above or below a block may be, as thousandths of the page's height;
- the least and the most a line's height may be, as thousandths of its text's size.

Without `--spacing`, the tool uses the reader's limits ([A book's blocks in an image's faces](face-setting.md), "A book's spacing on a small page").

The tool prints a page as a line that shows the chapter, where the page begins and where it ends (a block and a character in it, or `end`), how many lines the page has, how far down the page they reach, and whether the page was filled `down` or `up`.
Then come its lines, one to a line of output, each with:

- the block;
- the characters of the block that are on the line (from, and up to);
- how wide they are;
- how high the line is;
- the space above it;
- letters for what the line is:
  - `k`: kept with the line before;
  - `s`: starts a page;
  - `h`: a hyphen is shown at its end;
  - `l`: the last line of its paragraph, or a line that the text asked to end;
  - a number: how many lines beside a dropped capital there are from this line down;
  - `r`: treated as one line with the line before when pages are chosen, because both are in the same row of a table;
  - `-`: none of these;
- for a line of a table row laid out side by side, `cell` and then where its block's lines begin in its cell and how wide they may be (`left+width`, in quarters of a pixel);
- after a bar, its text.

This is the first page of a short chapter, on a page 250 pixels wide and 120 high (`--width 1000 --height 120`, as in all the examples that follow).
It holds a heading, which is kept with what follows, and three lines of the first paragraph.
A fourth line would fit, but then the paragraph's last line, after it, would begin the next page by itself.
So the page ends before the fourth line, and those two lines go over to the next page together.

```
page chapter 0 from 0+0 to 1+99 lines 4 height 92 down
0 0 18 618 20 0 sl |The Second Chapter
1 0 31 908 20 12 k |It was a bright cold day in the
1 32 65 990 20 0 k |middle of the month, and the road
1 66 98 954 20 0 - |ran on between the fields as far
```

This is a table of two rows of three cells, on the page going down from its first row (`forward book.bundle 0 2 0`).
The tool lays out each row side by side, in three columns with 32 quarters between them, each at least as wide as its longest word: 312, 288 and 336 quarters.
The first column takes the little width that is left over, because its longest cell is by far the longest.
The second row is as high as its first cell, which has three lines; the cells beside it have one line each.
The chapter's first page holds the heading, the paragraph and the first row, and ends there (`to 5+0`).
The second row does not fit below them, and a page breaks between rows, never inside one.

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

`lines` prints each block of a chapter, followed by the block's lines in the same form as a page's lines.
The block's own line shows which block it is, its kind, its level, how many characters it has, how many characters come before it, and how many lines it has.
For the first block of a list item, it also shows `marker` and the text of the marker before the block, as CSS writes it ([A book's blocks in an image's faces](face-setting.md), "A list's marker").
Here are four blocks of a chapter of lists, the last of three nested lists and the first of a numbered one:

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

This is the page that begins with the paragraph's second line (`forward ... 1 62`, the line that holds its 63rd character).
The page begins there as asked, even though that line is kept with the one before it, and a page going down from the chapter's start would not begin there:

```
page chapter 0 from 1+32 to 2+54 lines 6 height 120 down
1 32 65 990 20 0 k |middle of the month, and the road
1 66 98 954 20 0 - |ran on between the fields as far
1 99 126 872 20 0 - |as anyone could see. Nobody
1 127 137 288 20 0 kl |was on it.
2 0 20 692 20 0 - |The second paragraph
2 21 53 918 20 0 k |begins a little way in, and says
```

And this is the page above the second paragraph (`back ... 2 0`).
The page has room for five lines, but the first paragraph's first line is kept with the heading, and its second line with its first.
So the page begins with the first line below them that a page may begin with.

```
page chapter 0 from 1+66 to 2+0 lines 3 height 60 up
1 66 98 954 20 0 - |ran on between the fields as far
1 99 126 872 20 0 - |as anyone could see. Nobody
1 127 137 288 20 0 kl |was on it.
```

`walk --pages` prints where each page going down begins, and then what the walk found: how many capitals were dropped, out of the blocks whose records say they begin with one, and what each of the three ways of reaching a page came to:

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

If a page above a page, or the page for a place entered at, does not agree with the pages going down, or if the chapter cannot be read, `walk` reports which and exits with status 1.

`figures` prints what each of its three ways came to over the whole bundle (`layout/page_digest.h` describes what the checksum covers):

```
chapters 1 of 3, blocks 5, characters 359
down: pages 4, lines 15, checksum b76bc1aa
up: pages 4, lines 16, checksum 83196b25
entered: pages 4, lines 15, checksum b76bc1aa
```

Here is a dropped capital: the first paragraph of *Die Verwandlung* as `corpus/` has it.
The book floats the paragraph's first letter at two and three quarter times the size of its text.
These are the first four lines of block 17, on the usual page (`lines verwandlung.bundle 1`).
By the made-up rules, the capital stands beside two lines, which are 2 x 44 + 16 = 104 quarters narrower than the block's other lines and are kept together (the first of them is also kept with the heading above it).
The first line begins with the capital's own character, and is as wide as the rest of its text:

```
17 0 44 1438 20 36 k2 |Als Gregor Samsa eines Morgens aus unruhigen
17 45 94 1514 20 0 k1 |Träumen erwachte, fand er sich in seinem Bett zu
17 95 146 1636 20 0 - |einem ungeheueren Ungeziefer verwandelt. Er lag auf
17 147 197 1596 20 0 - |seinem panzerartig harten Rücken und sah, wenn er
```

In an image's faces, this is the first page of the first chapter of *Alice's Adventures in Wonderland* as `corpus/` has it, imported with `bn-bundle import`.
The page is the one an X4 held upright has with 24 pixels left around the text (432 pixels across, 752 down).
The faces are those of the image a build makes by default, and words are broken by the table for American English (`page alice.bundle 2 start --fonts fonts.bnfn --width 1728 --height 752 --table american_english.bnhy`).
The heading is laid out at the image's largest size, 38 pixels, and the paragraph at 30:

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

And this is `walk` over the whole book.
It first reports the face and size the text was laid out in, how many times one of the measure's numbers was given a face, and how many runs were laid out in their block's own face, either because the block already had eight faces or because their face could not be held.
The book has no block that says it begins with a dropped capital:

```
set in the serif at 30 px, the book's body serif: a number was given a face 7 times,
and 0 runs were set in their block's own face for want of a number, 0 for want of room
capitals dropped 0, of 0 blocks that say they begin with one
chapters 15, pages 386, lines 6404, blocks 879, characters 168838
pages above a page 386, and places entered at 4120: all agree with the pages
checksum of where the pages begin c01786c0
```

## Drawing a page

With `--image FILE`, the commands `page`, `forward`, `back` and `contents` also draw the page they print, as the book viewer draws it on a device ([A book on the panel](book-viewer.md)), and write it to FILE as a PNG.
The drawing uses the viewer's own code.
The page drawer places the page's glyphs, capitals, markers, rules, lines under and through text, and pictures in the glyph panel, the panel hands over the page in strips, and the tool keeps each strip where a device would send it to its panel.
So `--image` needs `--fonts`.
The page is the device's panel, held the way a book is read on it, less the margin left around the text on every side, so the tool rejects `--width` and `--height` with `--image`.
`--device` names the device, from those the desktop simulates ([The panel and the buttons](panel-and-buttons.md)): `x4`, 480 by 800, the default; `x3`, 528 by 792; or `t5`, 540 by 960.
`--margin` sets the room left around the text, in pixels.
It is 8 by default, which is the reader's margin, and at most a quarter of the panel's narrower side, as the viewer limits it.
The image is in as many levels of gray as the device's panel shows, which is four on all three devices; on a panel with two levels, the darker two would be black and the lighter two white.
`--justify`, with `--fonts`, sets how the tool lays out the lines that the book aligns to the side lines start from, or spreads to both sides: `ragged`, `book` (as the book says, the tool's default) or `justified`.
The reader's own default is `ragged`.

The tool makes a book's pictures from its EPUB, which it finds beside the bundle as the viewer finds it on a card ([The pictures of a book's pages](page-pictures.md)).
It makes them at the size they are shown and in the panel's levels, and caches them in `.picture-cache` in the bundle's folder, where the viewer keeps them on the card.
A picture that the tool cannot obtain is left out of the page, as on a device, and the tool reports why.

After the page, the tool prints a line for the image: its file, its size, the device, the margin and the levels, how many glyphs were placed, how many of the pictures on the page were shown, and a checksum of the image.
The checksum is the CRC-32 of each pixel's level as a byte (0 black to 3 white), row after row.
Then, if there are any, it prints a line for what had no room (`left out:`) and a line for each picture not shown.
With `--glyphs`, it also prints a line for each glyph placed: where the top left corner of the glyph's picture is on the panel, how wide and high it is, and what it is.
What it is comes as the face of the image that it belongs to, by role, style and size, followed by one of these:

- `U+` and the number of the character that the face draws the glyph for;
- `#` and the glyph's number among the face's glyphs, for a glyph that stands for no character of the Basic Multilingual Plane in its face, such as a ligature that some fonts have for letters that no one character stands for;
- `own`, for a picture that the drawer made itself, such as a capital, a marker or a line of ink.

Below are the first page of the chapter above, drawn on the X4 with the reader's margin and ragged lines (`page alice.bundle 2 start --fonts fonts.bnfn --table american_english.bnhy --justify ragged --image alice.png --glyphs`), and a page with a picture whose EPUB is not beside the bundle:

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

`e2e.DrawnPages` checks every change against a baseline of a handful of pages of the books in `corpus/`, drawn this way ([Pages as a device draws them](drawn-pages.md)).

## Checked

`e2e.PagesTool` (`tests/e2e/pages_tool.py`) writes chapters with `bn-bundle write-chapter`, some made up at random and one written to cover particular cases.
It compares what `bn-pages` prints with a second calculation in Python of the following:

- The lines of every block, against the block as the script has it.
  Their characters must be in order, with nothing left out but spaces.
  Their widths are added up in the made-up face, in each character's own style.
  Their heights, the spaces above them, and what is kept and what starts a page are worked out from the block's record by the rules above, including for blocks that continue a paragraph into the next block and for blocks that continue one from an earlier block.
- A dropped capital, worked out from the block's characters and those rules: which of the block's first characters it is; the lines beside it, narrower by it, marked and kept together; the first of those lines, beginning with it and as wide as the rest of its text; and a block with fewer lines than its capital stands beside, made as high as those lines.
  It also checks how many capitals `walk` reports as dropped, out of how many blocks that say they have one.
- Every page going down, the page above a line, and the page entered at a place (by its block, by a count of characters, by a place in the source, by an id), against pages that the script chooses by adding up the lines' heights over the whole chapter; and the same on a page of another size.
- The page that an entry of the table of contents leads to, the page above a chapter's first line, and a saved place found again after its chapter is rewritten.
- The pages and lines that `figures` reports for each of its ways, against the pages that the script chooses in the same three ways.

The test does not check whether a paragraph's lines are the best possible: `e2e.LinesTool` checks that, on the setter itself.

`e2e.PagesInFaces` (`tests/e2e/pages_in_faces.py`) does the same with `--fonts`, in an image that `bn-font` makes of three real fonts the build downloads for its tests.
They are Noto Sans as the serif's regular face, Noto Serif Italic as its italic, and Courier Prime as the sans, so that no two faces of one size have the same widths.
Its second calculation covers:

- The face each run of a block is in, from the book's body class, the reader's choice, the run's class, the run's italic and its size; and the block's own face for a run that would be the block's ninth face.
  This shows in the width of each line: its characters added up, each by how far `bn-font info` says its face moves the pen, to the nearest pixel.
  The text uses only letters that no face of the image kerns or joins, which the test checks first.
- What each block's record comes to in pixels of the reader's size, and the pages chosen by adding up the lines' heights.
- A book whose body is serif, one whose body is sans, and one with a chapter that has not been imported, each read in the serif and in the sans at three sizes; and the body class that `walk` reports, against a count made in the test.
- Words broken with a hyphenation table, where a line that ends inside a word is as wide as its letters plus the face's hyphen.
  Words are broken in the book's own English, and in English written as another country's English or by its three-letter code; they are not broken in German or in Middle English, which the table is not for.
- With `--image`, a page of plain paragraphs drawn for the X4 at two margins, for the X3 and for the T5, and read back from the PNG with Python's `zlib`.
  The test checks that the image is as large as the device's panel.
  It checks that there is a glyph for each character of the page's lines and for each hyphen, in the order of the text, each named as that character in the text's face and inside the margin.
  It checks that there is ink only in glyphs' boxes, and in every one of them; that the same character looks the same wherever it stands; and that the printed checksum is that of the image's pixels.
  It also checks that the tool rejects `--image` without `--fonts`, with `--width`, for a device the desktop does not simulate, and with `walk`.

`tools/check-books.py` runs `walk` over chapters imported from real books: the first short ones of each book, or every one with `--walk-all` ([Real books](real-books.md)).
