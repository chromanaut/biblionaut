# Pages as a device draws them

`tools/check-drawn-pages.py` draws a handful of pages of the books in `corpus/` ([Real books](real-books.md)) as the book viewer draws them on a device, with `bn-pages --image` ([A chapter in pages](pages.md), Drawing a page), and sets what it says of each beside a baseline kept in the repository, `tests/drawn-pages/`.
CTest runs it as `e2e.DrawnPages`, so a change that draws any of those pages otherwise fails the tests until the baseline is written again: its lines, a glyph's place, face or character, or any pixel.
The baseline's diff is then what review reads.

## What it does

- **The pages are drawn by the device's own code.**
  `bn-pages` sets a page with the firmware's pager and draws it with the book viewer's page drawer and glyph panel, its pictures made from the book's EPUB by the viewer's own picture maker ([A book on the panel](book-viewer.md)).
- **In an image of the fonts the build downloads for its tests**, which the script has `bn-font` make each run ([Fonts](fonts.md)): Noto Sans as the serif's regular, Noto Serif Italic as its italic, and Courier Prime's regular and bold as the monospace, at the five sizes of the reader's ladder, with the capitals' outlines.
  The fonts of the presets are downloaded only for an image a build is asked to make, and the tests do without them; they have no regular serif, so Noto Sans stands for one.
- **Words are broken** by the table for American English that the firmware has built in.
- **The pages are the same in every build CI makes**: the debug build with sanitizers, the optimised build, GCC's on Linux and MSVC's on Windows.
  A page is set in whole quarters of a pixel and drawn on whole pixels, its pictures are made in fixed point, FreeType draws a glyph in fixed point, and what the font builder works out in floating point is a product, a quotient and a rounding, which come out the same everywhere.

The pages:

| Page | Book, and the page | Drawn | What it is there for |
|---|---|---|---|
| `rackham-picture` | *Alice's Adventures in Wonderland*, illustrated by Arthur Rackham: chapter I, its first page | X4, margin 8, ragged, size 30 | A picture, a heading, italic, and words broken at a line's end |
| `kafka-dropped-capital` | *Die Verwandlung*: part I, its first page | X4, margin 8, justified, size 30 | A capital dropped beside two lines and filled from its outline; German, in lines justified |
| `hamlet-persons` | *Hamlet*: the dramatis personae, its first page | X4, margin 8, ragged, size 30 | Lines centred, in italic |
| `hamlet-table` | *Hamlet*: act I, a page of its first scene | X4, margin 8, ragged, size 30 | A table's rows, their cells set side by side |
| `pushkin-x3` | *Красавице, которая нюхала табак*: the book's first page | X3, margin 24, justified, size 30 | Cyrillic in a heading, and a line under a link, on the X3's panel with a wider margin |
| `alice-last-page` | *Alice's Adventures in Wonderland*: chapter I, its last page, filled up from the chapter's end | X4, margin 8, ragged, size 22 | A page come to going back, and the smallest size |

The script lists them (`PAGES`), each with what it is there for.
A page is added for something drawn that none of the others has; `--rewrite` writes its file, and takes out the file of a page no longer listed.

## The baseline

`tests/drawn-pages/` has a file for each page, named for it.
Its first line says what the page is: the book's place under `corpus/`, and what `bn-pages` is given to come to the page and to draw it.
The rest is what `bn-pages` prints of the page: the page and its lines, the line that says what the image came to, with the checksum of its pixels, and a line for each glyph, where it is, how large, its face and the character it is.
The first lines of the page with a dropped capital, and the capital:

```
gutenberg/pg22367-images-3.epub: page 1 block 16 --device x4 --margin 8 --justify justified --size 30
page chapter 1 from 16+0 to 17+300 lines 12 height 767 down
16 0 2 92 52 196 sl |I.
17 0 22 1260 41 68 k2 |Als Gregor Samsa eines
...
image kafka-dropped-capital.png: 480x800, x4, margin 8, 4 levels: glyphs 254, pictures 0 of 0, checksum 8d97d0fe
glyph 229 217 11 27 serif regular 38 U+0049
glyph 243 238 6 6 serif regular 38 U+002E
glyph 8 334 56 63 own
...
```

The glyphs are kept as text and the pixels by their checksum alone.
An image in the repository would be a file git cannot merge and review cannot read; the lines say what moved, and the checksum that no pixel did where nothing should have.

## When a page is drawn otherwise

The run prints each line of the page that differs, the baseline's after `-` and what `bn-pages` prints now after `+`, each line taken out followed by the one in its place, so that a glyph that moved is shown where it was and where it is.
It keeps the page's image and what `bn-pages` said in a folder of their own, `differing` in the folder it worked in, and ends with 1.
For a baseline in which a checksum and a glyph's place were changed by hand:

```
hamlet-table: the page is not the baseline's (tests/drawn-pages/hamlet-table.txt): - is the baseline, + what bn-pages draws now.
@@ -20,1 +20,1 @@
-image hamlet-table.png: 480x800, x4, margin 8, 4 levels: glyphs 128, pictures 0 of 0, checksum d381ce80
+image hamlet-table.png: 480x800, x4, margin 8, 4 levels: glyphs 128, pictures 0 of 0, checksum d381ce8f
@@ -22,1 +22,1 @@
-glyph 1108 23 14 17 serif regular 30 U+0061
+glyph 108 23 14 17 serif regular 30 U+0061
Kept in /var/folders/8b/2jrz5tsj2wx9pp2k85_pgmw40000gn/T/bn-check-drawn-pages-llsb4l0u/differing: hamlet-table.png, the page as it is drawn now, and hamlet-table.txt, what bn-pages said.
If the change is meant to draw them so, rewrite the baseline in the same change: tools/check-drawn-pages.py --rewrite
The pages are in /var/folders/8b/2jrz5tsj2wx9pp2k85_pgmw40000gn/T/bn-check-drawn-pages-llsb4l0u
```

A change that draws a page otherwise rewrites the baseline in the same change, with `tools/check-drawn-pages.py --rewrite`, and the baseline's diff shows review what moved.
The kept image is the page as the change draws it; the page as it was is drawn by a run of the code before the change.
A page drawn otherwise where nothing should have been is the change's to explain or to mend.
Where two changes that both draw a page otherwise conflict in its file, whichever is merged second takes the code of both and rewrites the baseline.

In CI, a job whose tests fail keeps the pages that differ as a file of the run, `drawn-pages-` and the system and the build's preset, to be had from the run's page or with `gh run download`.

## Running it

```
tools/check-drawn-pages.py
tools/check-drawn-pages.py --rewrite
tools/check-drawn-pages.py --tools build/host --work drawn
```

It takes the tools, the fonts the tests download and the table for American English from `build/host-release` if `bn-pages` is built there, or else from `build/host`; `--tools` names another build, and `--pages`, `--bundle`, `--font`, `--noto`, `--courier` and `--table` each thing.
It makes the bundles, the fonts image and the pages in a temporary folder, which it takes away if every page is the baseline's, or in the one `--work` names, which it empties first.
In the debug build with sanitizers a run takes about ten seconds.
