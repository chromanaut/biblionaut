# Drawn pages and screens

`tools/check-drawn-pages.py` draws a handful of pages of the books in `corpus/` ([Real books](real-books.md)) the way the book viewer draws them on a device, with `bn-pages --image` ([A chapter in pages](pages.md), Drawing a page).
It also draws a page of `tests/drawn-pages/marks.xhtml`, a text written for this check, because few of those books contain combining marks.
With `bn-pages screen`, it draws the reader's own screens, such as the lists of its menu ([Drawing a screen](pages.md#drawing-a-screen)).
`bn-pages` leaves out the lines above and below a page's text, so the baseline does not cover where the viewer breaks pages with them; those lines are one of the screens.
It compares what `bn-pages` reports about each page and screen with a baseline kept in the repository, `tests/drawn-pages/`.
CTest runs it as `e2e.DrawnPages`, so a change that draws any of them differently fails the tests until it rewrites the baseline.
Drawing a page differently means changing its lines, a glyph's position, face, or character, or any pixel.
For a screen, it also means changing where a tap does something, or what the tap does.
Reviewers then read the baseline's diff.

## What it does

- **The device's own code draws the pages.**
  `bn-pages` lays out a page with the firmware's pager and draws it with the book viewer's page drawer and glyph panel, and the viewer's own picture maker makes the page's pictures from the book's EPUB ([The book viewer](book-viewer.md)).
- **`bn-pages` draws the pages in a fonts image of the fonts that the build downloads for its tests**, and the script runs `bn-font` to build that image on each run ([Fonts](fonts.md)).
  The image holds Noto Sans as the serif's regular, Noto Serif Italic as its italic, and Courier Prime's regular and bold as the monospace, at the five sizes of the ladder (`presets/ladder.preset`), with the capitals' outlines.
  The build downloads the presets' fonts only when it makes a preset's image, and the tests do not need them.
  The tests' fonts have no regular serif, so Noto Sans stands in for one.
  A second image, for the screens, holds Noto Sans and Courier Prime's bold as the sans's regular and bold, and Noto Serif Italic as the sans's italic and the serif's regular, so that a screen's bold and italic text, and text in the reader's typeface, stand out in the baseline.
- **The firmware's built-in table for American English breaks words.**
- **The pages are the same in every build that CI makes**: the debug build with sanitizers, the optimized build, GCC's on Linux, and MSVC's on Windows.
  The pager lays out a page in whole quarter pixels, the page drawer draws it on whole pixels, and the picture maker makes its pictures in fixed point.
  FreeType draws a glyph in fixed point.
  The font builder's floating-point arithmetic consists of a product, a quotient, and a rounding, which come out the same everywhere.

The pages:

| Page | Book and page | Drawn with | Purpose |
|---|---|---|---|
| `rackham-picture` | *Alice's Adventures in Wonderland*, illustrated by Arthur Rackham: chapter I, its first page | X4, margin 8, ragged, size 30 | A picture that is a drop cap, a heading, italic, and words broken at a line's end |
| `kafka-dropped-capital` | *Die Verwandlung*: part I, its first page | X4, margin 8, justified, size 30 | A drop cap beside two lines, filled from its outline; German, in justified lines |
| `hamlet-persons` | *Hamlet*: the dramatis personae, its first page | X4, margin 8, ragged, size 30 | Centered lines in italic |
| `hamlet-table` | *Hamlet*: act I, a page of its first scene | X4, margin 8, ragged, size 30 | A table's rows, with their cells laid out side by side |
| `pushkin-x3` | *Красавице, которая нюхала табак*: the book's first page | X3, margin 24, justified, size 30 | Cyrillic in a heading, and a line under a link, on the X3's panel with a wider margin |
| `austen-title-page` | *Pride and Prejudice*: the title page | X4, margin 8, ragged, size 30 | The title and author in an SVG file, drawn once, with the off-page text hidden |
| `alice-last-page` | *Alice's Adventures in Wonderland*: chapter I, its last page, filled up from the chapter's end | X4, margin 8, ragged, size 22 | A page reached going backward, and the smallest size |
| `marks` | `tests/drawn-pages/marks.xhtml`: its one page | X4, margin 8, justified, size 30 | Combining marks that [the line placer](line-placer.md) positions: above, below, and through a letter, two marks on one letter, one mark over two letters, a mark on a ligature, and marks in italic |

The screens, whose names [Drawing a screen](pages.md#drawing-a-screen) explains:

| Screen | Drawn with | Purpose |
|---|---|---|
| `list-first` | Each device, size 30 | The first page of two: no Back, the first row marked, and a foot with only Next |
| `list-middle` | Each device, size 30 | Back, a title that is cut short, a row of every kind, and a foot with Previous and Next |
| `list-full` | Each device, size 30 | Rows of two lines down to the page's lower corners, with no foot and no mark |
| `list-last` | Each device, size 30 | One row more than that, and so a second page: room left below its rows, the last one marked, and a foot with only Previous |
| `list-group` | Each device, size 30 | The second page of a list in groups, which repeats the heading of the group it continues, white on black, over the marked first row |
| `tabs-list` | Each device, size 30 | The first of three tabs shown, a title bar with a detail, headings, one of them with a detail that a finger acts on, and a foot |
| `tabs-only` | Each device, size 30 | The last tab shown, with a name that is cut short, no title bar, and a heading over the marked first row |
| `controls` | Each device, size 30, justified | Sliders at their least, between, and at their most, an option, the mark, and a sample of text |
| `note` | Each device, size 38 | A title and a text that each take several lines |
| `page-chrome` | Each device, size 30 | The smallest size, and a title that ends with an ellipsis |
| `sleep-caption` | Each device, size 30 | Centered lines at the page's foot |
| `sleep-band` | Each device, size 22 | What the band leaves out of the page under it |
| `battery-band` | Each device, size 38 | A longer band text, at the largest size |
| `menu` | X4, size 30, ragged | The menu's top list |
| `menu-contents` | X4, size 30 | Nested entries, and the entry in force |
| `menu-text` | X4, size 30, justified | The Text page: its options, its sliders, and its sample |
| `menu-clock` | X3, margin 24, size 30 | The local date and time, the proposed setting, and the button hints |
| `menu-statistics` | X4, size 30, ragged | Session and book totals, estimated progress, speed, and time left |
| `menu-daily` | X3, size 30, ragged | A daily goal and seven days of reading |
| `menu-reset` | X4, size 30, ragged | Confirmation before clearing all reading history |
| `menu-history` | X3, size 30, ragged | The first page of the 30-day history, with totals and daily goal bars |
| `menu-streaks` | X3, size 30, ragged | Weekly totals and reading streaks |
| `menu-lifetime` | X4, size 30, ragged | Lifetime totals and the link to manage statistics |
| `menu-license` | Each device, size 30 | Prose: the first page of a license text, whose lines fill the room that the device has |
| `menu-license-last` | X4, size 30 | The last page of that text, which the text does not fill |
| `menu-end` | Each device, size 30 | The end of a book, with a title of several lines and two rows below it |
| `menu-books-tabs` | X4, size 34 | The library with the mark on its tabs, and what the buttons then do |
| `menu-no-books` | Each device, size 34 | A note under tabs, and what the reader can do about it: a hint over a button, or a row to tap |
| `menu-library-stats` | X4 and T5, size 30 | Lifetime and session totals on the X4 and daily goal progress on the T5 |
| `menu-settings` | Each device, size 34 | The settings beside the library, with the rows that each device has, About and no title bar |
| `menu-books` | Each device, size 34 | The library under its tabs: the open book with a white cover, its part, and its bar, and a book of every other kind, one with a cover and one with an empty frame |
| `menu-light` | T5, size 30 | One slider, with no mark |

The first thirteen screens show every part that the [menu drawer](menus.md#drawing-a-menu) draws, except prose (`menu-license`), a row's third line, bar, and picture (`menu-books`), and a note's action (`menu-no-books`).
"Each device" in the table means these five:

- the X4 and the X3, which have a row of buttons below the page, and so a strip that says what each button does;
- the T5, the A4, and the Metalio E-Ink 4, which have a touch panel, and so Back, a foot to tap, and buttons beside a slider.

The A4's page has rounded corners.
The X3's margin is 24, which is wider than the space that the drawer leaves beside a row at the others' margin, 8.
The A4 Lite's page is the A4's, so the script leaves it out.
The remaining screens show the book viewer's menu, the library, and its Settings and Stats tabs.

The script lists the pages in `PAGES`, each with its purpose, the devices in `DEVICES`, and the screens in `SCREENS`.
Add a new part, or a new state of a part, to one of the first thirteen screens, or to a new screen that the script draws on each device.
Otherwise, add a page or a screen only for something that none of the others draws.
`--rewrite` writes the new file, and removes the file of any page or screen that the script no longer lists.

## The baseline

`tests/drawn-pages/` has one file for each page, named after the page, and one for each screen on each device, named `screen-`, the screen's name, and the device.
The file's first line has the source of the page, and then the `bn-pages` arguments that select the page, the device, and the settings.
The source is the book's path under `corpus/`, or the name of the chapter in `tests/drawn-pages/` from which the script makes a book.
The rest of the file holds what `bn-pages` prints about the page:

- the page and its lines;
- the line that describes the resulting image, with the checksum of its pixels;
- a line for each glyph, with its position, its size, its face, and the character it stands for, and for each piece of a line or a block of ink.

A screen's file has the arguments that draw it on its first line, and then what `bn-pages screen` prints with `--parts` ([Drawing a screen](pages.md#drawing-a-screen)):

- the image's line, with the checksum of its pixels;
- a line for each piece of text and each rectangle, from the top of the page down, whatever order the drawer placed them in;
- a line for each area where a tap does something, for the made-up lists, the library, and the page of controls on a device with a touch panel.

So a change to the size or the place of a part shows in the diff as one line for each piece of text or rectangle that moved.
Where only one glyph inside a piece of text moved, only the checksum differs: draw the screen with `--glyphs` before and after the change to see which.

This sample shows the first lines of the page with a drop cap, then the image's line and the first glyphs: the heading's "I." and the drop cap, which is a [bitmap](page-pictures.md#boxes-and-bitmaps) that the page drawer fills from the letter's outline:

```
gutenberg/pg22367-images-3.epub: page 1 block 16 --device x4 --margin 8 --justify justified --size 30
page chapter 1 from 16+0 to 17+300 lines 12 height 767 down
16 0 2 92 52 196 sl |I.
17 0 22 1260 41 68 k2 |Als Gregor Samsa eines
...
image kafka-dropped-capital.png: 480x800, x4, margin 8, 4 levels: glyphs 254, pictures 0 of 0, checksum 8d97d0fe
glyph 229 217 11 27 serif regular 38 U+0049
glyph 243 238 6 6 serif regular 38 U+002E
glyph 8 334 56 63 bitmap
...
```

The baseline keeps the glyphs as text and the pixels only as a checksum.
An image in the repository would be a file that git cannot merge and that reviewers cannot read.
The lines show what moved, and the checksum shows that no pixel moved where nothing should have.

## When a page is drawn differently

The run prints each line of the page that differs, the baseline's line after `-` and what `bn-pages` prints now after `+`, up to 30 of a page's lines, and then how many more differ.
The run prints each removed line before the line that replaces it, so that it shows a glyph that moved at its old position and at its new one.
The run keeps the page's image and the output of `bn-pages` in a separate folder, `differing`, inside the folder it worked in, and exits with 1.
For a baseline in which someone changed a checksum and a glyph's position by hand:

```
hamlet-table: the page differs from the baseline (tests/drawn-pages/hamlet-table.txt): - marks a line of the baseline, + a line that bn-pages prints now.
@@ -20,1 +20,1 @@
-image hamlet-table.png: 480x800, x4, margin 8, 4 levels: glyphs 128, pictures 0 of 0, checksum d381ce80
+image hamlet-table.png: 480x800, x4, margin 8, 4 levels: glyphs 128, pictures 0 of 0, checksum d381ce8f
@@ -22,1 +22,1 @@
-glyph 1108 23 14 17 serif regular 30 U+0061
+glyph 108 23 14 17 serif regular 30 U+0061
Saved in /var/folders/8b/2jrz5tsj2wx9pp2k85_pgmw40000gn/T/bn-check-drawn-pages-llsb4l0u/differing: hamlet-table.png, the page as bn-pages draws it now, and hamlet-table.txt, what bn-pages printed.
If the change is meant to draw them this way, rewrite the baseline in the same change: tools/check-drawn-pages.py --rewrite
The pages are in /var/folders/8b/2jrz5tsj2wx9pp2k85_pgmw40000gn/T/bn-check-drawn-pages-llsb4l0u
```

A change that draws a page differently rewrites the baseline in the same change, with `tools/check-drawn-pages.py --rewrite`, and the baseline's diff shows reviewers what moved.
The kept image is the page as the change draws it; to see the page as it was, run the code from before the change.
The change must explain or fix any page that it draws differently where nothing should have changed.
When two changes both draw a page differently and conflict in its file, the one merged second combines the code of both and rewrites the baseline.

In CI, a job whose tests fail keeps the differing pages as an artifact of the run, named `drawn-pages-` followed by the system and the build's preset, which anyone can download from the run's page or with `gh run download`.

## Running it

```
tools/check-drawn-pages.py
tools/check-drawn-pages.py --rewrite
tools/check-drawn-pages.py --tools build/host --work drawn
```

It uses the tools, the fonts that the tests download, and the table for American English from `build/host-release` if `bn-pages` is built there, and otherwise from `build/host`.
`--tools` names another build, and `--pages`, `--bundle`, `--font`, `--noto`, `--courier`, and `--table` each name one of those things.
It creates the bundles, the fonts image, and the pages in a temporary folder, which it deletes if every page matches the baseline, or in the folder that `--work` names, which it empties first.
It draws four screens at a time.
In the debug build with sanitizers, a run takes about half a minute on an M-series Mac, most of it for the pages of the books, and in the optimized build a few seconds.

## README previews

The [README](../README.md) shows the first page of “Down the Rabbit-Hole” from Lewis Carroll’s *Alice’s Adventures in Wonderland* and the reader’s Text menu.
The [edition in the test corpus](../corpus/README.md#from-project-gutenberg) includes illustrations by Arthur Rackham.
Both images use the X4 dimensions and the default Noto preset.
The [page command](pages.md#drawing-a-page) omits the header and footer, and the [screen command](pages.md#drawing-a-screen) supplies sample text for the menu.

Run these commands from the repository root to reproduce the images with the default window configuration.

```sh
cmake --preset window
cmake --build build/window --target raster-fonts bn-bundle bn-pages
mkdir -p build/previews
cp corpus/gutenberg/pg28885-images-3.epub build/previews/Alice.epub
bundle=./build/window/tools/bundle/bn-bundle
pages=./build/window/tools/pages/bn-pages
fonts=build/window/fonts/fonts.bnfn
table=build/window/parts/third_party/hyph-en-us/american_english.bnhy
"$bundle" make build/previews/Alice.epub build/previews/Alice.bundle
"$bundle" import build/previews/Alice.epub build/previews/Alice.bundle 2
"$pages" page build/previews/Alice.bundle 2 start --fonts "$fonts" \
  --table "$table" --size 26 --justify justified --margin 16 --image build/previews/alice.png
"$pages" screen menu-text --fonts "$fonts" \
  --table "$table" --size 26 --justify justified --margin 16 --image build/previews/text.png
```

Compare the results in `build/previews/` with the files in [`docs/images/`](images/).
These examples are independent of the test baselines.
