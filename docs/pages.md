# A chapter in pages

`bn-pages` (`tools/pages`) lays out a chapter of a bundle in pages and prints the pages as text.
It can also draw a page as the book viewer draws it on a device, without the lines above and below the page's text, and draw the reader's own screens, such as the lists of its menu.
The pages are the pager's ([The chapter pager](chapter-pager.md)): the pager reads the chapter through the segment reader ([Segments](segment.md)), the paragraph setter lays out each block in lines ([The paragraph setter](paragraph-setter.md)), and the page chooser chooses the pages among those lines ([The page chooser](page-chooser.md)).
The tool adds three things:

- The measures of a block on a page, worked out from its record, which the pager requests.
  Without a fonts image, the tool answers with rules made up for the purpose, in the made-up face.
  Given a fonts image, it uses the firmware's own answer for a page laid out in the image's faces ([The face setting](face-setting.md)).
- The text of each line, which the pager does not return, so the tool reads it a second time.
- The printing.

With it, the project tests the segment format, the segment reader, and the layout together on the desktop, and counts how many pages a book takes in real faces.

## What it does

- **It reads a chapter only in the ways a device can**, because it reads the chapter with the same code a device uses.
- **It checks the pager against itself as it goes**: every line of a page must match a line of its block as the pager returns that block's lines when the tool requests them alone, with the same width, height, space above, and marks.
- **The tool identifies a page by its first line**, and a line by its block and the character of the block that the line begins with.
  So a place in a chapter is a block and a number of characters into it, in whichever form the command names the place: as a block and characters, as a count of the chapter's characters, as a place in the source document and a number of characters after it (the form of a saved position), or as an id.
- **There are three ways to reach a page**, and the page chooser provides each of them:
  - *down* from a line, taking lines until one does not fit;
  - *up* to a line, for the page above a page that was not reached from above.
    Where filling the page upward reaches a line that starts a page, the result is the page filled down from that line, just as a reader who goes back to a chapter's start sees the chapter's first page.
    Above a chapter's first line, the result is the last page of the nearest earlier chapter that has been imported;
  - *about a place* where the reader enters the chapter: the page begins with the line that holds the place, or a little above it where that line is kept with the lines before it.
- **A page holds as many lines as a page of the book viewer may** (`PageFinder::kMostLines`, 128, [Limits](limits.md#pages-and-the-menu)), counting each line of each cell of a table.
  Where more lines would fit, the page ends early, as it does on a device, and the tool prints `cut-short` after it.
  Only `figures` has room for every line that fits, as the pages check has.
  `--most-lines N` sets another limit for any command.
- **`walk` tests the three ways against each other** over a chapter or a whole book.
  First it lays out every page going down from the first line, and together these pages must hold every line exactly once.
  Then it lays out the page above each of them, which must end where that page begins and must hold the page before it.
  Then, for each of a great many places, it lays out the page shown when the chapter is entered at that place; the page must hold the place, and must begin with the place's line if a page may begin there.
- **`figures` lays out a book's pages in three ways, as the pages check does** ([Timing pages on a device](pages-check.md)), and for each way prints the number of pages and of lines and the checksum of the pages, as that check prints them for the same bundle:
  - down from each chapter's first line, each page starting where the one before ended;
  - up from each chapter's end, each page being the one above the page before;
  - for each page found going down, the page shown when the chapter is entered at that page's first line.

## Measuring a block's record

Without a fonts image, the tool uses rules made up for the purpose, in the made-up face (`layout/made_up_setting.h`).
The pages check lays out pages by the same rules.

- Widths are in quarters of a pixel, as the made-up face measures them, and heights are in pixels.
  The page's text is 440 pixels wide and 760 high unless `--width` and `--height` specify otherwise.
  The reader's text size is 16 pixels.
- A length is the sum of three amounts: a multiple of the reader's text size, a number of pixels, and a fraction of the page's width.
  The importer writes a length that the book specified in em as a multiple of the reader's text size, whatever the size of the block's own text.
- A block's lines are as wide as the page's text less the block's margins, and its first line is narrower by its indent as well.
  In a block that the book centers, each side receives half of the room that the block's width leaves, as in an image's faces.
  Each margin, and the indent, stays within its limit, as in an image's faces ([The face setting](face-setting.md), "A book's spacing on a small page").
- A line's height is what the block's line height specifies (a multiple of its text size, or a length), within its limits.
  Where the block specifies no line height, or specifies `line-height: normal`, a line is one and a quarter times the block's text size.
  In a block that is a picture, where the picture comes before any text, a line is as high as the picture, scaled down to the page's width if it is wider, and at most the page's height.
  Where the picture's size is not known, the line is as high as the picture's declared height, and where neither is given, it is 100 pixels.
- The space above a block's first line is the block's space before plus the space after of the block before it, each within its limit.
- A block's first line starts a page if the block requests a page break before it, and a chapter's first line always starts a page.
  A block's first line is kept with the line before if the block before specifies that it is kept with the next, or if the block itself specifies that it is kept with the one before.
  In a block that specifies that its lines are kept together, every line after the first is kept with the line before it.
  A heading's second line and its last line are kept with the line before, and so are the second line of a block that is kept with the one before it, and the lines that keep a large picture with its caption ([The chapter pager](chapter-pager.md)).
  Otherwise a page may end after a paragraph's first line, or begin with its last.
- A paragraph that continues in the blocks after it is one paragraph ([The chapter pager](chapter-pager.md)):
  - A block that continues in the next block ends no paragraph, and its last line is laid out like any other line and is kept with nothing.
  - The first line of a block that continues another has no space above it, and is kept with the line before only where the block keeps its lines together.
  - That block's second line is not kept with the line before.
  - In a heading, that block's last line is kept with the line before, whether that line is in the block before or not.
- To the made-up face, a run's style is 1 if the run is bold, 2 if it is italic, and 3 if it is both.
- An inline picture that does not stand on a line of its own is as high as the book shows it, since the reader's text is a book's usual 16 pixels, but no higher than the block's lines.
  It is as wide as that height makes it in proportion to its own size, but no wider than the narrower of the block's first line and its other lines, or, in a row of a table laid out side by side, than its cell's room less the first line's indent.
  A drop cap replaces the first line's indent.
  The room beside it limits the width of every inline picture of the block, because the setter receives each picture's width before it chooses the picture's line.
  The setter counts it in a style that stands for that width ([The paragraph setter](paragraph-setter.md)).
  A picture whose size the chapter does not record counts as one character of the text around it.
- For a capital that a block's record marks as a drop cap, the made-up rules read the capital's size from its style item, as a multiple of the block's text size.
  Under 1.8 times, the capital is not dropped and stays in its line; up to four times, it stands beside two of the block's lines; above that, it stands beside three.
  Each of those lines is narrower by the width of the capital's characters in the made-up face, once for each line the capital stands beside, plus 16 quarters.
  The made-up rules do not drop the capital where dropping it would leave a line narrower than a tenth of the page.
- For a picture that comes first in such a block, the made-up rules read the lines from the size at which the book shows the picture ([The chapter pager](chapter-pager.md)).
  The picture is as high as the lines it stands beside, and each of those lines is narrower by the width that this height gives the picture, in quarters of a pixel, plus the same 16 quarters.
  The same tenth of the page applies.
- The made-up rules charge nothing for a hyphen, so the line breaker breaks a word wherever that leaves the lines more even.
- The pager lays out a row of a table side by side ([The chapter pager](chapter-pager.md)).
  The table's columns, as many as its first row has, share the page's text width, less 32 quarters (half the reader's text size) between each two columns.
  They share it according to what their cells need, and a character counts as wide as the average of the made-up face's `etaoinshrdlu` (32 quarters).
  If even columns would be narrower than a tenth of the page, the pager lays out the table in order, each block below the one before.
  A block's own margins are inside its cell, but no more than 64 quarters of a margin count on a side where there is another column, and the margins never make the text narrower than its columns' longest word needs ([The chapter pager](chapter-pager.md)).
  The pager also lays out a row in order if a picture's width at its page height, rounded to the nearest pixel, exceeds the width of its cell, or if a cell is too narrow for a word.
  In a row laid out in order, a picture that begins a block after the row's first is kept with the line before it.

With `--fonts`, a block's widths, heights, and spaces and each run's face come from `layout::FaceSetting`, in real pixels at the reader's text size.
`layout::FaceMeasure` measures the text in the image's faces, with kerning and with letters joined ([Fonts](fonts.md)).
The page's width is still in quarters of a pixel and its height in pixels.
The pager uses those answers (the space above a block, what starts a page, what is kept with what) as described above.
In an image's faces, a drop cap is laid out as [The face setting](face-setting.md) describes, beside lines that are narrower by its ink and the space after it.

In either case, the tool does not:

- keep a long line whole in a block that preserves white space: the line wraps like any other;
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
./build/host/tools/pages/bn-pages figures book.bundle --spacing 200,none,300,none,none,500,50
./build/host/tools/pages/bn-pages page book.bundle 2 start --fonts build/host/fonts/fonts.bnfn --image page.png
```

`--width` and `--height` set the page's size, in quarters of a pixel and in pixels respectively.
`--table` names a hyphenation table, the output of `bn-hyphen pack`.
The table declares its language, and the tool breaks a run's words with it only where the run is in that language ([Choosing a table by language](hyphenation.md#choosing-a-table-by-language)).
`--default-language` sets the language that the tool assumes for a book that names none, as the application's default language does on a device; without it, the tool uses the table's language.
`--fonts` names a fonts image to lay out the text in, the output of `bn-font build`.
With it, `--face serif` or `--face sans` selects the first family of that role for the book's own text.
The tool uses the available size nearest to the pixel size given by `--size`.
`--body-after N`, with `--fonts`, sets how many characters of imported text settle the body class of a book with a chapter that has not been imported; without it, the tool uses the reader's figure ([The face setting](face-setting.md)).
`--spacing M,I,S,L,X,W,T` sets the limits on a book's spacing, in the made-up face and in an image's faces alike.
Each limit is a number of thousandths, or `none`:

- the most a margin and an indent may be, as thousandths of the page's width;
- the most the space above or below a block may be, as thousandths of the page's height;
- the least and the most a line's height may be, as thousandths of its text's size;
- the most that letter spacing may move letters apart, and the most that it may move them closer together, as thousandths of their text's size.
  The made-up face ignores letter spacing.

Without `--spacing`, the tool uses the application's default limits ([The face setting](face-setting.md), "A book's spacing on a small page").

The tool prints a page as a line that shows the chapter, where the page begins, and where it ends (a block and a character in it, or `end`), how many lines the page has, how far down the page they reach, whether the page was filled `down` or `up`, and `cut-short` where it ended early because it had as many lines as a page of the viewer may hold.
Its lines follow, one to a line of output, each with:

- the block;
- the characters of the block that are on the line (from, and up to);
- how wide they are;
- how high the line is;
- the space above it;
- letters for what the line is:
  - `k`: kept with the line before;
  - `s`: starts a page;
  - `h`: a hyphen is shown at its end;
  - `l`: the last line of its paragraph, or a line that the text forces to end;
  - a number: how many lines beside a drop cap there are from this line down;
  - `r`: in the same row of a table as the line before, so the page chooser counts the two as one line;
  - `p`: an inline picture that stands on a line of its own, as high as the picture;
  - `-`: none of these;
- for a line of a table row laid out side by side, `cell` and then where its block's lines begin in its cell and how wide they may be (`left+width`, in quarters of a pixel);
- for a line that begins with spaces in a block that preserves white space, `indent` and then the width of the indentation, in quarters of a pixel ([The paragraph setter](paragraph-setter.md));
- after a bar, its text.

This is the first page of a short chapter, on a page 250 pixels wide and 120 high (`--width 1000 --height 120`, as in all the examples that follow).
It holds a heading, which is kept with the first two lines under it, and four lines of the first paragraph.
The paragraph's last line does not fit, and begins the next page by itself.

```
page chapter 0 from 0+0 to 1+127 lines 5 height 112 down
0 0 18 618 20 0 sl |The Second Chapter
1 0 31 908 20 12 k |It was a bright cold day in the
1 32 65 990 20 0 k |middle of the month, and the road
1 66 98 954 20 0 - |ran on between the fields as far
1 99 126 872 20 0 - |as anyone could see. Nobody
```

This is a table of two rows of three cells, on the page going down from its first row (`forward book.bundle 0 2 0`).
The tool lays out each row side by side, in three columns with 32 quarters between them, each at least as wide as its longest word: 312, 288, and 336 quarters.
The first column receives the little width that is left over, because its longest cell is by far the longest.
The second row is as high as its first cell, which has three lines; the cells beside it have one line each.
The chapter's first page holds the heading, the paragraph, and the first row, and ends there (`to 5+0`).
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
For the first block of a list item, it also shows `marker` and the text of the marker before the block, as CSS writes it ([The face setting](face-setting.md), "A list's marker").
Where the block is also the first block of items around that item, it then shows `outer` and the text of each of their markers, from the nearest outward.
Here are four blocks of a chapter of lists: a numbered list's first item, a lettered list nested directly in its second item, and an empty third item, which is a block of one empty line:

```
block 4 kind 3 level 0 characters 9 before 57 lines 1 marker 1.
4 0 9 332 20 16 l |Numbered,
block 5 kind 3 level 0 characters 23 before 66 lines 1 marker a. outer 2.
5 0 23 630 20 0 l |and lettered inside it.
block 6 kind 3 level 0 characters 20 before 89 lines 1 marker b.
6 0 20 602 20 0 l |Then another letter.
block 7 kind 3 level 0 characters 1 before 109 lines 1 marker 3.
7 0 0 0 20 0 l |
```

This is the page that begins with the paragraph's second line (`forward ... 1 62`, the line that holds its 63rd character).
The page begins there as requested, even though that line is kept with the one before it, and a page going down from the chapter's start would not begin there:

```
page chapter 0 from 1+32 to 2+54 lines 6 height 120 down
1 32 65 990 20 0 k |middle of the month, and the road
1 66 98 954 20 0 - |ran on between the fields as far
1 99 126 872 20 0 - |as anyone could see. Nobody
1 127 137 288 20 0 l |was on it.
2 0 20 692 20 0 - |The second paragraph
2 21 53 918 20 0 - |begins a little way in, and says
```

And this is the page above the second paragraph (`back ... 2 0`).
The page has room for five lines, but the first paragraph's first line is kept with the heading, and its second line with its first.
So the page begins with the first line below them that a page may begin with.

```
page chapter 0 from 1+66 to 2+0 lines 3 height 60 up
1 66 98 954 20 0 - |ran on between the fields as far
1 99 126 872 20 0 - |as anyone could see. Nobody
1 127 137 288 20 0 l |was on it.
```

`walk --pages` prints where each page going down begins, and then what the walk found: how many drop caps the setting laid out, out of the blocks whose records state that they begin with one, and the totals for each of the three ways of reaching a page:

```
page chapter 0 from 0+0 lines 5 height 112
page chapter 0 from 1+127 lines 6 height 120
page chapter 0 from 3+0 lines 4 height 96
drop caps laid out 0, of 0 blocks whose records state that they begin with one
chapters 1, pages 3, lines 15, blocks 5, characters 359
pages above a page 3, and places entered at 9: all agree with the pages
checksum of where the pages begin 9388bb52
```

If a page above a page, or the page for a place at which the chapter is entered, does not agree with the pages going down, or if the chapter cannot be read, `walk` reports which and exits with status 1.

`figures` prints the totals for each of its three ways over the whole bundle (`layout/page_digest.h` describes what the checksum covers):

```
chapters 1 of 3, blocks 5, characters 359
down: pages 3, lines 15, checksum d9f35f96
up: pages 3, lines 16, checksum 4a47ce2a
entered: pages 3, lines 15, checksum d9f35f96
```

Here is a drop cap: the first paragraph of *Die Verwandlung* as `corpus/` has it.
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
The page is that of an X4 held upright, with a margin of 24 pixels around the text (432 pixels across, 752 down).
The faces are those of the image a build makes by default, and the table for American English breaks the words (`page alice.bundle 2 start --fonts fonts.bnfn --width 1728 --height 752 --table american_english.bnhy`).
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
It first reports the face and size the text was laid out in, how many times the setting assigned one of the measure's numbers a face, and how many runs it laid out in their block's own face, either because the block already had eight faces or because there was no room to hold their face.
The book has no block whose record states that it begins with a drop cap:

```
set in the serif at 30 px, the book's body serif: the setting assigned a number a face 7 times,
and set 0 runs in their block's own face with every number in use, 0 with no room to hold their face
drop caps laid out 0, of 0 blocks whose records state that they begin with one
chapters 15, pages 386, lines 6387, blocks 879, characters 168838
pages above a page 386, and places entered at 4116: all agree with the pages
checksum of where the pages begin 46da9937
```

## Drawing a page

With `--image FILE`, the commands `page`, `forward`, `back`, and `contents` also draw the page they print, as the book viewer draws it on a device ([The book viewer](book-viewer.md)), and write it to FILE as a PNG.
The drawing uses the viewer's own code.
The page drawer places the page's glyphs, capitals, markers, rules, lines under and through text, and pictures in the glyph panel.
The glyph panel hands over the page in strips, and the tool keeps each strip where a device would send it to its panel.
So `--image` needs `--fonts`.
The page is the device's panel in the orientation for reading a book, less the margin around the text on every side, so the tool rejects `--width`, `--height`, and `--most-lines` with `--image`.
The tool draws neither the line above the page's text nor the line below it, and its page has the room that those lines would take ([The lines above and below a page](page-chrome.md#the-room-for-the-lines)).
So its pages are the ones that the viewer shows with the lines left out (`BN_BOOK_CHROME=off` on the desktop), and they are taller than the pages that the viewer shows with them.
Use `--device` to select a [simulated device](panel-and-buttons.md#desktop-simulation).
The page measures 480 by 800 on `x4` (the default) and `metalio4`, 528 by 792 on `x3`, 540 by 960 on `t5`, and 552 by 768 on `a4` and `a4lite`.
`--margin` sets the room left around the text, in pixels.
It is 8 by default, which is the margin that the application leaves by default, and at most a quarter of the panel's narrower side, as the viewer limits it.
The image is in as many levels of gray as the device's panel shows, which is four on all six devices; on a panel with two levels, the darker two would be black and the lighter two white.
`--justify`, with `--fonts`, sets how the tool lays out the lines that the book aligns to the start (the side where lines begin) or spreads to both sides: `ragged`, `book` (as the book specifies, the tool's default), or `justified`.
The book viewer's default is `ragged`.
`--hyphens H,R,L`, with `--fonts`, sets what ending lines that are not justified with hyphens costs, and `--justified-hyphens H,R,L` sets what it costs in justified lines.
Each value is a gap at a line's end that costs as much, in thousandths of the text's size: for a hyphen, for a hyphen on the line after one, and for a hyphen on the line before a paragraph's last line ([The face setting](face-setting.md#what-hyphens-cost)).
Without them, the tool uses the application's defaults.

The tool makes a book's pictures from its EPUB, the file beside the bundle with `.epub` in place of `.bundle`, and checks it as the viewer checks a book's EPUB on a card ([Page pictures](page-pictures.md)).
It makes them at the size they are shown and in the panel's levels, and caches them in a file for each book in `.biblionaut/pictures` in the bundle's folder, where the viewer keeps them on the card.
Where the tool cannot obtain a picture, it leaves the picture out of the page, as a device does, and reports why.

After the page, the tool prints a line for the image: its file, its size, the device, the margin and the levels, how many glyphs were placed, how many of the pictures on the page were shown, and a checksum of the image.
The checksum is the CRC-32 of each pixel's level as a byte (0 black to 3 white), row after row.
Then, if there are any, it prints a line for what had no room (`left out:`) and a line for each picture not shown.
With `--glyphs`, it also prints a line for each glyph placed: where the top left corner of the glyph's picture is on the panel, how wide and high it is, and what it is.
The tool names what the glyph is by the face of the image that it belongs to (role, style, and size), followed by one of these:

- `U+` and the number of the character that the face draws the glyph for;
- `#` and the glyph's number among the face's glyphs, for a glyph that stands for no character of the Basic Multilingual Plane in its face, such as a ligature that some fonts have for letters that no single character represents;
- `stored`, for a glyph whose picture a separate glyph source supplied, which no desktop tool installs;
- `bitmap`, for a [bitmap](page-pictures.md#boxes-and-bitmaps) in the page's memory, such as a drop cap, a marker, or a small inline picture;
- `ink` and the level, from 1 for light gray to 3 for black, for a rectangle of ink, such as a rule or the line under a link, in pieces of at most 255 by 255 pixels;
- `inverted`, for a piece of a rectangle that inverts what is under it.

Below are the first page of the chapter above, drawn on the X4 with the application's default margin and ragged lines (`page alice.bundle 2 start --fonts fonts.bnfn --table american_english.bnhy --justify ragged --image alice.png --glyphs`), and a page with a picture whose EPUB is not beside the bundle:

```
page chapter 2 from 0+0 to 2+0 lines 12 height 750 down
0 0 10 836 57 173 sl |CHAPTER I.
...
1 290 310 1068 41 0 kl |or conversations?”
image alice.png: 480x800, x4, margin 8, 4 levels: glyphs 274, pictures 0 of 0, checksum 8c0f78ed
glyph 137 197 21 27 serif regular 38 U+0043
...
image nobook.png: 480x800, x4, margin 8, 4 levels: glyphs 317, pictures 0 of 1, checksum 02c7004c
picture 7, 71x75: not shown, the viewer did not find its EPUB
```

`e2e.DrawnPages` checks every change against a baseline of a handful of pages of the books in `corpus/`, drawn this way ([Drawn pages and screens](drawn-pages.md)).

## Counting a book's glyphs

`bn-pages glyphs BUNDLE --fonts IMAGE` draws every page of every imported chapter as a device draws it, from the book's first page to its last, and counts the glyphs.
It takes the options of a drawn page (`--device`, `--margin`, `--size`, `--face`, `--table`), and shows no pictures unless the book's EPUB is beside the bundle.
It first prints a line for each face of the image: its number, its role (0 serif, 1 sans, 2 mono, 3 fallback), its style, its size, and how many glyphs it has.
Then it prints a line for each page:

```
$ bn-pages glyphs alice.bundle --fonts fonts.bnfn --table american_english.bnhy --device x4
face 0: role 0 style 0 size 22 glyphs 2063
...
page 2 0: lines 12 placed 274 distinct 49 bitmaps 0 left-out 0 new: 4.41.189.72 4.49.142.80 4.53.149.84 ...
...
```

A page's line gives its chapter and its number in the chapter, its lines, the glyphs placed on it, and how many of those are different glyphs.
`bitmaps` counts the bitmaps placed on it, such as a drop cap's, and `left-out` counts the glyphs that the page's list had no room for.
After `new:` comes each glyph that no earlier page of the book placed: its face, its number in the face, the bytes of its picture, and its character (0 for a glyph that no character of the face has).
The lines show how many glyphs a device that drew its own glyphs would draw at each page, and how many bytes of pictures a whole book needs ([Drawing glyphs from font files on a device](render-check.md)).

With `--store FILE`, the tool also looks up every glyph that it places in a glyph store, stores each one that the store lacks, and prints what that cost ([The glyph store](glyph-store.md#reading-a-book-through-a-store)).
The keys identify each face in the exact fonts image, so different images can share a store.
Use a new path or an existing store of the current format.

## Drawing a screen

`bn-pages screen NAME --fonts IMAGE --image FILE` draws one of the reader's own screens as a device shows it, and writes it to FILE as a PNG.
It needs no bundle.
The reader's own code draws the screen, from the lists of the book viewer's menu ([The book viewer's menu](book-menu.md)) to the glyph panel; the tool makes up only the books on the card, what the reader has chosen, and the words of the note and of the lines around a page.

| Screen | What it shows |
|---|---|
| `menu`, `menu-contents` | The menu's top list, and a table of contents with nested entries |
| `menu-text`, `menu-books` | The Text page with its sample paragraph and the [library](screens.md#the-library) with more books than fit on a page |
| `menu-books-tabs`, `menu-no-books` | The library with the mark on its [tabs](screens.md#the-tabs), and the library on a card without books |
| `menu-library-stats` | [Library statistics](screens.md#library-statistics) with daily reading on devices that have a clock |
| `menu-settings` | The [settings beside the library](screens.md#the-settings-beside-the-library), with a row for each that the device has, and About |
| `menu-clock` | The [date and time editor](book-menu.md#date-and-time) on a device with a clock, showing a leap day |
| `menu-statistics` | The [reading statistics](reading-stats.md) for a sample session and book |
| `menu-daily` | A sample week of [daily reading](book-menu.md#daily-reading) with a 30-minute goal |
| `menu-reset` | Confirmation before clearing all reading history |
| `menu-history` | Reading time and days read over the last 30 days, followed by dates and goal bars |
| `menu-streaks` | Weekly totals and reading streaks |
| `menu-lifetime` | Lifetime totals and the link to manage statistics |
| `menu-about` | The About list, with the version of the tool itself |
| `menu-license`, `menu-license-last` | The first and the last page of the license text of the About list's first project ([License texts](book-menu.md#license-texts)) |
| `menu-end` | The [end of a book](book-menu.md#the-end-of-a-book) with a long title |
| `menu-light` | The page for the front light, on a device that has one |
| `list-first`, `list-middle` | The first page of a made-up list of two pages ([Menus](menus.md)), with plain rows, and the second page of a longer one, with a row of every kind |
| `list-full`, `list-last` | A made-up list that just fills its one page, and the second page of a list with one row more |
| `list-group` | The second page of a made-up list in groups, with the heading of the group it continues |
| `tabs-list`, `tabs-only` | A made-up list in groups under tabs, with a title bar and a foot, and a short one under tabs alone |
| `controls` | A page of three sliders, an option, and a sample of text ([Controls](controls.md)) |
| `note` | A note whose title and text each take several lines |
| `page-chrome` | The lines above and below a page, on a page with no text |
| `sleep-caption`, `sleep-band` | The line under a book's cover, and the band over a page, while the device sleeps |
| `battery-band` | The band over a page before the device switches off because its battery is empty |

`--device`, `--margin`, `--size`, `--face`, `--justify`, `--table`, and `--glyphs` mean what they mean for a page, with the same defaults.
The menu shows the alignment that `--justify` names, and the Text page's sample is aligned so, with its words broken by `--table`.
On a device with a touch panel, such as the T5, the title bar has Back, and the menu has no mark.
A device with a row of buttons below its page, such as the X4, has what each button does at the foot of the menu and of the sliders.
The made-up lists have the mark on every device, as after a press, except `list-full`, which has none.
The tool prints the image's line as it does for a page, without the count of pictures.
Given a name that it does not know, it lists the screens.

```
image text.png: 480x800, x4, margin 8, 4 levels: glyphs 309, checksum f08f3bbb
glyph 20 26 15 19 sans bold 26 U+0054
...
```

With `--parts`, the tool describes the screen by its parts instead, from the top of the page down:

```
image controls.png: 540x960, t5, margin 8, 4 levels: glyphs 417, checksum 14ea89a3
text 24 41 165 sans bold 30 |Controls
area 458 45 517 47 ink 3
...
tap 270 0 540 67 back
...
```

- `text` is a run of glyphs in one face on one baseline: its left edge, its baseline, and its right edge, its face, and its characters.
- `area` is a rectangle of ink: its left, top, right, and bottom edges, and its level of ink.
- `tap` is an area where a tap does something: its edges, and what the tap does.
  The tool asks the reader's code about every pixel of the page, and joins the pixels with the same answer.
  It prints these for the made-up lists, the library, and the page of controls, on a device with a touch panel.
  The book viewer's menu does not report where its parts are, so its own screens have none.

The right and bottom edges are the first pixels outside.

## Tests

`e2e.PagesTool` (`tests/e2e/pages_tool.py`) writes chapters with `bn-bundle write-chapter`, some made up at random and one written to cover particular cases.
It compares what `bn-pages` prints with a second calculation in Python of the following:

- The lines of every block, against the block as the script has it.
  Their characters must be in order, with nothing left out but spaces.
  The script adds up their widths in the made-up face, in each character's own style.
  It works out their heights, the spaces above them, and what is kept and what starts a page from the block's record by the rules above, including for blocks that continue a paragraph into the next block and for blocks that continue one from an earlier block.
- A drop cap, which the script works out from the block's characters and those rules.
  The script works out which of the block's first characters the drop cap is, and the lines beside it, narrower by it, marked, and kept together.
  It works out the first of those lines, which begins with the capital and is as wide as the rest of its text, and a block with fewer lines than its capital stands beside, made as high as those lines.
  For a block that begins with a picture, it works out the size at which the book shows the picture, the lines that size calls for, and the picture's width beside them.
- An inline picture, which the script puts on a line of its own or counts in its line as wide as the made-up rules make it, in and out of cells; the test also checks that the chapters it writes have some of each.
  The test also checks how many drop caps `walk` reports as laid out, out of how many blocks whose records state that they have one.
- Every page going down, the page above a line, and the page entered at a place (by its block, by a count of characters, by a place in the source, by an id), against pages that the script chooses by adding up the lines' heights over the whole chapter; and the same on a page of another size.
- The page that an entry of the table of contents leads to, the page above a chapter's first line, and a saved place found again after its chapter is rewritten.
- The pages and lines that `figures` reports for each of its ways, against the pages that the script chooses in the same three ways.

The test does not check whether a paragraph's lines are the best possible: `e2e.LinesTool` checks that, on the setter itself.

`e2e.PagesInFaces` (`tests/e2e/pages_in_faces.py`) does the same with `--fonts`, in an image that `bn-font` makes of three real fonts the build downloads for its tests.
They are Noto Sans as the serif's regular face, Noto Serif Italic as its italic, and Courier Prime as the sans, so that no two faces of one size have the same widths.
Its second calculation covers:

- The face each run of a block is in, from the book's body class, the reader's choice, the run's class, the run's italic, and its size; and the block's own face for a run that would be the block's ninth face.
  This shows in the width of each line: its characters added up, each by how far `bn-font info` reports that its face moves the pen, to the nearest pixel.
  The text uses only letters that no face of the image kerns or joins, which the test checks first.
- What each block's record amounts to in pixels at the reader's text size, and the pages chosen by adding up the lines' heights.
- A book whose body is serif, one whose body is sans, and one with a chapter that has not been imported, each read in the serif and in the sans at three sizes; and the body class that `walk` reports, against a count made in the test.
  The test lays out the book with a chapter that has not been imported twice: with `--body-after` one character above the text that the book has imported, where the class is undetermined, and with exactly that much, where the class is known.
- Words broken with a hyphenation table, where a line that ends inside a word is as wide as its letters plus the face's hyphen.
  The tool breaks words in the book's own English, and in English written as another country's English or by its three-letter code, and does not break them in German or in Middle English, which the table is not for.
- With `--image`, a page of plain paragraphs drawn for the X4 at two margins and for the X3, T5, A4, and A4 Lite, and read back from the PNG with Python's `zlib`.
  The test checks that the image is as large as the device's panel.
  It checks that there is a glyph for each character of the page's lines and for each hyphen, in the order of the text, each named as that character in the text's face and inside the margin.
  It checks that there is ink only in glyphs' boxes, and in every one of them; that the same character looks the same wherever it stands; and that the printed checksum is that of the image's pixels.
  It also checks that the tool rejects `--image` without `--fonts`, with `--width`, for a device the desktop does not simulate, and with `walk`.

`tools/check-books.py` runs `walk` over chapters imported from real books: the first short ones of each book, or every one with `--walk-all` ([Real books](real-books.md)).
