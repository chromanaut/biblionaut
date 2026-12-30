# Drawn pages and screens

`tools/check-drawn-pages.py` draws a few pages and the reader's own screens as a device draws them, and compares them with the baseline in `tests/drawn-pages/`.
Most of the pages come from books in `corpus/` ([Real books](real-books.md)), and one has a text that exists only for this check.
CTest runs the script as `e2e.DrawnPages`.
A change that draws any of them differently therefore fails the tests until you rewrite the baseline, and the baseline's diff shows reviewers what moved.

A page differs if one of its lines, a glyph's position, face, or character, or any pixel differs.
A screen also differs if an area for taps moves, or if a tap there does something else.

## How the script draws

`bn-pages --image` draws the pages ([Drawing a page](pages.md#drawing-a-page)), and `bn-pages screen` the screens ([Drawing a screen](pages.md#drawing-a-screen)).
The tool uses the firmware's own code for this: the pager, the page drawer, the glyph panel, the picture maker, and the menu drawer.
It hyphenates with the built-in table for American English.

The script runs `bn-font` to build two fonts images, one for the pages and one for the screens, from the fonts that the build downloads for its tests ([Fonts](fonts.md)).
Some of their faces differ from a device's.
For example, the pages have Noto Sans as the regular serif, and the screens have Courier Prime Bold as the bold sans, because the tests' fonts include no bold sans.

Every build that CI makes draws the same pixels, because the pager, the page drawer, the picture maker, and FreeType calculate in whole numbers or in fixed point.

## The pages

The pages use size 30, except `alice-last-page`, which uses the smallest size, 22.
`PAGES` in the script has the exact arguments.

| Page | Source | Device, margin, lines | Features |
|---|---|---|---|
| `rackham-picture` | *Alice's Adventures in Wonderland*, illustrated by Arthur Rackham: the first page of chapter I | X4, 8, ragged | A picture used as a drop cap, a heading, italic, and hyphenated words |
| `kafka-dropped-capital` | *Die Verwandlung*: the first page of part I | X4, 8, justified | A drop cap beside two lines, filled from its outline, and German text |
| `hamlet-persons` | *Hamlet*: the first page of the dramatis personae | X4, 8, ragged | Centered lines in italic |
| `hamlet-table` | *Hamlet*: a page of act I, scene I | X4, 8, ragged | The rows of a table, with their cells side by side |
| `pushkin-x3` | *Красавице, которая нюхала табак*: the first page | X3, 24, justified | Cyrillic in a heading, and a line under a link |
| `austen-title-page` | *Pride and Prejudice*: the title page | X4, 8, ragged | A drawing that is too large to render in memory whole, without the text that the book positions off the page |
| `alice-last-page` | *Alice's Adventures in Wonderland*: the last page of chapter I | X4, 8, ragged | A page laid out backward from the end of its chapter |
| `marks` | `tests/drawn-pages/marks.xhtml` | X4, 8, justified | Combining marks that [the line placer](line-placer.md) positions: above, below, and through a letter, two on one letter, one over two letters, one on a ligature, on [drop caps](face-setting.md#drop-caps), and in italic |

`marks` has its own text because the books in `corpus/` contain few combining marks.

The pages have no [header and footer](page-chrome.md), because `bn-pages` leaves them out.
The baseline therefore does not show where the viewer breaks pages when it shows a header and a footer.
The screen `page-chrome` shows the header and the footer themselves.

## The screens

[Drawing a screen](pages.md#drawing-a-screen) describes each screen.
The script draws the first thirteen, and some of the others, on each of five devices:

- the X4 and the X3, which have a row of buttons below the page, so a strip at the foot of a screen names what each button does;
- the T5, the A4, and the Metalio E-Ink 4, which have a touch panel, so the screens have Back, a foot to tap, and buttons beside a slider.

The A4's page has rounded corners.
The A4 Lite has the same page as the A4, so the script does not draw on it.
For these screens, the X3's margin is 24, and the margin of the others is 8.
At a margin of 8, the drawer leaves more space than that beside a row, so only the X3's screens show that a wider margin moves the rows.

| Screen | Device, size | Content |
|---|---|---|
| `list-first` | Each, 30 | The first of two pages: no Back, the first row marked, and a foot with only Next |
| `list-middle` | Each, 30 | Back, a title that is cut short, rows of several kinds, and a foot with Previous and Next |
| `list-full` | Each, 30 | Rows of two lines down to the lower corners of the page, with no foot and no mark |
| `list-last` | Each, 30 | A list with one more row, which needs a second page: the last row marked, and a foot with only Previous |
| `list-group` | Each, 30 | The second page of a list in groups, which repeats the heading of the group, white on black, over the marked first row |
| `tabs-list` | Each, 30 | The first of three tabs, a title bar with a detail, headings, one of them with a detail that a tap acts on, and a foot |
| `tabs-only` | Each, 30 | The last tab, with a name that is cut short, no title bar, and a heading over the marked first row |
| `controls` | Each, 30, justified | Sliders at their least, between, and at their most, an option, the mark, and a sample of text |
| `note` | Each, 38 | A title and a text that each need several lines |
| `page-chrome` | Each, 30 | The header and the footer, with a chapter's title that is cut short |
| `sleep-caption` | Each, 30 | Centered text at the foot of the page, in one line or two |
| `sleep-band` | Each, 22 | The band over a page, without the battery level and the text that the band covers |
| `battery-band` | Each, 38 | A band with a longer text |
| `list-long` | X4 and X3, 30 | The second page of a list in which a held button skips pages, which the foot states |
| `menu` | X4 and T5, 30, ragged | The menu's top list: with Library in a row on the X4, and in the title bar on the T5 |
| `menu-statistics`, `menu-reset`, `menu-lifetime` | X4, 30, ragged | Pages of statistics that need no clock |
| `menu-contents` | X4, 30 | Nested entries, and the current entry |
| `menu-text` | X4, 30, justified | The Text page: its options, its sliders, and its sample |
| `menu-clock` | X3, 30 | The date and time editor |
| `menu-daily`, `menu-history`, `menu-streaks` | X3, 30, ragged | Pages of statistics that need a clock, with bars for the daily goal on the first two |
| `menu-license` | Each, 30 | Prose: the first page of a license text, whose lines depend on the size of the page |
| `menu-license-last` | X4, 30 | The last page of that text, which the text does not fill |
| `menu-end` | Each, 30 | The end of a book, with a title of several lines |
| `menu-books-tabs` | X4, 34 | The library with the mark on its tabs, and the buttons' hints for that case |
| `menu-no-books` | Each, 34 | A note under tabs, with its action: a label over a button, or a row to tap |
| `menu-library-stats` | X4 and T5, 30 | Totals for the lifetime and the session, and daily reading on the T5, which has a clock |
| `menu-settings` | Each, 34 | The settings beside the library, with the rows that each device has |
| `menu-books` | Each, 34 | The library: the open book with its cover, its chapter, and its bar, and books in other states, with a cover, an empty frame, or neither |
| `menu-light` | T5, 30 | One slider, with no mark |

The first fourteen screens have made-up content, chosen to show many parts of the [menu drawer](menus.md#drawing-a-menu) in several states.
They do not show everything that it draws.
For example, only the other screens show prose (`menu-license`), a row with a third line, a bar, or a picture (`menu-books`), the action of a note (`menu-no-books`), and the mark on the tabs (`menu-books-tabs`).

## Adding a page or a screen

The script lists the pages in `PAGES`, the devices in `DEVICES`, and the screens in `SCREENS`.
If you add a part to the menu drawer, or a state to a part, show it on one of the first thirteen screens, or on a new screen that the script draws on each device.
Otherwise, add a page or a screen only for something that none of the others shows.
`--rewrite` then writes its file, and removes the file of a page or a screen that the script no longer lists.

## The baseline

`tests/drawn-pages/` has a file for each page, and a file for each screen on each device, such as `screen-note-x4.txt`.

The first line of a page's file states the source of the page and the arguments of `bn-pages`.
The source is the path of the book under `corpus/`, or the name of a chapter in `tests/drawn-pages/` from which the script makes a book.
The other lines are the output of `bn-pages`: the page, its lines, the image with the checksum of its pixels, and each glyph or rectangle of ink.
This is an excerpt of the page with a drop cap, which is a [bitmap](page-pictures.md#boxes-and-bitmaps):

```
gutenberg/pg22367-images-3.epub: page 1 block 16 --device x4 --margin 8 --justify justified --size 30
page chapter 1 from 16+0 to 17+300 lines 12 height 767 down
16 0 2 92 52 196 sl |I.
17 0 22 1288 41 68 k2 |ALS Gregor Samsa eines
...
image kafka-dropped-capital.png: 480x800, x4, margin 8, 4 levels: glyphs 254, pictures 0 of 0, checksum 97e1d14d
glyph 229 217 11 27 serif regular 38 U+0049
glyph 243 238 6 6 serif regular 38 U+002E
glyph 8 334 56 63 bitmap
...
```

A screen's file has the arguments, and then the output of `bn-pages screen --parts`: the image, each piece of text and each rectangle from the top of the page down, and each area where a tap does something.
The file has areas only if the device has a touch panel, and only for the made-up lists, the page of controls, and the library with its tabs.
So if a part moves, the diff has one line for each piece that moved.
If only a glyph inside a piece of text moved, only the checksum differs.
To find the glyph, draw the screen with `--glyphs` before and after the change.

The baseline holds no images, because git cannot merge them.
The lines show what moved, and the checksum detects a change that the lines do not show.

## When a page differs

The run prints the lines that differ, at most `MOST_SHOWN` for each page, and exits with 1.
It saves the image of the page and the output of `bn-pages` in the folder `differing` in its work folder.
This is the output for a baseline in which someone changed a checksum and a position by hand:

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

The saved image shows the page as your change draws it.
To see the page without your change, run the code of the base commit.

Explain or fix each page that should not have changed.
Then rewrite the baseline in the same change.
If two changes conflict in a file of the baseline, merge the code of both, and rewrite the baseline.

If the tests fail in CI, the job uploads the pages that differ as an artifact named `drawn-pages-`, followed by the system and the preset.
Download it from the page of the run, or with `gh run download`.

## Running it

```
tools/check-drawn-pages.py
tools/check-drawn-pages.py --rewrite
tools/check-drawn-pages.py --tools build/host --work drawn
```

The script uses the tools, the tests' fonts, and the hyphenation table from `build/host-release` if `bn-pages` is there, and otherwise from `build/host`.
`--tools` names another build, and `--pages`, `--bundle`, `--font`, `--noto`, `--courier`, and `--table` each name one of those things.
The script works in a temporary folder, which it deletes if every page matches, or in the folder that `--work` names.
It deletes everything in that folder first.

## README previews

The [README](../README.md) shows the first page of chapter I of *Alice’s Adventures in Wonderland*, from the [edition that Arthur Rackham illustrated](../corpus/README.md#from-project-gutenberg), and the Text page of the book viewer’s menu.
Both images use the X4 dimensions and the default Noto preset.
The page has no header and footer, because `bn-pages` leaves them out.

To make the images again, run these commands from the root of the repository:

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
No test compares them.
