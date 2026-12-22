# Drawing glyphs from font files on a device

The firmware draws text from a fonts image, which `bn-font` makes on the build computer ([Fonts](fonts.md)).
The render check finds out what a device would pay to draw the same glyphs itself, from font files in flash.
It draws glyphs exactly as `bn-font build` draws them, on a device and on a desktop, and reports what each glyph costs and a checksum of each picture.
It is a measuring tool: no reading firmware draws glyphs this way, and no normal firmware contains any of this code.

- [What it draws](#what-it-draws)
- [On a desktop](#on-a-desktop)
- [On a device](#on-a-device)
- [The glyph trials](#the-glyph-trials)
- [A face kept open in one block](#a-face-kept-open-in-one-block)
- [FreeType on a device](#freetype-on-a-device)
- [The glyphs a book needs](#the-glyphs-a-book-needs)

## What it draws

The check draws a glyph in the four steps of the font builder (`tools/font/glyph.h`):

1. FreeType loads the glyph's outline with light hinting, which for a TrueType font is FreeType's auto-hinter.
2. The builder's stem alignment moves the outline's vertical stems onto whole pixels, in every face except an italic.
3. FreeType's rasterizer fills the outline in 256 levels of gray.
4. The builder reduces the picture to four levels of ink.

`DrawGlyph()` does the four steps for one glyph.
`GlyphBatch` does each step for several glyphs before the next step, so the processor's cache keeps one step's code while that step runs.
A batch keeps the hinted outlines of its glyphs, and the check reports how many bytes they take.
Both draw the same pictures, and the check fails a batch whose pictures differ from the pictures of the glyphs drawn one at a time.

The check (`tools/font/render_check.h`) draws the 94 printable ASCII characters of each font file at each size, in several passes.
For each font and size it reports:

- how much memory FreeType holds once the face is open and after the first glyph, its peak, and the largest block it requested;
- the time a glyph takes on the first pass and on the later passes, and how the time divides among the four steps;
- the same for batches of 4, 12 and 32 glyphs;
- how many glyphs had stems to align, and how many bytes the pictures take;
- a checksum of each glyph's picture and measurements, and one checksum of them all.

The memory figures count what FreeType requests through its own memory functions.
They leave out the heap's own cost for each block, the stack, and the memory of the stem alignment and of the pictures.

## On a desktop

`bn-font render-check FONT...` runs the check on each font file.

```
$ bn-font render-check --sizes 30 NotoSerif-Regular.ttf
render check: NotoSerif-Regular.ttf: 482540 bytes, 3830 glyphs, 1000 units to the em, upright.
render check: NotoSerif-Regular.ttf: FreeType started with 2464 bytes; opened the face in 56 us, holding 6813 bytes.
render check: NotoSerif-Regular.ttf at 30 px: first glyph hinted in 370 us; FreeType holds 69641 bytes, peak 80665, largest block 30848.
render check: NotoSerif-Regular.ttf at 30 px: first pass, 94 glyphs: 14 us a glyph (hinting 4, stems 2, rendering 5, levels 1).
render check: NotoSerif-Regular.ttf at 30 px: later passes, 94 glyphs: 11 us a glyph (hinting 4, stems 2, rendering 4, levels 0).
render check: NotoSerif-Regular.ttf at 30 px: batches of 4 in 5248 bytes, same pictures, 94 glyphs: 6 us a glyph (hinting 1, stems 1, rendering 2, levels 0).
...
render check: NotoSerif-Regular.ttf at 30 px: loading a glyph without hinting takes 0 us, and with light hinting 4 us.
render check: NotoSerif-Regular.ttf at 30 px: stems aligned in 40 of 94 glyphs; pictures 7325 bytes; checksum 3aadcb87.
render check: NotoSerif-Regular.ttf: closed; FreeType holds 0 bytes; its peak was 80665 bytes in 1293 requests, the largest for 30848 bytes.
render check: NotoSerif-Regular.ttf at 30 px from U+0021: a0306edb 39c99042 a25efd45 80866af1 fa0aac67 36dec5ad c5f6ad25 7d52a113
...
```

`--sizes N,N...` names the sizes in pixels (22, 30 and 38 without it), and `--passes N` the number of passes (3 without it).
`--sets`, `--all` and `--list` run the glyph trials in place of the check (below), and `--resident` keeps a face open in place of both ([A face kept open in one block](#a-face-kept-open-in-one-block)).
`--plain-fallback` leaves unhinted the glyphs that the hinter assigns to no script, as a FreeType built without its CJK hinter does (below).
The tool names a font by its file's name, cut to 23 characters, as the device does.

The desktop's times say nothing about a device.
Its checksums do: the lines that end in a checksum, and the lines of checksums that begin `from U+`, are the same wherever the pictures are the same.
Compare those lines of a device's log with the desktop's lines to see whether the device draws what `bn-font` draws.

## On a device

A firmware built with `-DBN_RENDER_CHECK=ON` runs the check at start, before the application, and logs its lines to the console.
`-DBN_RENDER_CHECK_FONTS` names the font files, separated by semicolons.

```
tools/idf --device x4 -DBN_RENDER_CHECK=ON "-DBN_RENDER_CHECK_FONTS=/a/Serif.ttf;/a/Sans.otf" build flash
./build/host/tools/trace/bn-trace | tee render.log
tools/idf --device x4 -DBN_RENDER_CHECK=OFF build flash          # back to the normal firmware
tools/idf --device x4 -DBN_FONTS_IMAGE=fonts.bnfn fonts-flash    # and its fonts image
```

Flashing the check writes the font files to the start of the fonts partition, in place of any fonts image (`app/firmware/render_check_fonts.py` packs them).
The application then starts with no fonts image, so flash the image again afterward.
The check maps each font file and hands FreeType the mapped bytes, so a font file costs no RAM.
It draws on a task of its own with 40 KB of stack, because FreeType's hinter and rasterizer keep their working memory on the stack.

Two more options choose what the check does:

- `-DBN_RENDER_CHECK_SIZES=22;30;38` names the sizes in pixels.
- `-DBN_RENDER_CHECK_RUNS=check;writes` names the runs, any of the following.

| Run | What the firmware does |
|---|---|
| `check` | The check above, for each font |
| `sets`, `all`, `list`, `spread`, `profile` | The glyph trials of those names, for each font (below) |
| `region` | Keeps a face of each font open with FreeType's memory in one block (below) |
| `writes` | Erases and writes the last megabyte of the fonts partition, and times it |

Around the runs, the firmware logs how much of the heap is free, the largest free block, the least that was ever free, and how much of its stack the check used.

```
render check: heap before the fonts: 255628 bytes free, the largest free block 122880, the least ever free 255628.
render check: NotoSerif-Regular.ttf: mapped 8 pages in 71 us.
...
render check: NotoSerif-Regular.ttf: the least of the heap ever free is now 147412 bytes; the check's task has used 20212 bytes of stack.
```

`writes` erases the last megabyte of the fonts partition a sector, a block and the whole megabyte at a time, and writes it.
It reports how long each took, and the longest time for which each kept ESP-IDF's timer task from running, which is the task that reads the buttons.
It then checks that what it wrote reads back through a mapping.

The check builds only for the X4 and the X3: it reads the cache counters and the interrupted address of their processor.
It is not a `reader::DeviceCheck`, and the desktop application has no counterpart: `bn-font render-check` is its desktop counterpart.

## The glyph trials

The trials (`tools/font/glyph_trials.h`) draw sets of glyphs other than the check's.
They draw each set one at a time and in batches of 12, and report for each the time a glyph takes, its division among the steps, and a checksum of the pictures that does not depend on their order.
On a device they also report how often the processor's cache went to flash, for code and for data, in tenths of a miss a glyph.

```
render check: NotoSerif-Regular.ttf at 30 px, ASCII in order: 94 glyphs with 3154 points, and the most in one 86 (glyph 35); FreeType holds 39301 bytes.
render check: NotoSerif-Regular.ttf at 30 px, ASCII in order, batches of 12: 94 glyphs (0 failed), 1203 us a glyph (hinting 729, stems 140, rendering 258, levels 58).
render check: NotoSerif-Regular.ttf at 30 px, ASCII in order, batches of 12: misses a glyph in tenths: code 3131, data 157 (while hinting: code 2824, data 126); checksum 725fa6b4.
render check: NotoSerif-Regular.ttf at 30 px, ASCII in order, batches of 12: FreeType held at most 39391 bytes, and the batch 6390 for its outlines.
...
```

| Run | On a desktop | The glyphs |
|---|---|---|
| `sets` | `--sets` | The ASCII characters, and as many Latin characters beyond them, each in order and shuffled |
| `spread` | `--sets` | As many glyphs at even steps through the whole font, in order, shuffled, and mixed with the ASCII characters |
| `all` | `--all` | Every glyph of the font, in batches of 12 and of 32, and sets of the glyphs that no character of the font has |
| `list` | `--list` | With `all`: a line for every four glyphs at the first size |
| `profile` | none | The ASCII characters several times each way, while a timer samples the processor |

A line of `list` gives each glyph's number, its advance, its picture's width, height, left and top, how far its sides moved, and a checksum of its pixels.
Comparing a device's lines with the desktop's finds the glyphs that the two draw differently.

`spread` runs last on a device, because it can end the run.
FreeType's hinter keeps tables for every script and feature that it meets in a font, so glyphs from across a large font fill the heap of an X4, and the firmware stops when an allocation fails.

For `profile`, a timer interrupts the processor every 97 microseconds and records the address it was running.
The firmware logs the addresses and their counts, and the toolchain's `nm` on the firmware's ELF file names the function at each address.

### Running code from RAM

On an X4 the processor reads code from flash through a 16 KB cache, and a glyph drawn alone spends much of its time fetching the code of each step.
Three build options place some of that code in RAM, to show how much of a step's time is the fetching.
The RAM comes out of the heap.

- `-DBN_RENDER_CHECK_STEMS_IN_RAM=ON` places the stem alignment there.
- `-DBN_RENDER_CHECK_FREETYPE_IN_RAM=autofit;ftbase` places whole source files of FreeType there: `autofit` is the hinter, `ftbase` the arithmetic and the outline functions, `smooth` the rasterizer.
- `-DBN_RENDER_CHECK_FUNCTIONS_IN_RAM=autofit:af_latin_hints_apply;...` places single functions there, each as its source file's name and its own.

## A face kept open in one block

A reader that draws its own glyphs keeps a face open while it reads, and on a device without PSRAM its memory has to come from a block that the reader already owns.
`ResidentFace` (`tools/font/resident_face.h`) measures what that takes.
It opens a face with FreeType's memory in a region that the caller provides, through a `core::RegionHeap`, or in the C library's memory if it is given none.
It draws a set of the font's glyphs in batches of 12, around and around: the ASCII characters, or with them every character from U+00A1 to U+024F that the font has.
Opening the face draws the set once, so the hinter has examined every script that the set touches.

`bn-font render-check --resident BATCHES` draws that many batches of each font at each size, with `--latin` for the larger set and `--region BYTES` for a region of that size:

```
$ bn-font render-check --sizes 30 --resident 16 --latin --region 262144 NotoSerif-Regular.ttf
render check: NotoSerif-Regular.ttf at 30 px, resident, Latin: a set of 525 glyphs, checksum 000c0a12.
render check: NotoSerif-Regular.ttf at 30 px, resident, Latin: 16 batches, 192 glyphs drawn, 0 failed.
render check: NotoSerif-Regular.ttf at 30 px, resident, Latin: FreeType holds 117553 bytes (most 128481, refused 0), in a region 163208 (most 173248, reached 176712, largest free 94408), and the batch 19278.
```

The last line gives the memory:

- the bytes that FreeType has requested and not freed, the most that has been, and how many requests were refused;
- with a region, the bytes of it in use, and the most that has been: these also count the region heap's record for each piece, and the size that the face keeps before each block;
- how far from the region's start a piece has ended, which is the size of the smallest region that would have done;
- the largest request that the region would still grant;
- the bytes that the batch holds for its outlines, which come from the C library.

A desktop's figures are larger than a device's, because its pointers are twice as wide.
The set's checksum is the sum of its pictures' checksums, and is the same on a device.

On a device, the `region` run does this for each font at each size, with each set, in a block of `-DBN_RENDER_CHECK_REGION` bytes (112,640 unless the option gives another size; an X4's heap has no block much larger once the check's task has its stack).
It goes around each set twice, and also logs how long opening the face and drawing its set took, the time of a glyph after that, and the stack that the check's task has used.
A face that needs more than the block fails to open, and FreeType 2.15.0 can stop the firmware instead when the hinter is refused memory for a script's tables.

`-DBN_FREETYPE_RENDER_POOL=BYTES` sets the bytes of stack that FreeType's rasterizer works in, which are 16,384 in FreeType's own settings and at least 2,048.
For a glyph that needs more, the rasterizer allocates its working memory from FreeType's memory, and frees it after the glyph.

## FreeType on a device

The check is the only firmware that links FreeType.
`third_party/freetype/device.cmake` compiles FreeType's own sources for the device from the download that the host build uses, with a list of modules of its own: the TrueType and CFF drivers, the auto-hinter, the smooth rasterizer, and the modules those need.
It switches off what a firmware has no use for, such as compressed streams, the bytecode interpreter, and the formats of bitmap fonts.

It keeps the hinter's CJK and Indic parts.
The hinter treats a glyph that it assigns to no script as a CJK glyph, and a font has many such glyphs: small capitals, old-style figures, and the other glyphs that only a feature of the font reaches.
A build without the CJK part leaves those glyphs unhinted, so the device would draw them differently from `bn-font`.

A firmware that contains FreeType must credit the FreeType Project if it is distributed (`THIRD_PARTY.md`).

## The glyphs a book needs

`bn-pages glyphs BUNDLE --fonts IMAGE` counts the glyphs that reading a book asks for, page by page ([Pages](pages.md#counting-a-books-glyphs)).
It shows how many glyphs a device that draws its own would draw at a book's first page, at each later page, and for the whole book.
With `--store FILE` it reads the book through a [glyph store](glyph-store.md), which keeps drawn glyphs in flash.
