# A chapter in pages

`bn-pages` (`tools/pages`) lays out a chapter of a book in pages on the desktop, and prints the pages as text.
It reads the book's [bundle](bundle.md), the file that the importer writes.
It can also write a PNG of a page as a device shows it, or of one of the firmware's screens, such as a list of the menu.

The tool runs the firmware's own code:

- the [segment reader](segment.md), which reads the chapter's blocks;
- the [paragraph setter](paragraph-setter.md), which breaks each block into lines;
- the [page chooser](page-chooser.md), which chooses where a page begins and ends;
- the [chapter pager](chapter-pager.md), which calls the other three.

It therefore tests the segment format, the segment reader, and the layout together, and shows how many pages a book has in real fonts.
The tool adds two things:

- It measures the blocks.
  By default, it uses simple made-up rules and no fonts ([Measuring without fonts](#measuring-without-fonts)).
  With `--fonts`, it uses the firmware's rules ([The face setting](face-setting.md)) and the faces of a fonts image ([Fonts](fonts.md)).
- It reads the text of each line, which the pager does not return.
  To find that text, it lays out each block of the page separately.
  The command fails if a line of the page differs from the same line of its block in width, height, space above, or flags.

## Running it

```
./build/host/tools/pages/bn-pages page book.bundle 0 start
./build/host/tools/pages/bn-pages forward book.bundle 0 1 62
./build/host/tools/pages/bn-pages walk book.bundle --pages
./build/host/tools/pages/bn-pages walk book.bundle --fonts build/host/fonts/fonts.bnfn --face sans --size 26
./build/host/tools/pages/bn-pages page book.bundle 2 start --fonts build/host/fonts/fonts.bnfn --image page.png
```

Run `bn-pages` without arguments to print every command and option.

| Command | Output |
|---|---|
| `page` | The page that the viewer shows when it opens the chapter at a place |
| `forward` | The page that begins with the line at a place |
| `back` | The page above the line at a place, or the chapter's last page |
| `contents` | The page that an entry of the table of contents leads to |
| `lines` | Every line of the chapter's blocks, without pages |
| `walk` | Totals for a chapter or a book, after testing its pages ([Testing the pages of a book](#testing-the-pages-of-a-book)) |
| `figures` | The figures of the pages check ([Comparing with the pages check](#comparing-with-the-pages-check)) |
| `glyphs` | The glyphs on each page ([Counting a book's glyphs](#counting-a-books-glyphs)) |

`screen` draws one of the firmware's screens ([Drawing a screen](#drawing-a-screen)).

A place is a block of the chapter and a number of characters into that block.
`page` also accepts a count of the chapter's characters, an id, and a position in the source document, which is the form of a saved place.

The page chooser can reach a page in three ways, and each has a command:

- `forward` fills a page **down** from a line.
- `back` fills a page **up** to a line.
  If the page reaches a line that starts a page, such as the chapter's first, the tool prints the page filled down from there instead.
  Above a chapter's first line, `back` prints the last page of the nearest earlier chapter that has pages.
- `page` **enters** the chapter at a place.
  The page begins with the line at the place, or a little above it if that line is kept with the previous lines.

`--width` sets the width of the page's text in quarters of a pixel, and `--height` sets its height in pixels.
By default, a page holds at most as many lines as in the book viewer (`PageFinder::kMostLines`, [Limits](limits.md#pages-and-the-menu)), and `--most-lines` sets another limit.
Each line of each table cell counts.
If more lines would fit, the page ends early, and the tool prints `cut-short`.

`--table` names a hyphenation table, which `bn-hyphen pack` writes.
Without a table, the tool breaks no words.
With a table, it breaks only words in the table's language ([Choosing a table by language](hyphenation.md#choosing-a-table-by-language)).

`--default-language` is the language of a book that declares none, and is the table's language by default.

The defaults of the options that need `--fonts` are the application's, except that `--justify` is `book` here and `ragged` in the book viewer.
[A book's spacing on a small page](face-setting.md#a-books-spacing-on-a-small-page) explains `--spacing`, and [The cost of a hyphen](face-setting.md#the-cost-of-a-hyphen) explains `--hyphens`.

## Reading the output

This is the first page of a short chapter, on a page 250 pixels wide and 120 pixels high (`--width 1000 --height 120`, as in all the examples without fonts):

```
page chapter 0 from 0+0 to 1+127 lines 5 height 112 down
0 0 18 618 20 0 sl |The Second Chapter
1 0 31 908 20 12 k |It was a bright cold day in the
1 32 65 990 20 0 k |middle of the month, and the road
1 66 98 954 20 0 - |ran on between the fields as far
1 99 126 872 20 0 - |as anyone could see. Nobody
```

The first line has the chapter, and the places where the page begins and ends: a block and a character in it, or `end`.
The number of lines, the height that they fill, and the direction in which the chooser filled the page follow.
Each of the other lines describes a line of the page:

- its block, its first character in the block, and the character after its last;
- its width, in quarters of a pixel;
- its height and the space above it, in pixels;
- its flags, or `-` if it has none:
  - `k`: kept with the previous line;
  - `s`: starts a page;
  - `h`: ends with a hyphen that the setter added;
  - `l`: the last line of its paragraph, or a line before a forced break;
  - a number: how many lines beside a drop cap remain, including this one;
  - `r`: in the same table row as the previous line;
  - `p`: an inline picture on a line of its own;
- `cell` and `left+width`, in quarters of a pixel, in a table row that the pager laid out side by side: where the block's lines begin, and how wide they can be;
- `indent` and a width in quarters of a pixel, for a line that begins with spaces in a block that keeps its white space as written;
- its text, after a bar.
  A control character or a backslash prints as `\xNN`, and a picture as `\x1A`.

This page has a table of two rows and three columns:

```
page chapter 0 from 2+0 to end lines 9 height 100 down
2 0 4 170 20 0 l cell 0+312 |Town
3 0 6 224 20 0 lr cell 344+288 |Leaves
...
5 0 6 234 20 0 - cell 0+312 |Marlow
5 7 13 180 20 0 r cell 0+312 |on the
...
```

`lines` prints each block before its lines: its number, kind, level, and length, the number of characters before it in the chapter, and its number of lines.
If the block is the first of a list item, `marker` is the item's marker as text ([A list's marker](face-setting.md#a-lists-marker)).
If the block also begins enclosing items, each `outer` is the marker of one of them, from the innermost:

```
block 4 kind 3 level 0 characters 9 before 57 lines 1 marker 1.
4 0 9 332 20 16 l |Numbered,
block 5 kind 3 level 0 characters 23 before 66 lines 1 marker a. outer 2.
5 0 23 630 20 0 l |and lettered inside it.
```

## Testing the pages of a book

`walk` tests the three ways of reaching a page against each other, in one chapter or in every imported chapter:

1. It fills every page down from the chapter's first line.
   Together, the pages must contain each line of the chapter exactly once.
2. It fills the page above each of those pages except the first, and the page above the chapter's end.
   The result must end where the page below it begins, or be one of the pages from step 1.
   If it ends there, it must contain the whole page from step 1 that ends there, unless that page begins with a line that is kept with the previous line.
3. It enters the chapter at many of its lines.
   The page must contain the line, and begin with it if a page can begin there.
   For a line of a table row laid out side by side, the page must contain the row's first line, and begin with it if a page can begin there.

`--pages` also prints where each page begins:

```
page chapter 0 from 0+0 lines 5 height 112
page chapter 0 from 1+127 lines 6 height 120
page chapter 0 from 3+0 lines 4 height 96
drop caps laid out 0, of 0 blocks whose records state that they begin with one
chapters 1, pages 3, lines 15, blocks 5, characters 359
pages above a page 3, and places entered at 9: all agree with the pages
checksum of where the pages begin 9388bb52
```

If a test fails, or the tool cannot read the chapter, `walk` prints the reason and exits with status 1.

With `--fonts`, `walk` and `figures` print the reading face before their totals, with its size and the book's body class, which is the kind of face that most of its text is in.
Three counters of the [face setting](face-setting.md) follow.
The first counts how often the setting assigned one of its style numbers to a face.
The other two count the runs that it set in their block's own face, because every number was in use or because memory had no room for the run's face:

```
set in the serif at 30 px, the book's body serif: the setting assigned a number a face 7 times,
and set 0 runs in their block's own face with every number in use, 0 with no room to hold their face
```

## Comparing with the pages check

`figures` lays out every imported chapter in the three ways of the [pages check](pages-check.md), which runs on a device:

- **down**: each page begins where the previous page ended;
- **up**: from the chapter's end, each page is the one above the previous page;
- **entered**: the tool enters the chapter at the first line of each page that **down** found.

For each way, it prints the number of pages and lines, and a checksum of the pages (`layout/page_digest.h`):

```
chapters 1 of 3, blocks 5, characters 359
down: pages 3, lines 15, checksum d9f35f96
up: pages 3, lines 16, checksum 4a47ce2a
entered: pages 3, lines 15, checksum d9f35f96
```

The check logs the same figures for the same bundle if you give `figures` the table that is built into the firmware.
Like the check, and unlike the other commands, `figures` does not limit the number of lines on a page.

## Measuring without fonts

Without `--fonts`, the tool measures blocks with `layout::MadeUpSetting` and text with `layout::MadeUpFace`.
The pages check uses the same two classes, so it needs no fonts.
The rules are simple enough for a test to calculate them independently:

- **Units.**
  Widths are in quarters of a pixel, and heights are in pixels.
  The reader's text size is 16 pixels, and the page's text is 440 pixels wide and 760 pixels high by default.
- **Lengths.**
  A length is the sum of a multiple of the reader's text size, a number of pixels, and a percentage of the page's width.
  The setting truncates each of the three to a quarter of a pixel.
- **Margins, indents, spaces, and line heights.**
  The setting limits and centers them with the functions that `FaceSetting` also uses (`layout/block_setting.h`).
- **The default line height** is 1.25 times the block's text size.
  It also applies to `line-height: normal`.
- **A picture that is a block, or a large inline picture on a line of its own,** has a line as high as the picture at its own size.
  The setting scales the picture down if it is wider than the page, and limits the line to the page's height.
  If the chapter does not record the picture's own size, the line has the height that the book declares, or else 100 pixels.
- **Any other inline picture** has the size that the book gives it.
  It is at most as high as a line, and at most as wide as the narrower of the block's first line and its other lines.
  In a table cell, the limit is the cell's width less the indent.
  In a block with a drop cap, the limit is the width of the lines beside it.
- **A drop cap** is beside two lines, or three if it is more than four times the size of the block's text.
  Its width is that of its characters in the made-up face, times the number of lines.
  If the drop cap is a picture, it is as high as the lines beside it, and its width is in proportion.
  The lines beside it are narrower by its width plus 16 quarters, and the first line has no indent.
  The setting leaves a large first letter in its line if it is less than 1.8 times the size of the block's text.
  It does the same if a line beside the letter would be narrower than a tenth of the page.
- **Styles.**
  A run's style is 1 for bold, 2 for italic, and 3 for both.
- **Hyphens** cost nothing, and the setter never breaks a heading's words.
- **Table columns** are 32 quarters apart and at least a tenth of the page wide, but `ShareColumns()` can halve both if a table's words do not fit ([The widths of the columns](chapter-pager.md#the-widths-of-the-columns)).
  Every character counts as the average width of the letters `etaoinshrdlu`.
- **Letter spacing** has no effect.

[The chapter pager](chapter-pager.md) decides which lines to keep together and how to lay out a table row, with fonts and without.

## Drawing a page

With `--image FILE`, `page`, `forward`, `back`, and `contents` also draw the page that they print, and write it to FILE as a PNG.
The page drawer ([The page drawer](page-drawer.md)) and the glyph panel ([The glyph panel](glyph-panel.md)) draw it, as in the book viewer.
The image therefore needs `--fonts`.

`--device` selects one of the [simulated devices](panel-and-buttons.md#desktop-simulation), and the page is as large as that device's panel in the orientation for reading:

| Device | Page, in pixels |
|---|---|
| `x4` (the default), `metalio4` | 480 by 800 |
| `x3` | 528 by 792 |
| `t5` | 540 by 960 |
| `a4`, `a4lite` | 552 by 768 |

`--margin` sets the space around the text.
The default is the application's, and the tool limits the margin to a quarter of the panel's narrower side, as the viewer does.
The panel and the margin determine the width and the height of the page's text, and the book viewer's limit on lines applies, so the tool rejects `--width`, `--height`, and `--most-lines`.

The image omits the lines above and below the text.
The text uses that space, as in a viewer that hides the lines (`BN_BOOK_CHROME=off` on the desktop).
The viewer's usual pages are therefore shorter ([The lines above and below a page](page-chrome.md#the-room-for-the-lines)).

The tool makes the page's pictures from the book's EPUB, which must be beside the bundle, with the same name and the extension `.epub` ([Page pictures](page-pictures.md)).
It caches them in `.biblionaut/pictures` in the bundle's folder.
If the tool cannot make a picture, it leaves the picture out, as a device does, and prints why.

This is the output for the first page of a chapter of *Alice's Adventures in Wonderland*, drawn with `--justify ragged` and `--glyphs`.
The last lines are for a page of another book, whose EPUB is missing:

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

The `image` line has the number of gray levels of the device's panel, the number of glyphs placed, and how many of the page's pictures the image shows.
Its checksum is the CRC-32 of the pixels, row by row, with a byte for each pixel's level, from 0 for black to 3 for white.
A `left out:` line follows if the drawing had no room for some glyphs, drop caps, markers, or pictures.

With `--glyphs`, the tool prints a line for each item placed: its left edge, top edge, width, and height, and its name.
A glyph's name is the role, style, and size of its face, and then one of these:

- `U+` and the character that the face draws with the glyph;
- `#` and the glyph's number in the face, if no character of the Basic Multilingual Plane has the glyph, as for some ligatures.

Other items have these names:

- `bitmap`: a [bitmap](page-pictures.md#boxes-and-bitmaps) in the page's memory, such as a drop cap, a list's marker, or a small inline picture;
- `ink` and a level from 1 (light gray) to 3 (black): a rectangle, such as a rule or the line under a link;
- `inverted`: a rectangle that inverts the pixels under it;
- `stored`: a glyph from a separate glyph source, which no desktop tool installs.

The glyph panel splits a large rectangle into pieces, and each piece has its own line.

## Counting a book's glyphs

`bn-pages glyphs BUNDLE --fonts IMAGE` draws every page of every imported chapter, in the book's order, and counts the glyphs.
Use it to estimate how many glyphs a device must draw at each page, and how many bytes of bitmaps a book needs ([Drawing glyphs from font files on a device](render-check.md)).
It accepts the options of a drawn page, and writes no image.

```
$ bn-pages glyphs alice.bundle --fonts fonts.bnfn --table american_english.bnhy --device x4
face 0: role 0 style 0 size 22 glyphs 2063
...
page 2 0: lines 12 placed 274 distinct 49 bitmaps 0 left-out 0 new: 4.41.189.72 4.49.142.80 4.53.149.84 ...
...
```

The `face` lines list the image's faces.
The roles are 0 for serif, 1 for sans, 2 for mono, 3 for fallback, and 4 for the firmware's screens.

Each `page` line has the chapter, the page's number in the chapter, its lines, the glyphs placed, and how many different glyphs those are.
`bitmaps` counts the bitmaps placed, and `left-out` counts the glyphs for which the panel had no room.
After `new:` is each glyph that no earlier page placed: its face, its number in the face, the size of its bitmap in bytes, and its character, or 0 if no character has the glyph.

`--store FILE` also looks up every glyph placed in a glyph store, stores those that are missing, and prints what that cost ([The glyph store](glyph-store.md#reading-a-book-through-a-store)).
Give it a new path, or the file of an earlier run.
Different fonts images can share a store, because a glyph's key includes a checksum of the image.

## Drawing a screen

`bn-pages screen NAME --fonts IMAGE --image FILE` draws one of the firmware's screens as a PNG, and needs no bundle.
The firmware's own code draws the screen, and `tools/pages/screen_image.cpp` supplies sample contents.
The mark is the outline of the item that Select acts on ([Menus](menus.md)).

| Screen | Content |
|---|---|
| `menu`, `menu-contents` | The top list of the [book viewer's menu](book-menu.md), and a table of contents with nested entries |
| `menu-text` | The Text page with its sample paragraph |
| `menu-books`, `menu-books-tabs` | The [library](screens.md#the-library), with the mark on the open book or on the [tabs](screens.md#the-tabs) |
| `menu-no-books` | The library on a card without books |
| `menu-library-stats` | [Library statistics](screens.md#library-statistics), with daily reading on a device that has a clock |
| `menu-settings` | The [settings beside the library](screens.md#the-settings-beside-the-library) |
| `menu-clock` | The [date and time editor](wall-clock.md#setting-the-clock), on a device that has a clock |
| `menu-statistics`, `menu-lifetime` | The first and the last page of the [reading statistics](reading-stats.md) |
| `menu-reset` | The confirmation before clearing all reading history |
| `menu-daily`, `menu-streaks` | The first and the last page of [daily reading](book-menu.md#daily-reading) |
| `menu-history` | The reading of the last 30 days |
| `menu-about` | The About list, with the tool's own version |
| `menu-license`, `menu-license-last` | The first and the last page of a [license text](about.md#license-texts) |
| `menu-end` | The [end of a book](book-menu.md#the-end-of-a-book) with a long title |
| `menu-light` | The front light's page, on a device that has one |
| `list-first` | The first page of a made-up [list](menus.md), with plain rows |
| `list-middle` | A page in the middle of a list, with values, switches, second lines, nested rows, and labels that are too long |
| `list-full`, `list-last` | A list that fills its only page, and the last page of a list with one row more |
| `list-group` | A page that begins inside a group of rows and repeats its heading |
| `list-long` | The second page of a list in which a [held button](menus.md#skipping-pages) skips pages |
| `tabs-list`, `tabs-only` | Lists with headings under tabs, with a title bar and without one |
| `controls` | Three sliders, an option, and a sample of text ([Controls](controls.md)) |
| `note` | A note with a title and a text of several lines each |
| `page-chrome` | The lines above and below a page, without the page's text |
| `sleep-caption`, `sleep-band` | The line under a cover, and the band over a page, while the device sleeps |
| `battery-band` | The band over a page when the battery is empty |

No made-up list has a row with a third line, a bar, or a picture: `menu-books` shows those.
If you give an unknown name, the tool lists the screens.

The options of a drawn page apply here too.
`--justify` and `--table` affect the sample of text, and the menu shows the alignment that `--justify` selects.
On a device with a row of buttons, such as the X4, the menus, the lists, and `controls` label the buttons at their foot.
On a device with a touch panel, such as the T5, the title bar has Back, and the menu has no mark.
The made-up lists show the mark on every device, except `list-full`.

The `image` and `glyph` lines have the same form as for a page, but without the count of pictures.
`--parts` describes the screen by its parts, from the top down:

```
image controls.png: 540x960, t5, margin 8, 4 levels: glyphs 417, checksum 14ea89a3
text 24 41 165 sans bold 30 |Controls
area 458 45 517 47 ink 3
...
tap 270 0 540 67 back
...
```

- `text` is a run of glyphs in one face on one baseline: its left edge, its baseline, its right edge, its face, and its characters.
  A glyph without a character is `[#N]`, with its number in the face.
- `area` is any other item, with the pieces of a rectangle joined: its left, top, right, and bottom edges, and its name.
- `tap` is an area where a tap has an effect: its edges, and the effect.
  The tool calls the firmware's code for a tap on every pixel, and joins the pixels with the same effect.
  Only a device with a touch panel has these lines, and only for the made-up lists, the library and its tabs, and `controls`.
  The book viewer's menu does not report where its parts are.

The right and bottom edges are the first pixels outside the part.

## Tests

- `e2e.PagesTool` (`tests/e2e/pages_tool.py`) lays out generated chapters by the made-up rules, and compares the lines and pages with an independent calculation in Python.
- `e2e.PagesInFaces` (`tests/e2e/pages_in_faces.py`) does the same with `--fonts`, in an image that `bn-font` builds from three real fonts.
  It also reads the PNG of a page, and compares the glyphs with the page's text.
- `e2e.DrawnPages` compares pages of the books in `corpus/`, and most of the screens, with a baseline ([Drawn pages and screens](drawn-pages.md)).
- `tools/check-books.py` runs `walk` over chapters of real books ([Real books](real-books.md)).
