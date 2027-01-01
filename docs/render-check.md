# Drawing glyphs from font files on a device

The book viewer draws a book's text from [font files in the fonts partition](fonts.md#built-in-font-partition).
This document describes the checks and trials that measure this drawing, and that compare its results with glyphs that `bn-font` draws on a computer.
A firmware contains one of them only if you build it with the option named here:

- The *render check* (`BN_RENDER_CHECK`) draws the printable ASCII characters of a font file, one at a time and in batches, exactly as `bn-font build` draws them, on a device and on a desktop.
  It reports the average time for a glyph, the memory that FreeType uses, and a checksum of each picture.
- The *paragraph check* (`BN_PARAGRAPH_CHECK`) times the preparation, the layout, and the drawing of a few passages on an X4.
- The *scripted reader* (`BN_GLYPH_TRIAL`) turns the pages of a sample book in the viewer, and reports checksums of the pages and the work of each glyph cache.
- The *interactive reader* (`BN_LIVE_FONTS`) is a book viewer for a person to use, with its own settings, places, and caches on the card.

- [What it draws](#what-it-draws)
- [On a desktop](#on-a-desktop)
- [On a device](#on-a-device)
- [The glyph trials](#the-glyph-trials)
- [A face kept open in one block](#a-face-kept-open-in-one-block)
- [FreeType on a device](#freetype-on-a-device)
- [The glyphs a book needs](#the-glyphs-a-book-needs)
- [The X4 paragraph check](#the-x4-paragraph-check)
- [The X4 viewer through the glyph store](#the-x4-viewer-through-the-glyph-store)

## What it draws

The check draws a glyph in the four steps of the font builder (`fonts/include/fonts/glyph.h`):

1. FreeType loads the glyph's outline with light hinting, which for a TrueType font is FreeType's auto-hinter.
2. The builder's stem alignment moves the outline's vertical stems onto whole pixels, in every face except an italic.
3. FreeType's rasterizer fills the outline in 256 levels of gray.
4. The builder reduces the picture to four levels of ink.

`DrawGlyph()` does the four steps for one glyph.
`MeasureGlyph()` stops after the first two steps and derives the bounds from the aligned outline for the [host size trial](fonts.md#measuring-a-new-size-on-the-host).
`GlyphBatch` does each step for several glyphs before the next step, so the processor's cache keeps one step's code while that step runs.
A batch keeps the hinted outlines of its glyphs, and the check reports how many bytes they take.
Both draw the same pictures, and the check fails a batch whose pictures differ from the pictures of the glyphs drawn one at a time.

The check (`tools/font/render_check.h`) draws the 94 printable ASCII characters of each font file at each size, in several passes.
For each font and size it reports:

- how much memory FreeType holds once the face is open and after the first glyph, its peak, and the largest block it requested;
- the time a glyph takes on the first pass and on the later passes, and how the time divides among the four steps;
- the same for batches of 4, 12, and 32 glyphs;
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

`--sizes N,N...` names the sizes in pixels (22, 30, and 38 without it), and `--passes N` the number of passes (3 without it).
`--sets`, `--all`, and `--list` run the glyph trials in place of the check (below), and `--resident` keeps a face open in place of both ([A face kept open in one block](#a-face-kept-open-in-one-block)).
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
tools/idf --device x4 -DBN_FONTS_IMAGE="$PWD/build/host-release/builtin/fonts.bin" fonts-flash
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

`writes` erases the last megabyte of the fonts partition a sector, a block, and the whole megabyte at a time, and writes it.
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

A line of `list` gives each glyph's number, its advance, its picture's width, height, left, and top, how far its sides moved, and a checksum of its pixels.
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

The firmware of every book viewer, and of the render, paragraph, and [shaping](fonts.md#multilingual-shaping-check) checks, contains FreeType.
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

## The X4 paragraph check

This standalone check compares preparing a complete small face with [selecting one paragraph at a time](fonts.md#fitting-a-paragraph-in-the-workspace).
Each run uses Noto Sans Regular at 31 pixels per em with a line width of 270 pixels and starts with the same three passages.
The first passage includes kerning and ligatures, the second extends the selection, and the third replaces it.
The third needs no glyph that the first two did not measure, so its `prepare_us` is the cost of a replacement without new measurements.
The check draws each distinct placed glyph once per passage, with no picture cache.

The default plan adds three steps.
Step 3 replaces the selection with a passage that includes accented Latin letters.
Step 4 uses a prebuilt face for a whole paragraph that mixes Latin, Greek, and Cyrillic.
Step 5 repeats step 3 and must produce the same checksum without measuring another glyph.
Before selection the check scans the text for characters outside its test set of printable ASCII and precomposed Latin letters or missing from the plan.
It routes the entire passage to the prebuilt face before FreeType can try to allocate more script tables.
FreeType can stop the device if those allocations fail.
The prebuilt face covers the mixed passage only.
This check establishes no general memory bound for other fonts, sizes, or text.

Build the sample on the host, then give the firmware build the absolute path of the resulting file.
Use a separate build directory so a later reader build does not inherit the check.

```sh
cmake --preset host
cmake --build --preset host --target paragraph-sample
tools/idf -B "$PWD/build/paragraph" -DSDKCONFIG="$PWD/build/paragraph/sdkconfig" \
  -DBN_PARAGRAPH_CHECK="$PWD/build/host/paragraph.bin" -DBN_FREETYPE_RENDER_POOL=4096 build
tools/idf --device x4 -B "$PWD/build/paragraph" flash monitor
```

The host writes the font, a 64-glyph plan, the default plan, the prebuilt face, and six expected checksums to `paragraph.bin`.
Each part starts with its length as a four-byte little-endian integer.
The generator checks the full small face against paragraph selection with both plans for the first three passages.
It runs each comparison with growable glyph buffers and again with the device's fixed buffers.
It checks the number of new measurements at each step and compares line boundaries, widths, glyph numbers, advances, pen positions, and picture checksums.
The host test `e2e.FontParagraph` repeats this comparison.

The firmware embeds the sample in the application.
Flashing replaces the bootloader, partition table, and application and leaves the fonts partition alone.
The check starts four seconds after boot, writes to USB, and stops without starting the reader, driving the panel, or accessing the card.
It repeats four times and alternates which small-face run comes first.
Each run opens a fresh face and keeps it through all its passages.
The three run names are `full` for all 64 glyphs, `subset` for a paragraph from that plan, and `default` for a paragraph from the full character set.
The default plan exceeds the selection limit, so the full preparation comparison uses only the small plan.

All times are in microseconds.
The check reports the time to bind each plan once, including the font checksum.
Add `open_us` to step zero's `prepare_us`, `layout_us`, and `draw_us` to get the time from opening a bound face to drawing the first passage.
These figures include the checksum work during placement and drawing.
They exclude binding, closing, book input, and panel refresh.
Step zero's `prepare_us` includes the hinter's examination of the font at the first glyph, which happens once per opened face.
`PASS` requires matching checksums, successful operations, and no refusals, misuse, or live pieces in FreeType's region after closing.

When `fallback=1`, `draw_us` covers reading and checksumming prebuilt pictures.
The check keeps the previous layout tables intact and reports their size in `tables`.

All memory figures are in bytes.
The diagnostic uses one static block capped at 110,612 bytes, slightly less than the X4 reader's [primary workspace](import-memory.md#reader-workspace).
`budget` reports the block size including alignment padding.
The reader does not run during this check, so the test cannot show whether it can release its workspace at the right time.

- `fixed` counts the trial object, including the scratch and layout buffers, the array of indices, and the line breaker and paragraph setter buffers.
  `scratch` and `tables` report how much of the two buffers the step used.
- `buffers` includes `stems` for the outline points and five stem alignment arrays and `picture` for the reusable picture.
  These arrays have fixed capacities and never allocate a larger copy.
- `region` is the space left for FreeType after the other reservations.
- `opened` and `peak` count the region bytes used by FreeType at open and the most used so far in the run.
  `end` gives the largest offset just past a requested block.
  Gaps can take it beyond `peak`.
- `task` counts the task control block, `stack` gives the stack reservation, and `stack_used` gives the high-water mark over all runs.
  `stack_used` includes about 4 KB for the check's own lines, paragraph setter, and placement records.

## The X4 viewer through the glyph store

The viewer keeps the glyphs that it has drawn in flash, or in RAM and on the card where flash has no room for them, and looks for a glyph there before it draws one.
Two firmwares test this in the viewer, each with its own folder on the card, so neither changes the reader's settings and places:

- In the [interactive reader](#interactive-reader-on-x4), you turn the pages of the books in `/books` with the buttons.
- The [scripted reader](#built-in-fonts-on-x4) turns the pages of a sample book once you send it a command.
  The same command always makes the same page turns, so you can compare two runs.

The host checks that follow compare text from font files with the same text from a raster image.

### Comparing pages on the host

Run `cmake --build --preset host --target font_reader_tests` and then `build/host/tests/font_reader_tests`.
Two viewers read the same illustrated EPUB on separate simulated cards.
One uses the installed image and the other measures paragraphs with the X4 plan and replaces printable ASCII pictures through a simulated flash glyph store.
The host holds the font open and uses the viewer's workspace for paragraph preparation.
The test compares line breaks, page boundaries, and every pixel on the simulated panel.
It also saves a place inside a paragraph, restarts the viewers, and compares the restored page with the one shown before the restart.

The test starts with an empty glyph store, repeats with the same store, and then erases its only group and repeats again.
The warm run loads the read-only seed, serves its first paragraph without a worker, and must draw no new glyphs.
The viewer must continue to show the same pages when it declines an accented paragraph.
While the picture decoder holds the workspace, a repeated paragraph must use the retained tables and an uncovered one must use the installed image.
The next chapter import returns that memory and replaces the pager, which must resume runtime measurement.
This comparison does not exercise the X4 task stack, FreeType region, or panel timing.

### Reading at 31 px without installed glyphs

The `reader-book` target also writes `runtime.epub`, a prose sample that uses a small Latin alphabet.
Run `build/host/tests/font_reader_tests --gtest_filter=FontReader.ReadsAt31PixelsWithoutInstalledGlyphs --gtest_output=xml:build/runtime.xml` after building the target above.
Two viewers import the same book with a 480 by 800 page, 8 px margins, and no header or footer.
Only the control gets the offline 31 px Noto Serif image.

The trial opens the scalable font and the size-independent X4 plan on each start.
It measures one fixed selection into a 2 KiB buffer and opens those tables as the viewer's only face.
The glyphs have real bounds but share a blank picture area.
The panel keeps each shaped glyph index as a handle until the viewer clears the list.
The selection stays fixed while that viewer runs.
For each distinct placed index the source asks the simulated flash store for a picture and draws it on a miss.
The store key uses the font's own glyph number and size, so a ligature needs no character code.

The test checks kerning and ligature use, line breaks, page boundaries, placement coordinates, individual pictures, and every displayed pixel.
It turns forward twice and back once, saves inside a paragraph, and restarts with a warm store and again after erasing it.
The XML reports positions, placement counts, and decimal CRCs for the first three pages.
The CRCs include the local handles, so compare them only with an identical selection and numbering.
It also reports new pictures before restart, warm hits, table bytes including indices, and the largest sum of distinct picture lengths on one page.
These byte counts exclude host container overhead, scratch space, the font, and FreeType.
This trial keeps the face open on the host and does not exercise mixed sizes, missing characters, or the device memory limit.

### Mixing a runtime face with installed glyphs

Run `build/host/tests/font_reader_tests --gtest_filter=FontReader.FallsBackForOneParagraphAndResumesAt31Pixels`.
The `reader-book` target generates `mixed.epub` and `mixed-control.epub` with the same text and illustration.
The control requests 31 px through CSS for the supported paragraphs and uses an offline image at 30 and 31 px.
The trial installs only 30 px and measures the fixed 31 px selection from the TrueType file on each start.

The [face setting](face-setting.md) asks for the extra face before layout and again before drawing.
The selection must include every character, the hyphen, and the possible ligatures at line breaks.
The source rejects an unknown character even though every selection includes glyph zero.
The panel identifies a runtime glyph by the address of the blank picture in its live tables because an installed image can reuse the same face and glyph numbers.
Only runtime glyphs go to the simulated flash store.

The check surrounds “office at the café” with supported paragraphs.
It compares page boundaries, line widths, positions, each glyph picture, and all displayed pixels, including the illustration.
It turns forward, back, and forward again, saves inside a paragraph, and restarts with and without the cached pictures.
The test XML reports the first page's installed and runtime glyph counts, the saved position, and the warm hit count.
This host check uses the device worker's request and drawing code but does not impose the device's memory limit.

### Several sizes on one page

Run `build/host/tests/font_reader_tests --gtest_filter=FontReader.ReadsThreeSizesOnOnePage:FontReader.ScalesTheSameBookFromAnotherBodySize:FontReader.MeasuresOnlyTheSavedSizeUntilTurningBack`.
The trial and the offline control open the same `sizes.epub` from the `reader-book` target.
It repeats “AV office” at 0.83 em, 1 em, and 1.23 em, falls back to the installed face for “office at the café”, and returns to 0.83 em after the PNG.
The last paragraph continues on the next page.

| Body | Trial image | Offline control and runtime selections |
|---|---|---|
| 30 px | 30 px | 25, 30, and 37 px |
| 31 px | 31 px | 26, 31, and 38 px |

The first two tests measure the three sizes from one Noto Serif file before layout.
They share one FreeType face and scratch area, with separate metric tables for each size.
A page handle names a fixed selection and a glyph within it.
The flash key uses the font checksum, original glyph number, pixel size, and drawing rules, so it survives a restart without depending on the order of the selections.

The check compares the lines, page boundaries, glyph pictures, and displayed pixels on both pages.
The test XML reports the total length of the three metric tables, excluding indices, unused capacity, FreeType, and scratch space.
It records both pages with selections in ascending size order because the placement checksum includes the handle.
It reopens the illustrated page with warm pictures, turns forward, back, and forward, and resumes inside the small paragraph with warm and cold pictures.
The third test uses the same 30 px body setting and measures a size only when layout first requests a paragraph the fixed sample covers.
It checks that the viewer can release the decoder workspace for each new size and for missing glyph pictures, but uses desktop memory for FreeType.
Both warm and cold restarts must measure only 25 px until the viewer turns back.
The test checks that the larger sizes keep their original handles even if the pager requests them in a different order on the way back.
`FaceSettingTest.ChangingTheBodySizeLeavesTheScreenFaceAlone` checks the line metrics and glyph of a fixed sans screen face across two serif body sizes.
The experiment covers plain paragraphs only and leaves the reader's size menu and saved settings unchanged.

Run `build/host/tests/font_reader_tests --gtest_filter='Reader/RuntimeBodySize.*'` to check every whole body size from 22 through 38 px.
Each case selects the body step in its offline image and supplies only that step in the trial image.
For this book the three CSS scales span 18 through 47 px across the cases.
These cases use `range.epub`, a copy of `sizes.epub` with twice as much text in the final paragraph.
That paragraph continues onto a second page even at the smallest size on a full 480 by 800 display.
Each case compares the opening, the saved continuation with cold and warm pictures, and the first turn back.
The XML reports the combined table bytes for the opening and the next reading position after each page at each body size.
The reader still offers the steps from the installed image.

Run `build/host/tests/font_reader_tests --gtest_filter=FontReader.ReflowsAtAdjacentPreferredSizesWithOnlyOneInstalledSize` to change sizes through the [Text menu](book-menu.md#sizes) on a simulated X4.
The trial image contains a single 30 px raster.
The adjustable source offers 22 through 38 px for its regular serif and measures the 83%, 100%, and 123% sizes on demand.
Each new body size reuses the same three slots and 3,904 bytes of table space.
The glyph store keeps pictures keyed by their actual size.
The control has all nine sizes for the three body choices installed.
The check compares page boundaries, lines, placements, glyph pictures, and displayed pixels after changes between 29, 30, and 31 px.
Returning to 30 px must reproduce its earlier page without drawing new glyphs.
Changing size inside the long paragraph must keep the passage in place and save the same size and position for the next start.
The [X4 menu check](#live-size-changes-on-x4) opens the same `menu.epub` and attaches the same adjustable source.
The fixed X4 trials and ordinary reader builds keep their installed size controls.

Run `build/host/tests/font_reader_tests --gtest_filter=FontReader.UsesTheBodySeedWithoutMeasuringOrCopyingTheMiddleSize` for the seeded 30 px case.
The reader uses the 30 px tables directly from the seed and measures only 25 and 37 px over the whole tour.
The check compares the same pages, cold and warm resumes, and return turn against the offline image.

#### Metrics for the saved page

The desktop trial compares retaining one visible size with a fixed 30 px seed.
It keeps the trial bytes in memory across viewer restarts.
The reader does not write these tables to the card or flash.

Run the following after building `font_reader_tests`.

```sh
build/host/tests/font_reader_tests --gtest_output=xml:build/resume.xml
```

`FontReader.MeasuresOnlyTheSavedSizeUntilTurningBack` uses the 25 px continuation of the illustrated book.
`FontReader.ReflowsAtAdjacentPreferredSizesWithOnlyOneInstalledSize` uses the 31 px passage saved through the Text menu.
The `Reader/RuntimeBodySize` cases repeat the comparison across all 17 body steps in `range.epub`.
The control and the trial start with the same size and density on their simulated cards.

After the book page reaches the panel, call `DemandSizes::SavePageSeed` before starting another glyph resolution.
Only a single runtime size with all its requests satisfied qualifies.
This excludes sizes that layout measured for other pages.
The caller supplies a separate output buffer and gets the number of bytes to keep, or zero for a miss.
The bytes have the same layout and checksum as `body.seed`.

After the viewer chooses its body size and before it starts layout, call `RestorePageSeed`.
The seed may already be at the start of the 3,904-byte table buffer.
On a hit the other tables can use the space immediately after the restored table, including the four checksum bytes.
An absent, damaged, or stale seed leaves the slots free for measurement.
The viewer can also offer the read-only 30 px seed after restoring the page seed.
A slot already measured, seeded, or declined keeps its earlier decision.

The XML records `page_seed_px` and `page_seed_bytes` including the checksum.
Compare the counts of new measurements on resume and the first turn back in `*_resume_measures` and `*_back_measures`.

| Prefix | Metrics available on restart |
| --- | --- |
| `empty` | None |
| `fixed` | Read-only 30 px seed |
| `saved` | Saved page seed |
| `both` | Saved page seed followed by the read-only seed |
| `cold` | Saved page seed with an empty picture store |
| `damaged` | Saved page seed with an invalid checksum |

The other runs keep the pictures from the previous visits.
Check the resumed page, the turn back, and the return to the saved line against the offline reader.
A valid saved seed should avoid measurement on resume even when the worker has to redraw every picture.

### Text across item boundaries

Run `build/host/tests/font_reader_tests --gtest_filter=FontReader.ChoosesOneFaceAcrossTextItemsAndForcedBreaksEvenAfterResume`.
The segment writer splits the paragraph inside the ffi of “office” after 1,020 bytes.
The paragraph also includes two consecutive forced breaks.
The trial has an installed 30 px face and a runtime selection at 37 px.
The test compares every page to an offline control, including a restart inside the paragraph.
With an unsupported é in the last item, the installed 30 px face must supply every glyph from the first page onward.
The [segment reader](segment.md) and [pager](chapter-pager.md) tests check the exact buffer limit and fallback when a style or continuation follows the gathered text.

### Interactive reader on X4

This firmware is a book viewer with the library, the menu, and normal sleep, and it opens the books in `/books`.
It keeps its settings, places, library, and caches in `/.bn-live` on the card, apart from the reader's own in `/.biblionaut`, so you can test a change on a card that someone reads from.
It draws glyphs from the same partition and with the same code as the reader, and sends more lines to the diagnostic stream.
It also shares the glyph store in flash with the reader, so raise `kGlyphRules` (`fonts/glyph_rules.h`) if your change draws glyphs differently.
It does not [shape text or open a book's fonts](fonts.md#embedded-fonts-in-the-book-viewer).
Build it in its own directory, without `BN_BOOK_TOUR` or `BN_BOOK_RESPONSIVENESS`.

```sh
cmake --preset host-release
cmake --build --preset host-release --target fonts
tools/idf -B "$PWD/build/x4-live" -DSDKCONFIG="$PWD/build/x4-live/sdkconfig" \
    -DBN_BOOK_VIEWER=ON -DBN_LIVE_FONTS=ON \
    -DBN_FONTS_IMAGE="$PWD/build/host-release/builtin/fonts.bin" build
```

With the matching pack already installed, `tools/idf --device x4 -B "$PWD/build/x4-live" flash` replaces the firmware and bootloader and preserves the pack.
Use `fonts-flash` to install a new pack.
The full image above replaces the flash glyph cache.
For an update that preserves it, set `BN_FONTS_IMAGE` to `$PWD/build/host-release/builtin/fonts-update.bin` instead.
The firmware build checks the pack's length and directory marker before writing it.
The reader checks the directory and plans when it opens them.

The reader lists the usual `/books` but puts its own bundles, settings, places, and library index under `/.bn-live/.biblionaut`.
The first visit starts in the library.
Open a book, choose **Text** in the menu, change the family or size, and turn a page.
Wait for the place and settings to be saved before restarting.
Check that the same passage reopens with the selected family and size.
Use **Books** to switch books.

The reader selects the regular, bold, italic, or bold italic file for serif and sans text and regular or bold for monospace.
The body size ranges from 22 to 38 px.
Monospace ignores italic while preserving bold.
The reader can render simple text from the full character maps, including Greek, Cyrillic, superscripts, and phonetic letters.
The file must have the requested glyphs.
The [mixed-family trial](#mixed-reading-families-on-x4) uses the same character and selection limits.
Unsupported stretches can use the emergency fallback at a different size.
The installed Barlow faces supply the interface and page chrome.
The `live placements` trace counts runtime and installed glyphs separately, including screen text in the installed count and excluding rules, highlights, and illustrations.
The `live book` line counts runtime book glyphs and splits installed book glyphs by the style of the face that supplied the picture.
`fallback` counts pictures from the fallback face and `unknown` counts pictures without a unique face.
The counts describe the pictures placed, so an italic request that used a regular face counts as regular.
`ui` counts installed pictures outside the page content, including page chrome, even when they use a reading face.
`ui-runtime` counts runtime pictures outside the page content, such as the sample paragraph in the Text menu.
Both lines exclude pictures kept separately by the viewer, such as large initial letters.
On a device without PSRAM the interactive reader and run trials allow 2,048 placements to leave heap for the shared workspace and library.

The reader keeps body pictures across turns and looks up missing pictures in flash and then `/.bn-live/glyphs.bin` before drawing them.
New pictures go to free flash space first.
Pictures that could not be stored there can be saved to the card during refresh.
The trial never erases flash groups.
It saves measurements separately by body size in files such as `/.bn-live/m31.bin`.
Compare `live fonts`, `card glyphs`, and `metric cache` on the first visit, a turn back, and a restart.
A warm flash hit needs no card picture read.
When both measurements and pictures hit, expect zero measurement and drawing opens.
The reader still maps plans for layout.
Compare `font_mapped_kb` and its peak alongside `font_maps_refused` to check the flash address space in use.

For a breakdown of layout time, add `-DBN_TRACE_LEVEL=3` to the firmware build and decode the trace with `bn-trace`.
The `measure opens` count in `live fonts` includes work since the previous picture resolution.
Use the enclosing reader spans to separate the current page from lookahead, backward layout, and page counting.
Each `font_measure` span covers one measurement job and reports the number of font opens.
A `font_limit` span marks an attempt that exceeded the table or scratch space.
A successful retry can still supply runtime text.

`font_fallback` reports a declined run, excluding speculative font previews.
Its `reason` field is 1 for an unsupported role, 2 for size, 3 for empty or space-only text, 4 for malformed UTF-8 or a character outside the supported set, 5 for an unavailable file, 6 for a selection that cannot cover the stretch, 7 for insufficient table or scratch space, and 8 for a worker or measurement failure.
These events count requests, not the number of installed glyphs on screen.

### Built-in fonts on X4

This firmware contains a sample book, and turns its pages after you send a command over USB.
To send one, reset the device over USB, wait for the line `BN-CACHE ready`, and write the command and a newline to the serial port within a second.
No other start of the device opens this prompt.

The firmware keeps the book, and the files that the viewer makes for it, in `/.bn-sizes` on the card.
The glyphs that it draws go to the glyph store in flash first, which it shares with the reader.
Build it in its own directory, with the image for the whole [fonts partition](fonts.md#built-in-font-partition).

```sh
cmake --preset host-release
cmake --build --preset host-release --target fonts reader-book font_reader_tests
tools/idf -B "$PWD/build/x4-builtin" -DSDKCONFIG="$PWD/build/x4-builtin/sdkconfig" \
    -DBN_BOOK_VIEWER=ON -DBN_BOOK_TOUR=ON -DBN_GLYPH_TRIAL=ON \
    -DBN_FONTS_IMAGE="$PWD/build/host-release/builtin/fonts.bin" \
    -DBN_RUNTIME_BOOK="$PWD/build/host-release/menu.epub" build
```

The next command replaces the bootloader, firmware, and entire fonts partition, including the previous glyph store.
Use the name of the intended X4.

```sh
tools/idf --device x4 -B "$PWD/build/x4-builtin" flash fonts-flash
```

Send `BN-FACES` at the `BN-CACHE ready` prompt on each of two boots.
This check needs neither the card nor the panel.
For each of the ten files it measures and requests the eight distinct glyphs of `AVWoffice` at 28 px and compares a checksum of their metrics and pictures with the desktop raster control.
Expect `hit 0 drew 8` per face on a fresh partition, `hit 8 drew 0` on the second boot, and `BN-FACES ok` both times.
The time for each family and style includes binding the plan, measuring the sample, and comparing the results, even on a cache hit.

The other commands read the sample book, and need the card.

#### Live size changes on X4

With `menu.epub` in the firmware, send `BN-RUNS-SD-MENU`.
The script opens the book at 30 px.
In the Text menu, it changes the typeface, and then the size to 29, 31, and 30 px.
It turns the page, and changes the size to 31 px there.
Then reset the device over USB and send `BN-RUNS-SD-MENU RESUME`, which checks that the same book opens with the saved typeface, size, and place.
No desktop test makes the same choices, so compare the places in the `picture trial: page` lines, and the checksums in the `mixed page` lines, with those of an earlier run.

### Symbol coverage on the device

Use the size trial with `symbols.epub` from the `reader-book` target and the version 7 partition.
Run `BN-RUNS-SD-MENU` and repeat it with ` RESUME`.
The first page includes a sum, Aries, a pointing hand and a playing card, plus a check mark, star, warning sign and smile.
Check for runtime book pictures at the body size, no missing pictures and the same place and final picture checksum on resume.

### T5 font checks in memory

To run the scripted reader on a T5 with its panel off, build it with `tools/idf --board t5` in its own directory, with `-DBN_T5_PANEL=OFF` and `-DBN_T5_LIGHT=0`.
The viewer then draws each page into a frame in memory, and the simulated refresh copies it into a second one (`MemoryLevels` in `hw/t5/platform.cpp`).
The firmware never switches on the panel's high voltages.

For a quarter of a second after a refresh starts, the simulated panel reports that it is busy, as a real one does.
The viewer saves new measurements, and the glyphs that flash had no room for, to the card only during a refresh, so without this time the next run would find neither there.
To time a page turn, measure from the press to the start of the refresh, because this simulated refresh does not last as long as a real one.

To test the glyph cache on the card, send a command that leaves out the glyph store in flash, such as `BN-GLYPHS-RAM-SD` ([Reusing glyphs from the SD card](#reusing-glyphs-from-the-sd-card)).
Check that the `card glyphs: save` lines of one run count saved pictures, and that the `card glyphs: load` lines of the next run count hits.

To compare two runs with full caches, send the same command, such as `BN-RUNS-SD-MENU`, three times, and compare the last two runs.
Their `mixed page` lines must have the same checksums of the placements and the pictures, and their `runtime page` lines the same `crc`, `hits`, and `drawn`.
With ` RESUME`, the viewer must open on the last page of the run before.
If you flash only the firmware, the device keeps the glyphs in flash.
A page on a T5 holds more than a page on an X4, so compare each board only with its own results.

The 8 MiB PSRAM profile reserves 1 MiB for pictures, 2,048 handles, 4,096 resident entries, 24 measurement tables and 48 SD index pages.
It can retain ten plans on demand.
The 2 MiB profile retains eight plans, while the X4 keeps three.
Each plan needs two flash mappings, one for common measurements and one for the plan itself.
Even ten plans leave twelve of the device's 32 mapping slots for the UI, outlines and temporary access to TrueType bytes.
When a map is refused, the reader releases a least recently used plan and its dependent measurements before retrying.
Placed pictures keep their own identities.
A small list of recent symbol choices stores only code points and file numbers, so it remains usable after a font is unmapped.

### Mixed reading families on X4

Use the [built-in fonts build](#built-in-fonts-on-x4) with `-DBN_RUNTIME_BOOK="$PWD/build/host-release/runs.epub"` in place of the menu book.
If the matching pack is already installed, use `flash` alone to keep its files and glyph store.
Generate the desktop reference with the same checkout.

```sh
build/host-release/tests/font_reader_tests \
    --gtest_filter=FontReader.ResolvesBookRunsAcrossFamiliesAndReopensWithOnlyPictureHits \
    --gtest_output=xml:build/runs.xml
```

With a card inserted, send each command on a separate boot at the tour prompt.

| Command | Expected pages at 30 px |
| --- | --- |
| `BN-RUNS` | Reset the test files in `/.bn-sizes` and visit 1, 2, 1, 2 with a serif body |
| `BN-RUNS RESUME` | Reopen inside the paragraph and visit 2, 1, 2 |
| `BN-RUNS-SANS` | Reset the test files and visit 1, 2, 1, 2 with a sans body |
| `BN-RUNS-SANS RESUME` | Reopen inside the paragraph and visit 2, 1, 2 |

To exercise the eight body styles and regular mono, repeat the build with `styles.epub` as `BN_RUNTIME_BOOK` and use `FontReader.TurnsAndResumesWithEveryBuiltInStyle` for the desktop reference.
Use the same four commands, starting with a fresh run for each family before resuming.
The styled book adds the pair “AV” in bold, italic, and bold italic in both reading families on page 1.
The checksums include these pictures even after the corresponding files have been unmapped.

Use `BN-RUNS-SD` and `BN-RUNS-SD-SANS` with the same optional ` RESUME` suffix to repeat the comparison with the interactive reader's cache settings.
These commands keep the scripted reader's card paths and save measurement snapshots under the body size.
Compare `measure opens`, `draw opens`, and `cached` as well as the page checksums.

The plain `BN-RUNS` commands exercise temporary TrueType mappings for measurement even if all pictures are in flash.
With warm measurements and pictures, the SD commands can repeat the same pages using the plans alone.

Use `edges.epub` and `BN-RUNS-SD-MENU` to exercise the interactive font source through the Text menu.
The script changes Noto Serif to Noto Sans and follows the [size menu sequence](#live-size-changes-on-x4) through a page turn and a final change to 31 px.
Send `BN-RUNS-SD-MENU RESUME` on another boot to check the family, size, density, and position.
The optional ` COLD` suffix on the initial command removes just the measurement files for 29, 30, and 31 px under `/.bn-sizes`.
It keeps the flash and card pictures.
Time the first refresh after each size change and check `measure opens` on the preview.
A new size needs at most one measurement open for the sample.
With warm flash pictures the preview can need none even when the measurement snapshot is missing.
Compare the preview picture checksums and the seven book views across repeated runs.

For the ends of the size range, build with `edges.epub` and run `FontReader.ClampsCssSizesAndRendersBoldMonoWithoutInstalledReadingFaces` for the desktop reference.
Use `BN-RUNS-SD-22`, `BN-RUNS-SD-22-SANS`, `BN-RUNS-SD-38`, and `BN-RUNS-SD-38-SANS`, each followed on a new boot by the same command with ` RESUME`.
Compare the seven views for each setting with the XML keys starting with `serif22_1`, `sans22_1`, `serif38_1`, or `sans38_1`.
The first page clamps the two out-of-range letters to 18 or 47 px and renders “ZX” from bold monospace at the body size.
The mixed run “ЖΩ²ᴀᵃꝎ₃𐞀” keeps the selected body size.
The arrow in “A→B” and the symbols “≤∞” use the mono file at the same size.
The other text uses runtime pictures, including the italic run at 18 px with the smaller body and the bold run at 47 px with the larger one.
Expect no installed glyphs on page two.

On page 1, “Gate B7” contrasts with the body and “ZX-204” stays monospace.
Page 2 has only body text.
Compare `first`, `next`, `runtime`, `placements`, and `pictures` with XML properties prefixed `serif1_` through `serif7_` and `sans1_` through `sans7_`.
The trace prints the two checksums in hexadecimal and the XML uses decimal.
Expect zero installed book glyphs, zero failures, and `saved place matches`.
On resume, expect no new drawings or writes unless the glyph store was cleared.
`run faces` lists three slots as family number, pixel size, and measured entry count separated by slashes.
The remaining fields report measurement opens and microseconds, drawing opens, and the number of selections the worker rebuilt entirely from cached metrics since the previous page.

### Mixed CSS sizes on X4

Use the same build with `-DBN_RUNTIME_BOOK="$PWD/build/host-release/scaled.epub"` and the [version 7 partition](fonts.md#built-in-font-partition).
The older partition lacks the line measurements and needs replacement with `fonts-flash`.
Generate the comparison with the installed control at the exact sizes.

```sh
build/host-release/tests/font_reader_tests \
    --gtest_filter=FontReader.ScalesMixedFamiliesWithoutInstalledSizesAndResumes \
    --gtest_output=xml:build/scaled.xml
```

Follow the same four boots, substituting `BN-SCALED` and `BN-SCALED-SANS` for the two commands.
The body is 31 px, and the opening paragraph sets a block size of 110%.
The contrasting label at 75% of that size uses 26 px and the monospace code at 108% uses 37 px.
Compare the same five fields and the saved place with the XML.
The desktop test also changes the Text menu size to 30 px and back to 31 px.
For a warm comparison repeat the tour without replacing the partition.

### Page pictures across four sizes on X4

Build the mixed CSS trial with `-DBN_RUNTIME_BOOK="$PWD/build/host-release/pictures.epub"`.
The book adds a PNG, a 25 px paragraph, and enough capitals to exceed 40 body glyphs.
Keep the version 7 font partition and its cache in place.
Generate the desktop comparisons with the same control image as the mixed CSS trial.

```sh
build/host-release/tests/font_reader_tests \
    --gtest_filter='FontReader.KeepsFourSizes*' \
    --gtest_output=xml:build/pictures.xml
```

Use a fresh boot for each command, followed by another boot with the same command and ` RESUME`.
The first boot resets the test files under `/.bn-sizes` and visits pages 1, 2, 1, 2.
The second visits 2, 1, 2 from the saved place.

| Glyph storage | Serif body | Sans body |
| --- | --- | --- |
| Flash with RAM fallback | `BN-GLYPHS` | `BN-GLYPHS-SANS` |
| RAM only | `BN-GLYPHS-RAM` | `BN-GLYPHS-RAM-SANS` |

Compare the same five XML fields as above and `illustration`, also hexadecimal in the trace.
Expect 64 distinct pictures on the opening page, zero installed book glyphs, zero failures, and `saved place matches`.
The RAM commands leave the store closed, so `page pictures` should report every unique picture in RAM and `runtime page` should report zero writes.
When the flash store has room, a second visit should need no drawing or writing.

On X4 the mixed-family trials divide 3,904 bytes of table space among three slots.
Each slot holds up to 40 entries including ligatures and helper glyphs for a family and style at one size.
More than one slot can hold glyphs for the same family, style, and size.
Each stretch uses a complete table for its letters so that kerning and ligatures work across them.
A second table can supply [missing symbols](face-setting.md) at the same size.
The reader checks all matching slots for coverage before trying to extend the one with the fewest entries.
Each slot keeps a set of the common characters that it holds, so this check reads the plan only for an uncommon character or for a pair that could begin a ligature.
The kerning and glyph tables can fill a slot before the selection reaches its entry limit.
If the combined table will not fit, the reader builds the new stretch alone in a free slot or the least recently used one.
The first two tables for a face and size can each be built from a whole preview.
When that face and size already has multiple tables and all slots are in use, a preview that cannot extend a table leaves the slots intact.
It can still collect missing measurements for the words to come.
A replacement can reuse measurements for the same file, family, style, and size by glyph index in the plan.
The old selection remains usable if the new one exceeds the budget.
A table limit during a cache probe does not require reopening the font.
Glyphs already placed keep their independent picture handles.
Layout and placement look ahead up to 128 bytes, ending on a UTF-8 character boundary.
If the preview includes an unsupported word, the reader can still measure the surrounding words in one font open.
If a serif or sans file lacks a character, the reader tries Noto Sans Mono Regular at the requested size for just the missing characters.
For example, in “A→B” the letters keep their family and the arrow comes from the mono file.
The reader verifies that both tables remain available after opening the second face.
If either table cannot fit or the two files still lack a character, the whole stretch uses the emergency face.
A request for old-style figures changes only digits, and a request for small capitals changes only lowercase letters a to z.
The preview, measurement, and drawing all use the substituted file glyphs.
When the plan lacks a requested form, the stretch that needs it uses the installed face.
For example, a paragraph set with old-style figures can still use the selected size for words without digits when the requested face lacks those forms.
The pack builder marks the tested Latin letters, punctuation, and their typographic forms for light hinting and stem alignment.
For the remaining glyphs FreeType loads the outline without hinting and the reader skips stem alignment.
This avoids allocating more script tables or exceeding the stem buffers on intricate symbols.
Preview batches, layout, and drawing consult the same [hint map](fonts.md#reading-a-complete-face-plan).
During drawing the worker reuses the 8 KiB layout scratch buffer for packed pictures.
The host test `BuiltinPack.MeasuresAndDrawsEveryMappedGlyphInTheReaderWorkspace` compares measurements with rasterized bounds at 18, 30, and 47 px in all ten faces.
Soft hyphens and word joiners (U+2060 and U+FEFF) keep their line-breaking behavior and take no glyph slots.
They interrupt ligatures.
A stretch with uncomposed marks, directional controls, variation selectors, or too many glyphs for one selection can still fall back to installed glyphs at a different size.

The small profile assigns the first 128 picture handles to resident slots, keyed by family, font checksum, pixel size, and file glyph.
On 32-bit devices the verified width and height supply the picture length, keeping each entry at 32 bytes.
This leaves room for 16 more retired pictures without reducing the space for ink.
A late request on a crowded page can claim one of those pictures through an extra handle.
Each entry carries the expected metrics through the gray pass.
The trial opens each file with misses once per resolution, borrows matching pictures from flash, and copies fresh ink into page memory if the store cannot take it.
It never erases a flash group while the panel may still read it.
The table and ink share 12 KiB of the existing 16 KiB allocation for the page's bitmaps.
If the handle table or ink fills, the panel can lend unused space from the placement list.
If a handle or a picture is unavailable, the panel draws a box at that glyph’s measured position and the trial reports a failure.
The renderer still tries the remaining glyphs.

### Keeping glyph pictures between pages on X4

Use the [four-size book and firmware](#page-pictures-across-four-sizes-on-x4) and repeat the same opening and resume for each body family.
Run both commands in each row, each followed by its own ` RESUME` boot.

| Glyph store | Body | Page only | Reuse across pages |
| --- | --- | --- | --- |
| Open | Serif | `BN-GLYPHS` | `BN-GLYPHS-HOT` |
| Open | Sans | `BN-GLYPHS-SANS` | `BN-GLYPHS-HOT-SANS` |
| Closed | Serif | `BN-GLYPHS-RAM` | `BN-GLYPHS-RAM-HOT` |
| Closed | Sans | `BN-GLYPHS-RAM-SANS` | `BN-GLYPHS-RAM-HOT-SANS` |

For the desktop comparison use `FontReader.ReusesFourSizesAcrossTurnsAndReloadsFlashOnResume` and `FontReader.ReusesFourSizesAcrossTurnsWithoutFlash`.
Check the same placements, text and illustration checksums, page boundaries, and saved place.
Start the flash comparison with a warm store to isolate the cost of reading it.

The `page pictures` trace counts `unique` handles and `ram` pictures on the current page.
The `reused` field counts requests served from RAM that a previous page populated.
The `resident` field includes current handles and any retired pictures still available.
The `bytes` field counts ink in RAM across both groups.
The `hits` field on `runtime page` includes RAM and flash hits.
On a freshly resolved page, subtract `reused` from `hits` to find the flash hits.

In each boot the first page should report zero reuse.
The illustrated page has 64 pictures and contains all 24 serif or 25 sans pictures of the following page.
After the illustrated page, expect every picture on later pages of this tour to come from RAM in the reuse modes.
On resume the reader starts with body text, so the turn back can reuse only that body's pictures.

On X4 the reuse modes keep resolved pictures in the same 12 KiB allocation.
The reader checks the measured metrics and the font identity before reusing a picture.
It resolves misses before copying mapped pictures into the remaining space.
When the table or ink buffer fills, it evicts pictures from the least recently used pages first.
The current page keeps its handles through the last panel pass.
An image that cannot fit in RAM can still use its mapped record until the panel clears the list.
Returning the page allocation for import or restarting the reader discards all retained ink.

### Large glyph pictures on X4

Use the [four-size build](#page-pictures-across-four-sizes-on-x4) with the flash picture store closed.
Run each row on a fresh boot, in order.
The RAM-only control draws each page from scratch.
The SD modes also retain pictures in RAM across turns and use compact FIFO measurements.

| Test | 32 px | 38 px |
| --- | --- | --- |
| RAM only | `BN-GLYPHS-RAM-32` | `BN-GLYPHS-RAM-38` |
| Cold | `BN-GLYPHS-RAM-SD-METRIC-FIFO-32 COLD` | `BN-GLYPHS-RAM-SD-METRIC-FIFO-38 COLD` |
| Resume | `BN-GLYPHS-RAM-SD-METRIC-FIFO-32 RESUME` | `BN-GLYPHS-RAM-SD-METRIC-FIFO-38 RESUME` |
| Reopen | `BN-GLYPHS-RAM-SD-METRIC-FIFO-32` | `BN-GLYPHS-RAM-SD-METRIC-FIFO-38` |

Compare each view with the flash-backed reference in `FontReader.BorrowsUnusedPlacementBytesForLargePagesAndReloadsThemFromCard`.
The page boundaries, placements, picture checksums, and illustration must agree.
Expect no failures or flash writes and a matching saved place.
The cold run should save all 64 pictures.
Resume and reopen should need no rasterization.

A `page ink: borrowed` line reports the bytes used by pictures at the end of the placement list, excluding any extra handles.
Those bytes also count toward `page pictures` RAM bytes.
Expect borrowing on the illustrated 38 px page.
The 32 px page needs extra space on a 64-bit host because its cache entries have larger pointers.
The panel can read borrowed pictures through the gray pass and keep them while saving to SD.
Clearing the page releases them, so returning to the illustrated page may read SD again.
Only pictures in the resident cache can survive that turn.
The [body retention trial](#retaining-body-glyphs-from-crowded-pages) can copy borrowed pictures there as the page clears.

### Pages with many distinct glyphs

Build `reader-book` and use the [four-size build](#page-pictures-across-four-sizes-on-x4) with `BN_RUNTIME_BOOK` set to the absolute path of `handles.epub` in the host build.
At 31 px the first page shows an illustration, three alphabets in different families, and the start of a paragraph.
The second page continues that paragraph.
Compare page boundaries, placement and picture checksums, and illustration with the `px31` properties of `FontReader.BorrowsUnusedPlacementBytesForLargePagesAndReloadsThemFromCard`.
The host reference uses flash and a large PSRAM profile with enough resident slots for every handle.

Run `BN-GLYPHS-RAM-HOT` to check RAM alone.
Then run `BN-GLYPHS-RAM-SD-METRIC-SIZE` and `BN-GLYPHS-RAM-SD-METRIC-SIZE-WIDE`.
For each SD command run three boots, appending ` COLD`, ` RESUME`, and then nothing.
Check the first refresh, turn back to the first page, reads and hits in `card glyphs`, and measurement and drawing opens in `run faces`.
The first page should have 193 distinct pictures, 65 extra handles, and no missing glyphs on X4.
The second needs only 24 handles.
Clearing the first page releases its extra handles and borrowed ink, so even a warm turn can require SD reads.

The `page handles` trace reports handles beyond the profile’s table and the placement bytes they use.
The source borrows a pointer table and blocks of 16 entries as needed, up to 32 blocks if space permits.
The source looks up repeated glyphs in the same hash chains as resident glyphs.
The panel reserves the current placement before it lends the source any bytes.
Further placements and bitmap data share the remaining space.
Extra entries participate in flash lookup, SD loads, and delayed saves.
Only a resident slot can join the eviction list.
The 3,072-placement limit still applies.

The `-WIDE` comparison requests a 3 KiB `BNM5` snapshot with room for 250 measurements.
It uses the same records and checks as the 2 KiB `BNM4` snapshot.
Four bytes at the end of the wider RAM buffer remain unused.
On X4 it falls back to 2 KiB if the extra space would reduce the decoder or font worker below its minimum.
The two sizes use the same per-size filenames and reject each other’s snapshots.
A cache miss can still require opening a font for measurements even when all pictures are available.

### Batching measurements on X4

Use the same build and card as [Pages with many distinct glyphs](#pages-with-many-distinct-glyphs).
Compare `BN-GLYPHS-RAM-SD-METRIC-SIZE-WIDE` with `BN-GLYPHS-RAM-SD-METRIC-SIZE-BATCH`.
Both commands request the same 3 KiB snapshot and keep the flash glyph store closed.
For each command use ` COLD`, ` RESUME`, and no suffix on separate boots.
A cold boot clears the trial SD picture file and the per-size measurement files.
Compare the time to the first full refresh, `run faces`, `measure opens`, and the page checksums.
Repeat the cold comparison with `pictures.epub` for an illustrated page with shorter runs.

The pager and drawer can preview up to 128 bytes in one style.
When even an empty selection cannot hold the preview, `-BATCH` collects the missing measurements before the next word needs them.
It also does this when the preview cannot extend one of several tables for the same family and size and all slots are in use.
It uses the same glyphs as the ordinary selection, including spaces, the hyphen, the x-height reference, glyph zero, and ligatures.
The trial keeps up to 128 distinct missing file glyph numbers on the caller’s stack.
It skips an incomplete list or an unavailable cache.
If every measurement is present, the preview needs no worker.
Otherwise the worker opens the file once at the requested size, measures the list, and returns the workspace to the decoder.
Only successful measurements enter the cache.
An ordinary stretch still needs a complete layout table before it can use the face.
The preview leaves existing tables in place, so the table limit and fallback rules stay the same.

The `measure opens` trace lists measurement opens by family and the number of glyphs measured in completed batches since the previous page.
The total in `run faces` includes these opens and the worker time includes the batches.
Compare `metric cache` for snapshot size in glyphs and available primary bytes.
The specimen should use one batch per alphabet on a cold boot and none on a warm boot.
Check that the illustrated control needs no batch.

### Retaining body glyphs from crowded pages

Use the [batching comparison](#batching-measurements-on-x4) with `handles.epub`.
Run `BN-GLYPHS-RAM-SD-METRIC-SIZE-BATCH` and `BN-GLYPHS-RAM-SD-METRIC-SIZE-KEEP` on the same build.
Run each with ` COLD`, ` RESUME`, and no suffix on separate boots.
Both use batched previews, per-size measurements, and SD pictures, with the flash glyph store closed.
Repeat with `pictures.epub` to check a smaller illustrated page.

In `-KEEP` the viewer supplies the body family and size at resolution.
If the page has extra handles or borrowed ink, the cache gives those body pictures priority when the panel clears the page.
It keeps their entries pinned while it retires the other entries in reverse placement order.
This favors the opening glyphs on a turn back.
It makes room for the group before filling gaps, moving the keys of extra entries to resident slots and copying only the ink that the panel lent it.
A picture already in cache RAM keeps its blocks.
The cache never keeps a pointer into the placement list or a flash view after the page clears.
The same slot and byte limits still apply, so eviction or fragmentation can prevent reuse.
Boards with more resident slots than page handles can reuse a retired picture even when the new page needs an extra handle for it.

Compare `reused` in `page pictures` and the number and bytes of `card glyphs: load` reads.
A page served entirely by RAM needs no load line.
The three-alphabet page puts the body after the first 128 distinct glyphs.
Check that the following page reuses all 24 body pictures on each forward turn and that the cold opening still saves all 193 pictures.
A resume starts on the second page with empty RAM.
Compare the turn back separately because early placements can evict the previous page’s pictures before the same body text appears.
Check the same placement, picture, illustration, and saved-place comparisons as in the batching trial.

### Font memory budgets

The built-in mixed-family trial selects a profile from the amount of PSRAM available to ordinary heap allocations.
Read `font budget` in the trace for the profile the trial allocated.
The `indexes` field reports how many directory and range sectors the trial can cache in RAM.
The picture budget includes handles, resident entries, a hash index, an allocation bitmap, and the ink itself.
A page can run out of ink before it reaches the handle limit.

| Heap PSRAM | Picture budget | Resident page handles | Resident slots | Measurement slots | Glyphs per slot |
| --- | --- | --- | --- | --- | --- |
| Under 2 MiB | 12 KiB | 128 | 144 on 32-bit, 128 on 64-bit | 3 | 40 |
| 2 to under 4 MiB | 256 KiB | 512 | 1,024 | 8 | 64 |
| 4 to under 8 MiB | 512 KiB | 1,024 | 2,048 | 16 | 64 |
| 8 to under 16 MiB | 1 MiB | 2,048 | 4,096 | 24 | 64 |
| 16 MiB or more | 2 MiB | 3,072 | 8,192 | 32 | 64 |

The larger profiles own their picture memory and leave all 16 KiB of the viewer's memory for bitmaps available.
They allocate measurement tables of 4 KiB per slot plus the faces and selections.
If an allocation fails, the trial releases the partial profile and tries the next smaller one, down to the X4 profile.
On boards with PSRAM the trial also reserves 80 KiB for the worker's scratch space and keeps its 28 KiB stack in internal RAM.
X4 continues to borrow the decoder workspace.

Handles are assigned in placement order.
The first handles pin slots in the resident cache, up to the profile’s limit.
Looking up a picture follows one hash chain.
Resolving a page walks only its handles.
Clearing the page discards flash references and puts retained RAM pictures at the back of the eviction list.
Ink uses contiguous runs of eight-byte blocks.
Eviction frees blocks without moving any other glyph.
If pinned pictures leave only small gaps, a large picture may still need a flash view.

Run `FontReader.ReusesFourSizesWithIndependentPsramStorage` to repeat the X4 page comparison with the 8 MiB profile on the host.
`FontReader.KeepsTwentyFourFamilySizePairsInEightMiB` checks measurement reuse and replacement.
`FontReader.PinsOnePageWhileEvictingFromThousandsOfResidents` fills the resident index and checks pinning at capacity.
For a PSRAM build use the built-in trial switches above with `tools/idf --board t5` or `tools/idf --board eegoreada4` and a separate build directory.
Compare page checksums only between runs with the same panel geometry.

### Reusing glyphs from the SD card

Use the [four-size X4 build](#page-pictures-across-four-sizes-on-x4) with the version 7 pack and a warm flash store.
Run the commands in each column from top to bottom, with a new boot for each command.

| Comparison | Serif | Sans |
| --- | --- | --- |
| Empty SD cache, flash closed | `BN-GLYPHS-RAM-SD COLD` | `BN-GLYPHS-RAM-SD-SANS COLD` |
| Resume from SD, flash closed | `BN-GLYPHS-RAM-SD RESUME` | `BN-GLYPHS-RAM-SD-SANS RESUME` |
| Resume with joined reads | `BN-GLYPHS-RAM-SD-JOIN RESUME` | `BN-GLYPHS-RAM-SD-JOIN-SANS RESUME` |
| Reopen from SD, flash closed | `BN-GLYPHS-RAM-SD` | `BN-GLYPHS-RAM-SD-SANS` |
| Reopen with joined reads | `BN-GLYPHS-RAM-SD-JOIN` | `BN-GLYPHS-RAM-SD-JOIN-SANS` |
| Warm flash ahead of SD | `BN-GLYPHS-SD` | `BN-GLYPHS-SD-SANS` |

Each pair of resumes starts and ends on the second page.
Compare the two read modes in one build against the same SD file.
Reverse their order for sans.
Skip the last row if the flash store is empty.

`COLD` removes only `/.bn-sizes/glyphs.bin` in addition to the usual test book setup.
The SD modes retain pictures between pages.
The reader checks RAM and flash first and opens the SD cache only for remaining misses.
The reader copies matching SD pictures into RAM before returning the transfer buffer.
FreeType draws any missing pictures.
When flash cannot take a new picture, the reader holds it in RAM and can write it to the card after refresh starts.
The panel allows one group per background step.
A failed save or a page change stops the remaining writes.

Compare placements, pictures, illustrations, boundaries, and the saved place with the desktop tests `FontReader.RestoresFourSizesFromCardWithoutFlash` and `FontReader.RestoresFourSizesFromCardWithPsram`.
For joined reads use `FontReader.JoinsCardReadsOnX4` or `FontReader.JoinsCardReadsOnA4`.
The A4 test uses a 552 by 768 portrait page at 238 pixels per inch.
On a cold opening expect 64 draws, followed by `card glyphs: save` lines totaling 64 saved pictures if the refresh lasts long enough.
Compare timestamps, since the trace records the full refresh interval when it ends.
On A4 the refresh starts with `hw/panel_power_on`, so a save can precede `hw/refresh_full`.
A warm opening should load 64 pictures with zero draws.
A resume loads just the body glyphs first and the rest on the turn back.
With all pictures in RAM or flash there should be no `card glyphs` lines.
The `runtime page` hit count includes all three sources.
The `written` field there counts flash bytes only.
The card trace reports file reads, bytes read, hits, saved glyphs, bytes written, pending glyphs, and elapsed microseconds per operation.

The `card index` trace reports how many index sectors came from RAM and how many picture groups the operation read or saved.
For loads, `joined` counts transfers that include both a range index and the adjacent group.
`unused` counts the extra bytes when no requested pointer in a valid index matches the adjacent group and its length.
Compare the total bytes and elapsed time as well as the read count.
For saves, `payload` counts bytes in the glyph records and `padding` counts unused bytes in their last sector.

Record the longest individual save as well as the total save time.

#### SD cache layout

The `BNC4` file grows on demand up to 8 MiB by default.
The caller can change the byte budget independently of PSRAM.
Sector numbers occupy 16 bits, so the largest supported file has 65,535 sectors of 512 bytes.
The smallest budget holds the header, eight initial directory sectors, a range index, and a 4 KiB group.
The trial borrows 5,632 bytes of workspace for one header, one directory sector, one range index, and one group.

1. The first sector holds the format, raster rules, file length, next write position, generation, and directory map.
   The map uses seven low bits of a range tag to select one directory sector.
   Each tag identifies a font checksum, family, size, rules, and range of 128 consecutive file glyph numbers.
2. Eight initial directory sectors follow.
   Each holds up to 82 tags and their range index positions.
   The initial bucket identifies the low three bits of each tag.
   The entry uses those bits for the length of the adjacent picture group in sectors minus one.
3. Each range index holds one entry per glyph.
   An entry gives the first sector and length of its picture group.
   An empty entry requires no picture.
4. A group takes one to eight sectors and contains pictures for one range.
   Each record contains the file glyph number, a length, eight metric bytes, and the picture.

A lookup checks the header and reads at most one directory sector, one range index, and one picture group for a single glyph.
The reader shares a group read among all requested glyphs in that group.
By default the reader reads the index and pictures separately.
With `-JOIN`, when a range has at least two unresolved glyphs and its index is absent from RAM, the reader can fetch the index and its newest group in one transfer.
The length hint must fit within the file.
The reader checks the index and a requested pointer before using the adjacent bytes, then reads any older groups it needs.
A single missing glyph in a known range with an empty entry still costs at most three 512-byte reads.
The small memory profile releases all indexes after the operation.
The larger profiles can keep 16, 32, 48, or 64 directory and range sectors in RAM, respectively.
An allocation failure leaves lookup available directly from the card.
The reader discards the cached sectors when it writes or sees a new file generation.

The writer appends a range index and its new group together.
When inserting a new tag into a full directory sector, it can split the entries by the next unused tag bit.
It keeps the incoming tag in the original sector and appends at most one other sector.
That write reuses the range index buffer.
The writer updates the original directory sector and header and syncs the file.
If the file has no room to grow or the map already uses all seven bits for that bucket, the new tag replaces the oldest assignment.

The header lists up to 120 added directory sectors in file order.
When the ring wraps, the writer uses this list to skip those sectors without reading the file again.
It always leaves room for the largest index and picture pair before the first added directory sector.
A wrap or a power cut can leave older pointers in the file.
The header, directory sectors, range indexes, and groups each have their own CRC-32.
The reader checks offsets and lengths before reading and verifies full identities, record bounds, measured metrics, and picture sizes before using the ink.
A collision or stale pointer can cost a miss.
The reader draws missing glyphs from the font, and the next save can replace a damaged or incompatible file.

#### Comparing SD directory growth

`FontReader.MeasuresSparseCardCoverageAcrossBuiltinSizes` saves the first visible glyph in each range of each built-in file at 22 through 38 px.
It reads them all again without saving and compares a fixed directory of 656 slots with one that splits full sectors.
Compare reachable ranges, file size, lookup reads and bytes, and total bytes written.
A hit reads both the index and the picture, so more hits can raise the total bytes read.
`FontReader.KeepsProseReadsAndWritesUnchangedUntilADirectorySectorFills` repeats a short passage at all 17 sizes and compares the files and transfers before a split.
`FontReader.ProtectsSplitDirectorySectorsOnWrapAndRejectsInterruptedGrowth` checks wrap, damaged headers, and power cuts.

On X4 use the same illustrated page and per-size measurements for each of these commands.
For each command run three boots in order, appending ` COLD`, ` RESUME`, and then nothing.

| Command | Directory behavior |
| --- | --- |
| `BN-GLYPHS-RAM-SD-METRIC-SIZE-FIXED` | Keep the initial eight sectors |
| `BN-GLYPHS-RAM-SD-METRIC-SIZE` | Split a full sector when adding a new tag |
| `BN-GLYPHS-RAM-SD-METRIC-SIZE-SPLIT` | Try to split on the first collision so the small page exercises growth |

Only the last command should report nonzero `splits` on this page.
Compare `card glyphs` reads, bytes, longest save, and time to first refresh.
Check the page boundaries and checksums against `FontReader.RestoresPicturesAfterSplittingTheDirectory`.
A warm open should reuse all 64 pictures and require no saves.

### Reusing measurements on X4

Use the [four-size build](#page-pictures-across-four-sizes-on-x4) and run each command on a new boot with the same font partition.
Both columns use joined SD picture reads and keep the flash picture store closed.
The control has the three live layout tables.
The second column also caches individual measurements.

| Test | Control | With measurements |
| --- | --- | --- |
| Cold | `BN-GLYPHS-RAM-SD-JOIN COLD` | `BN-GLYPHS-RAM-SD-METRIC COLD` |
| Resume | `BN-GLYPHS-RAM-SD-JOIN RESUME` | `BN-GLYPHS-RAM-SD-METRIC RESUME` |
| Reopen | `BN-GLYPHS-RAM-SD-JOIN` | `BN-GLYPHS-RAM-SD-METRIC` |

Run each row from left to right, then repeat from right to left with `-SANS` on each command name before the space.
Both cold commands remove the trial glyph file.
Only the cold measurement command also removes `/.bn-sizes/metrics.bin`.
Both resumes finish on the second page.
Compare all views with `FontReader.RestoresMeasurementsAndPicturesAcrossTurnsAndResume`.

On X4 the trial borrows 2 KiB from the [reader workspace](import-memory.md#reader-workspace) when the picture decoder releases its memory.
On boards with PSRAM this mode reserves the last 2 KiB of the existing 80 KiB worker buffer instead.
The [wide comparison](#pages-with-many-distinct-glyphs) requests 3 KiB on both profiles.
The worker still has room for its stack, task control block, scratch buffers, and at least 64 KiB for FreeType.
When measurements are available, a task with an 8 KiB stack first tries to build the tables without opening a font.
Only a miss starts the full FreeType task, reusing the same stack storage and control block after the first task has stopped.
The stack peak reported for drawing still measures the full task.
Measurement uses the outline buffers alone.
Drawing can reuse the kerning scratch space for pixels, so neither needs the standalone paragraph check’s 512-byte pixel buffer.
The reader can reuse these bytes for an import.
Without spare space the trial can still measure with FreeType.

A `BNM4` snapshot contains a 16-byte header, thirteen 32-bit font checksums, and up to 165 records of 12 bytes each.
The header holds the format, raster rules, entry count, replacement cursor, pending flag, file count, body size, and CRC-32.
Each record holds the file glyph number, pixel size, file slot, and eight bytes of measurements.
A new snapshot includes only occupied rows, so one measurement takes 68 bytes on the card.
The reader checks the file length against the count and verifies the CRC over the bytes on disk.
It also accepts a checksummed image of the entire RAM buffer.
Glyph zero, spaces, and ligature outputs can have entries even when the page has no corresponding picture.
The cache skips glyph IDs above 65535 and sizes above 255 px.
A new file beyond the ten slots clears the cache so a slot never names the wrong font.

The interactive reader and `BN-RUNS-SD` trials first try layout with the measurements already in memory and in flash.
Only a miss needs the SD snapshot.
After the worker returns its workspace, the reader loads that file once for the active size and retries the selection.
A preview that finds missing glyphs checks its list again after loading the snapshot.
The SD-only controls read the snapshot before the first layout request.
A missing, stale, or damaged snapshot starts an empty cache.
The worker can rebuild a selection from the cached measurements, the line metrics in the font partition, and the plan’s kerning and ligature tables.
The interactive reader and `BN-RUNS-SD` comparisons look up common measurements in the [font partition](fonts.md) first.
The index covers printable ASCII, common punctuation, and ligatures, including the space, x, hyphen, and missing glyph used by every selection.
These measurements need no RAM snapshot rows, writable flash, or SD writes.
The remaining measurements can come from the snapshot or the header of a flash picture.
The file checksum, glyph number, pixel size, and raster rules must match, and the reader verifies the record and picture length.
A hit leaves the snapshot alone, so the limited slots remain available for glyphs without pictures, including unplaced ligature alternatives.
A measurement lookup never reads individual pictures from SD.
On a miss it opens FreeType and measures only the missing glyphs.
Resolving the pictures for a page schedules at most one save of a changed snapshot.
The panel gives the trial time to save it after refresh starts.
Measurements added by lookahead after that save stay in RAM until the next page.
A restart before then can repeat speculative work, but the saved measurements for the visible page are already on the card.
A write failure leaves the RAM entries usable.

Check `metric cache` for load and save status, entry count, available primary bytes, transfer time in microseconds, and body size.
A `body` value of zero identifies a shared snapshot.
In `run faces`, `cached` counts table rebuilds that avoided opening FreeType.
A ready table needs no rebuild.
Compare `measure opens` and `draw opens` separately, including the turn back to the illustrated page.
With both files warm the fixture should need zero opens of either kind.

### Retaining measurements across family and size changes

Use the same build and compare these three command prefixes.
All three use the same 2 KiB snapshot format.

| Command | Replacement |
| --- | --- |
| `BN-GLYPHS-RAM-SD-METRIC` | FIFO with the original 127-entry limit |
| `BN-GLYPHS-RAM-SD-METRIC-FIFO` | FIFO with 165 entries |
| `BN-GLYPHS-RAM-SD-METRIC-CLOCK` | Second chance with 165 entries |

For each prefix, run seven boots in order.
Append ` COLD`, `-SANS`, nothing, `-SANS`, `-28`, nothing, and ` RESUME`.
Only the first boot clears the trial files.
The first four boots alternate serif and sans at 31 px.
Together the two openings use 158 measurements, including ten shared by both families.
The larger caches should reopen both without measurement opens or snapshot writes.
The fifth boot changes the serif size to 28 px and forces eviction.
Check the return to 31 px and resume separately.
Compare the first refresh time, the number of measurement opens, and the number and duration of saves.

A hit in the second-chance cache sets a bit in the file slot.
When the cache fills, the replacement cursor clears that bit and passes over the entry once.
A hit alone never schedules a save, so the trial persists these bits only when it adds a measurement.
`FontReader.SharesMeasurementsAcrossBooksAndSizeChanges` compares page placements and pixels across these policies and the per-size trial with two EPUBs and five body sizes.
It uses the simulated flash store for pictures so the 32 px page can fit on a 64-bit host.

### Keeping measurements for each body size

Compare `BN-GLYPHS-RAM-SD-METRIC-FIFO` with `BN-GLYPHS-RAM-SD-METRIC-SIZE`.
For each command, run seven boots in order.
Append ` COLD`, `-28`, nothing, ` RESUME`, `-28`, `-SANS`, and nothing.
The default is 31 px serif.
Check the return from 28 px to 31 px, the resume, the second visit to 28 px, and the switch back from sans.
Compare `measure opens`, `draw opens`, time to first refresh, and the number and duration of successful measurement reads and writes.
The reader transfers the 56-byte header and dictionary plus 12 bytes per populated row, up to 2 KiB.
Compare cold starts separately because they also remove trial files.

Both modes use one 2 KiB FIFO in RAM.
`-SIZE` stores each body size in its own file from `/.bn-sizes/m22.bin` through `/.bn-sizes/m38.bin`.
It creates files on demand for up to 34 KiB of data plus filesystem overhead, or 51 KiB with 3 KiB snapshots.
All families and CSS sizes measured at the selected body size share that file across books.
The header identifies the body size so the reader rejects a misplaced snapshot or workspace bytes from another size.
If the reader reuses the workspace before a deferred save, it can measure missing glyphs again.

` COLD` removes the trial picture file and the selected mode’s measurement files.
For `-SIZE` it clears all 17 size paths and leaves `metrics.bin` alone.
For `-FIFO` it clears `metrics.bin` and leaves the size paths alone.

### Checking runtime fonts across books

The `RuntimeCoverage` tests of `bn-reader-coverage` open the EPUBs in `corpus/` in the book viewer with the built-in font files.
The first of them reads every book twice: with the display and the memory of an X4, and with the display of a T5 and 8 MiB of PSRAM.
`ctest --preset host-release` runs this test too, with text shaping only if the build has `BN_SHAPING_CHECK`.

```sh
cmake --preset host-release -DBN_SHAPING_CHECK=ON
tools/queued cmake --build --preset host-release --target bn-reader-coverage
tools/queued --cores 1 build/host-release/tests/bn-reader-coverage --gtest_filter='RuntimeCoverage.*'
```

Each book starts alone on its card, and with an empty glyph store.
The test shows up to 100 pages, and waits until the viewer has saved the place.
Then it restarts the viewer with nothing in RAM, and opens the book again.
It fails unless all of this is true:

- on every page, each glyph from a font file has a picture;
- after the restart, the viewer shows the same place and the same pixels;
- every shaped word has ink ([Memory for shaped words](fonts.md#memory-for-shaped-words));
- the viewer shapes text in the Hebrew and the Arabic book;
- Barlow stands in for a font file only in the Chinese book, because the partition has no font for Chinese.

In each run, the test prints a line for each book, and then a line of totals.
A line counts the glyphs of the book's text that came from font files (`runtime`), those of them in shaped words (`shaped`), and those that came from Barlow (`fallback`), and the words without ink (`unpainted`).
The test turns no pages of `svg-in-spine.epub`, which has no chapter that the viewer can show, and fails if the viewer says the same of another book.

Without `BN_SHAPING_CHECK`, the viewer shapes no text, so the test also lets Barlow stand in for Hebrew and Arabic.
The limits on a shaped word and a line come from the build, and are the same in both runs: add `-DBN_COMPACT_BOOK_FONTS=ON` for those of a device without PSRAM.

The second test reads *Dream of the Red Chamber*, the Chinese book, with the [font file for Chinese](fonts.md#chinese-japanese-and-korean-text) on the card.
To run it, build with `BN_SHAPING_CHECK`, and set the environment variable `BN_CJK_PACK` to the path of that file.
It reads the book three times: as an X4, as an X4 that has separate memory for the glyphs of shaped words, and as a T5 with 8 MiB of PSRAM.
It prints the most bytes that those glyphs used on one page (`peak`).
On an X4, the glyphs of a dense page do not fit, so the test requires ink for every word only in the other two runs.

### Measuring metric seed coverage across books

The optional `bn-reader-coverage` test uses the default Noto and Courier Prime image.
It opens each EPUB in `corpus/` on its own simulated card with the X4 page dimensions, 8 px margins, and the 30 px serif.
Build it with the default font and test options.

```sh
cmake --preset host-release
cmake --build --preset host-release --target raster-fonts bn-reader-coverage
build/host-release/tests/bn-reader-coverage --gtest_filter='ReaderCoverage.*'
```

For each book the viewer walks up to 100 pages, stopping at a repeated position.
It records the opening page (`open`), the first page with a body glyph (`text`), and the first with at least 200 body glyphs (`dense`).
These groups overlap.
The count excludes glyphs in the header and footer.
At pages 2, 5, 10, and 20 (`early`) and every tenth page from 30 to 100 (`later`), the test waits for the viewer to save the place and starts it again.
It checks the stored place and both page boundaries after each restart.

It disables drawing ahead, layout during refresh, and background import, as the illustrated X4 trial does.
The test keeps the installed layout and records paragraph requests up to the point where the viewer resolves each page's glyphs.
Requests during idle layout count toward the following page.
The test scores each page with only the initial selection, without carrying extra measurements from earlier pages.
It checks the fixed seed against the reader's reuse decision for every eligible paragraph.
The first miss with a free workspace would start a worker.
The test predicts whether a page needs that first worker, without timing the worker or predicting how many times it runs.

- `none` counts pages with no paragraph offers and `excluded` counts pages whose offers were all ineligible.
- `eligible` counts pages with at least one eligible offer.
  These split into `covered` (the seed covers all eligible requests), `blocked` (all misses occurred while the workspace was busy), and `worker` (at least one miss with the workspace free).
- `offers` and `ineligible` count eligible and excluded paragraph requests respectively.
- `one-short` counts pages that lack exactly one distinct glyph.
  The missing glyph list counts each missing plan index once per page, including substitutions that a line break could use.

The frequency comparison holds out one source collection at a time.
Each distinct index requested on an opening or resumed page from the other collections gets one vote for that page.
The test ranks indices by descending votes and breaks ties by plan index.
It starts with glyph zero, space, x, and the hyphen and adds each candidate with the letters and substitutions it requires.
It builds the actual layout tables and skips a candidate if the selection exceeds the glyph limit, the fixed seed file size, or the fixed sample's UTF-8 byte count.
Only the held-out collection contributes results for that selection.
The paired restart counts for each collection show how often both seeds covered every eligible request, how often only the fixed seed did, and how often only the learned seed did.
A change to where pages break moves the restarts, so compare only counts from the same layout code.

On restarts the `visible` rows count source characters inside body line ranges, including spaces and excluding picture placeholders and added hyphens.
The tool matches each offer to a paragraph on the page by its text, so an offer from beyond the page or a repeated one adds no visible text.
An offered paragraph gets the first restriction the reader reports or `eligible`.
The `first-rejected` counts name the first unsupported code point in each such paragraph, including text outside the visible lines.
Paragraphs with the same text count once per restart.
For unoffered blocks, the test checks block kind, continuation, drop cap, inline picture, link, style changes, and split text in that order.
`split-text` means multiple text items without those other features.
A long paragraph can cross a storage boundary even when its style never changes.
`table-row` means a plain paragraph in a table row that the pager lays out side by side.
The `none` and `excluded` columns assign each restart without eligible text to the reason covering the most visible characters, breaking ties alphabetically.
`no-text` means no source characters were on the page and `other` leaves an unexplained omission visible.

The `page-specific` row estimates how often perfect knowledge of the restored page could avoid the first worker.
It builds one selection for all eligible requests, including lookahead, and verifies its indices against the individual requests.
`tables` counts selections that fit the fixed seed budget with a checksum.
`indexed` adds two bytes per plan index, with `gained` and `lost` relative to the fixed seed.
This is an upper bound for this encoding.
It excludes record metadata, validation, writes, and loading time and saves nothing on the device.
