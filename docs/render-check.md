# Drawing glyphs from font files on a device

The book viewer draws a book's text from [font files in the fonts partition](fonts.md#built-in-font-partition).
Drawing a glyph with FreeType is slow on a device, so the viewer caches bitmaps and measurements in RAM, in flash, and on the card.
This document describes the caches, and the firmwares and host tests that check them.

Two terms come from [Fonts](fonts.md#built-in-font-partition): the *font worker* is the short-lived task that runs FreeType, and a *plan* is a font file's table of characters, kerning, and ligatures.
A *raster face* has bitmaps that `bn-font` drew in advance, at one size.

The normal firmware contains none of these checks.
Each needs its own build option:

- The [render check](#the-render-check) (`BN_RENDER_CHECK`) checks whether a device draws the same bitmaps as `bn-font`, and times each step.
- The [paragraph check](#the-x4-paragraph-check) (`BN_PARAGRAPH_CHECK`) times the measurement, the layout, and the drawing of a few passages.
- The [interactive reader](#interactive-reader-on-x4) (`BN_LIVE_FONTS`) opens the books on the card, with separate settings, places, and caches.
- The [scripted reader](#built-in-fonts-on-x4) (`BN_GLYPH_TRIAL`) turns the pages of a sample book, with the caches that you select.

The [shaping check](fonts.md#multilingual-shaping-check) tests text in other scripts.

## The render check

The render check (`tools/font/render_check.h`) draws the printable ASCII characters of each font file, at each size, in several passes.
It calls the same `DrawGlyph()` as `bn-font build` and the book viewer (`fonts/glyph.h`).
The check times the four steps of that function: FreeType's light hinting, the stem alignment, FreeType's rasterizer, and the reduction to four levels of ink.

The check also draws the glyphs in batches, and fails if a batch's bitmaps differ from those of single glyphs.
A batch performs each step for several glyphs before the next step, which keeps the step's code in the processor's cache.
The book viewer draws one glyph at a time.

### On a desktop

```
$ bn-font render-check --sizes 30 NotoSerif-Regular.ttf
...
render check: NotoSerif-Regular.ttf at 30 px: later passes, 94 glyphs: 11 us a glyph (hinting 4, stems 2, rendering 4, levels 0).
...
render check: NotoSerif-Regular.ttf at 30 px: stems aligned in 40 of 94 glyphs; pictures 7325 bytes; checksum 3aadcb87.
...
render check: NotoSerif-Regular.ttf at 30 px from U+0021: a0306edb 39c99042 a25efd45 80866af1 fa0aac67 36dec5ad c5f6ad25 7d52a113
...
```

`--sizes N,N...` sets the sizes in pixels, and `--passes N` the number of passes.
With `--sets`, `--all`, or `--list` (below), `--plain-fallback` leaves the glyphs that the hinter assigns to no script unhinted.

A device that draws the same bitmaps as `bn-font` logs the same checksums.
Compare the lines that end in a checksum, and the lines with `from U+`.

### On a device

The check builds only for the X4 and the X3, because it reads the cache counters of their processor.
It runs at startup and logs to the console.

```
tools/idf --device x4 -DBN_RENDER_CHECK=ON "-DBN_RENDER_CHECK_FONTS=/a/Serif.ttf;/a/Sans.otf" build flash
./build/host/tools/trace/bn-trace | tee render.log
tools/idf --device x4 -DBN_RENDER_CHECK=OFF build flash          # back to the normal firmware
tools/idf --device x4 -DBN_FONTS_IMAGE="$PWD/build/host-release/builtin/fonts.bin" fonts-flash
```

Flashing the check replaces the fonts image with the font files, so flash the fonts image again afterward.

`-DBN_RENDER_CHECK_SIZES=22;30;38` sets the sizes, and `-DBN_RENDER_CHECK_RUNS=check;writes` selects the runs:

| Run | On a desktop | What it does |
|---|---|---|
| `check` | no option | Draws ASCII in several passes, as described above |
| `sets` | `--sets` | Draws ASCII and other Latin characters, in order and shuffled |
| `spread` | `--sets` | Draws glyphs from the whole font |
| `all` | `--all` | Draws every glyph |
| `list` | `--list` | With `all`: also logs each glyph's measurements and checksum |
| `profile` | none | Samples the address that the processor executes while it draws ASCII |
| `region` | `--resident N` | Keeps a face open with FreeType's memory in one block |
| `writes` | none | Times erases and writes of the last MiB of the fonts partition |

`sets`, `spread`, `all`, and `profile` compare single glyphs with batches (`tools/font/glyph_trials.h`).
A set's checksum must be the same for every order and batch size.
On a device, the log also shows the average number of processor cache misses per glyph, in tenths.
If a device's checksum differs from the desktop's, compare the lines of `list` to find the glyphs.
For `profile`, find the function at each logged address with the toolchain's `nm`.

On a device, `spread` is the last run that draws, because it can stop the firmware.
FreeType's hinter allocates tables for each script that it meets, and a whole font's tables can fill an X4's heap.

`writes` also logs the longest delay of ESP-IDF's timer task, which reads the buttons.

Three options place code in RAM, to show how much of a step's time the processor spends on fetching code from flash:

- `-DBN_RENDER_CHECK_STEMS_IN_RAM=ON` places the stem alignment.
- `-DBN_RENDER_CHECK_FREETYPE_IN_RAM=autofit;ftbase` places source files of FreeType.
- `-DBN_RENDER_CHECK_FUNCTIONS_IN_RAM=autofit:af_latin_hints_apply;...` places single functions.

### A face kept open in one block

`region` and `--resident` measure the memory that FreeType needs for a face that stays open (`tools/font/resident_face.h`).
`--resident N` draws N batches of 12 glyphs.
With `--latin`, the face also draws the font's characters from U+00A1 to U+024F.
`--region BYTES` and `-DBN_RENDER_CHECK_REGION` set the size of the block.
Without `--region`, `bn-font` gives FreeType no block, and its memory comes from the C library.

In the output for a block, `reached` is the smallest block that would have been enough.
It is larger on a 64-bit desktop than on a device.
If the block is too small, the face does not open, or FreeType stops the firmware.
The book viewer keeps no face open: its font worker opens a face for each job.

## FreeType on a device

The book viewer and the render, paragraph, and shaping checks contain FreeType.
`third_party/freetype/device.cmake` compiles the same release as the host build, with only the modules that a device needs.

It keeps the hinter's CJK and Indic parts.
The hinter assigns some glyphs to no script, such as small capitals, and hints them as CJK glyphs.
Without the CJK part, it would leave them unhinted.

`BN_FREETYPE_RENDER_POOL` sets the bytes of stack that the rasterizer works in: 4096 in the book viewer, and 16384 by default.
For a glyph that needs more, the rasterizer allocates memory and frees it after the glyph.

If you distribute a firmware that contains FreeType, you must credit the FreeType Project (`THIRD_PARTY.md`).

## The X4 paragraph check

This firmware compares two ways to prepare a font for a paragraph: measuring a complete small character set, or [selecting only the paragraph's glyphs](fonts.md#fitting-a-paragraph-in-the-workspace).
The book viewer selects.
The check draws each glyph once per passage, without a cache of bitmaps.

The check repeats three runs, in which each step prepares, lays out, and draws one passage:

- `full` measures a small character set in step 0, and has three steps.
- `subset` has the same three steps, and in each step measures only the glyphs that the passage adds.
- `default` uses the full character set, and adds three steps.
  Step 3 has accented Latin, and step 5 repeats the passage, which must need no new measurement.
  Step 4 mixes scripts, and uses a raster face (`fallback=1`).
  FreeType needs more tables for another script, and can stop the firmware if it cannot allocate them.

Build the firmware in a separate directory, so that a later build of the book viewer does not inherit the option:

```sh
cmake --preset host
cmake --build --preset host --target paragraph-sample
tools/idf -B "$PWD/build/paragraph" -DSDKCONFIG="$PWD/build/paragraph/sdkconfig" \
  -DBN_PARAGRAPH_CHECK="$PWD/build/host/paragraph.bin" -DBN_FREETYPE_RENDER_POOL=4096 build
tools/idf --device x4 -B "$PWD/build/paragraph" flash monitor
```

Flashing the check leaves the fonts partition unchanged.
The check does not use the panel or the card.
It logs `PASS` only if every checksum and count of measurements matches the host's, FreeType freed all its memory, and no allocation failed.
In the line of a step, times are in microseconds and sizes in bytes:

- `prepare_us`, `layout_us`, and `draw_us` are the times of the three parts.
  For step 0, add the run's `open_us`.
- `measured` counts new measurements.
- `scratch` and `tables` are the bytes used of two fixed buffers, `stems` and `picture` are the sizes of two others, and `peak` is the most that FreeType used.

All the memory comes from one block, slightly smaller than the X4's [primary workspace](import-memory.md#reader-workspace).
The result applies only to this font, this size, and these passages.
On a desktop, `e2e.FontParagraph` makes the same comparison.

## Interactive reader on X4

`BN_LIVE_FONTS` builds the book viewer with the library, the menu, and sleep, for the books in `/books`.
It writes its settings, places, library index, bundles, and caches to `/.bn-live`, so you can test a change on a card that someone reads from.
It does not [shape text or open a book's fonts](fonts.md#embedded-fonts-in-the-book-viewer).

It shares the glyph store in flash with the normal book viewer.
If your change draws glyphs differently, raise `kGlyphRules` (`fonts/glyph_rules.h`), or the normal book viewer will show the bitmaps that your build stored.

Build it without `BN_BOOK_TOUR` and `BN_BOOK_RESPONSIVENESS`:

```sh
cmake --build --preset host-release --target fonts
tools/idf -B "$PWD/build/x4-live" -DSDKCONFIG="$PWD/build/x4-live/sdkconfig" \
    -DBN_BOOK_VIEWER=ON -DBN_LIVE_FONTS=ON \
    -DBN_FONTS_IMAGE="$PWD/build/host-release/builtin/fonts.bin" build
tools/idf --device x4 -B "$PWD/build/x4-live" flash
```

Flashing the firmware preserves the fonts partition.
Use `fonts-flash` to install a new image: `fonts.bin` erases the glyph store, and `builtin/fonts-update.bin` preserves it.

Open a book, change the typeface or the size in the **Text** menu, turn a page, and wait until the viewer saves the place.
After a restart, the same passage must open with the same settings.

In the trace, `live placements` counts the glyphs from font files (`runtime`) and from the raster image (`installed`).
`live fonts` counts cache hits, glyphs drawn, and font opens.
If every cache has what the page needs, `measure opens` and `draw opens` are zero.

Build with `-DBN_TRACE_LEVEL=3` to add the event `font_fallback` and the spans `font_measure` and `font_limit`.
The event records text that the viewer could not draw from a font file.
Its `reason` is a number from `RunFaces::Fallback` (`fonts/runtime_face.h`), which explains each reason.

## Built-in fonts on X4

The scripted reader contains a sample book, and makes the same page turns each time you send the same command.
Many commands also switch off or change a cache, to show its effect (`app/firmware/main/font_policy.h`).

```sh
cmake --build --preset host-release --target fonts reader-book font_reader_tests
tools/idf -B "$PWD/build/x4-builtin" -DSDKCONFIG="$PWD/build/x4-builtin/sdkconfig" \
    -DBN_BOOK_VIEWER=ON -DBN_BOOK_TOUR=ON -DBN_GLYPH_TRIAL=ON \
    -DBN_FONTS_IMAGE="$PWD/build/host-release/builtin/fonts.bin" \
    -DBN_RUNTIME_BOOK="$PWD/build/host-release/menu.epub" build
tools/idf --device x4 -B "$PWD/build/x4-builtin" flash fonts-flash
```

`fonts-flash` with this image erases the glyph store, so leave it out if the image is already installed.

To send a command, reset the device over USB, wait for `BN-CACHE ready`, and write the command and a newline to the serial port within a second.
Each run needs a new reset over USB.

The firmware keeps its files in `/.bn-sizes` on the card, and shares the glyph store in flash with the normal book viewer.
A command without a suffix resets the book's settings and place, and shows pages 1, 2, 1, and 2.
With ` RESUME`, the viewer opens the book at the saved place, and shows pages 2, 1, and 2.
With ` COLD`, the firmware first deletes the command's caches on the card.
Only `BN-RUNS-SD-MENU` and the commands that begin with `BN-GLYPHS-RAM-SD` accept ` COLD`.

### The commands

Most commands have a form that ends in `-SANS`, which sets the body text in sans (`kComparisons` in `app/firmware/main/glyph_trial.cpp`).

| Command | Sample | What it tests |
|---|---|---|
| `BN-FACES` | none | Ten faces against checksums from `bn-font` |
| `BN-RUNS` | `runs`, `styles` | Three families, or every style, on one page |
| `BN-SCALED` | `scaled` | CSS sizes around a body size of 31 px |
| `BN-RUNS-SD`, `-22`, `-38` | `runs`, `edges` | The caches as the normal book viewer uses them, at 30 px and at both ends of the size range |
| `BN-RUNS-SD-MENU` | `menu`, `edges`, `symbols` | A change of typeface and of size in the Text menu |
| `BN-GLYPHS...` | `pictures`, `handles` | One cache against another (below) |

`BN-FACES` needs neither the card nor the panel.
It must log `BN-FACES ok`.
If the glyph store has the glyphs from an earlier run, it must also log `hit 8 drew 0` for each face.

`BN-RUNS-SD-MENU` opens the book in serif at 30 px, and selects sans and then 29, 31, and 30 px in the Text menu.
It then turns the page, and selects 31 px on the next page.
With ` RESUME`, it shows one page, which must have the saved typeface, size, and place.
For this command, ` COLD` deletes only the measurements for the three sizes, to show the cost of a new size with cached bitmaps.
No desktop test makes the same choices, so compare the checksums with those of an earlier run.
With `symbols.epub`, every symbol must come from a font file.

### Reading the result

A run must end with `picture trial: saved place matches`.
These lines of the trace describe each page:

- `picture trial: page` has the positions where this page and the next begin, and the illustration's checksum.
- `mixed page` has the checksums of the glyphs' positions (`placements`) and bitmaps (`pictures`), and `failed`, which must be 0.
- `runtime page` counts cache hits, glyphs drawn, and bytes `written` to flash.
- `run faces` and `measure opens` count font opens, and `cached` counts the tables that the worker rebuilt without FreeType.
- `page pictures` counts distinct glyphs, and those that an earlier page left in RAM (`reused`).
- `page handles` and `page ink` count memory borrowed from the panel's [list of placements](#large-glyph-pictures-on-x4).
- `card glyphs`, `card index`, and `metric cache` describe each transfer to or from the card.

Compare the positions, the checksums, and `runtime` with the desktop's.
To get the desktop's values, run the test for the same sample, and write the test's properties to a file:

```sh
build/host-release/tests/font_reader_tests --gtest_output=xml:build/runs.xml \
    --gtest_filter=FontReader.ResolvesBookRunsAcrossFamiliesAndReopensWithOnlyPictureHits
```

A property's name begins with the body typeface and the number of the page view, such as `serif1_`.
For `edges.epub`, the size follows the typeface (`serif22_1`).
For `handles.epub`, the name begins with the size and the number of the page view, counted from 0 (`px31_0_`).
A resumed run continues the numbers.
The checksums are decimal in the file and hexadecimal in the trace.

| Sample | Test in `FontReader` |
|---|---|
| `runs.epub` | `ResolvesBookRunsAcrossFamiliesAndReopensWithOnlyPictureHits` |
| `styles.epub` | `TurnsAndResumesWithEveryBuiltInStyle` |
| `scaled.epub` | `ScalesMixedFamiliesWithoutInstalledSizesAndResumes` |
| `edges.epub` | `ClampsCssSizesAndRendersBoldMonoWithoutInstalledReadingFaces` |
| `pictures.epub` | `KeepsFourSizes*`, `RestoresFourSizesFromCard*` |
| `handles.epub` | `BorrowsUnusedPlacementBytesForLargePagesAndReloadsThemFromCard` |

### Mixed reading families on X4

In `runs.epub`, a label in the other reading family and a code in monospace are beside the body text.
`styles.epub` adds bold, italic, and bold italic, and `scaled.epub` sets the label and the code at other sizes.
Every glyph of the text must come from a font file (`installed` must be 0).
A resumed run must not draw a glyph that flash already has.

`BN-RUNS` and `BN-SCALED` use flash alone, and discard the bitmaps in RAM with each page.
`BN-RUNS-SD` uses the normal book viewer's caches, and must show the same checksums.
With `-22` and `-38`, `edges.epub` has CSS sizes that the viewer clamps to the range of the font files.

### T5 font checks in memory

To run the scripted reader on a T5 with its panel off, build it with `tools/idf --board t5` in its own directory, and add `-DBN_T5_PANEL=OFF -DBN_T5_LIGHT=0`.
The viewer then draws each page into a frame in memory (`MemoryLevels` in `hw/t5/platform.cpp`).
This firmware never switches on the panel's high voltages.

The simulated refresh is shorter than a real one, so measure a page turn from the press to the start of the refresh.

To compare runs with full caches, send a command three times, and compare the last two runs.
Compare page checksums only between devices with the same panel size and density.

## The caches, and the trials that compare them

The viewer looks for a glyph's bitmap in RAM, then in the [glyph store](glyph-store.md) in flash, and then on the card.
It draws the glyph only if all three lack the bitmap.
[Measurements](#reusing-measurements-on-x4) have separate caches.

Each `BN-GLYPHS` command uses different caches, or changes how one of them works.
Commands with `-RAM` leave out flash, and commands with `-SD` add the card.
Run a command that begins with `BN-GLYPHS-RAM-SD` three times: with ` COLD`, with ` RESUME`, and without a suffix.

| Compare | With | Question | The normal viewer's choice |
|---|---|---|---|
| `BN-GLYPHS`, `BN-GLYPHS-RAM` | The same with `-HOT` | Keep bitmaps in RAM across pages? | Yes |
| `BN-GLYPHS-RAM-SD` | `BN-GLYPHS-RAM-SD-JOIN` | Read an index and its bitmaps in one transfer? | Yes |
| `BN-GLYPHS-RAM-SD-JOIN` | `...-METRIC` | Cache single measurements? | Yes |
| `...-METRIC` | `...-METRIC-FIFO`, `...-METRIC-CLOCK` | 127 entries, or 165 with FIFO or second-chance replacement? | FIFO |
| `...-METRIC-FIFO` | `...-SIZE` | One file of measurements for each body size? | Yes |
| `...-SIZE` | `...-SIZE-WIDE` | The larger measurement cache? | Yes |
| `...-SIZE-WIDE` | `...-SIZE-BATCH` | Measure a preview's missing glyphs in one job? | Yes |
| `...-SIZE-BATCH` | `...-SIZE-KEEP` | Keep the body text's bitmaps when [a page with too many glyphs](#pages-with-many-distinct-glyphs) closes? | Yes |
| `...-SIZE` | `...-SIZE-FIXED`, `...-SIZE-SPLIT` | Let the directory on the card grow? | When a sector is full |

`...-METRIC` is short for `BN-GLYPHS-RAM-SD-METRIC`, and `...-SIZE` for `BN-GLYPHS-RAM-SD-METRIC-SIZE`.
Both commands of a pair must show the same pages, with the same checksums.

### Font memory budgets

`FontBudget` (`fonts/glyph_cache.h`) chooses the sizes of the caches by the amount of PSRAM in the heap:

| PSRAM | Bitmaps | Handles | Entries | Measurement tables | Glyphs per table | Index sectors |
|---|---|---|---|---|---|---|
| Under 2 MiB | 12 KiB | 128 | 144 | 3 | 40 | 0 |
| From 2 MiB | 256 KiB | 512 | 1,024 | 8 | 64 | 16 |
| From 4 MiB | 512 KiB | 1,024 | 2,048 | 16 | 64 | 32 |
| From 8 MiB | 1 MiB | 2,048 | 4,096 | 24 | 64 | 48 |
| From 16 MiB | 2 MiB | 3,072 | 8,192 | 32 | 64 | 64 |

The bytes for bitmaps include the [handles and the entries](#page-pictures-across-four-sizes-on-x4).
Without PSRAM, these bytes are part of the viewer's memory for a page's bitmaps, and the font worker borrows the picture decoder's workspace.
If an allocation fails, the firmware tries the next smaller budget.

The viewer maps the plans of up to three font files without PSRAM, and up to `kMostPlans` with it.
If a mapping fails, the viewer releases the least recently used plan and the tables that depend on it.

### Page pictures across four sizes on X4

`PageGlyphs` and `GlyphCache` keep the bitmaps of the page shown, and the bitmaps of earlier pages that still fit.
On an X4 they share 12 KiB of the 16 KiB that the viewer has for a page's bitmaps.
Each distinct glyph on a page has a *handle*, which the panel uses to find the bitmap.
Each of the page's first handles pins an entry in the cache, so that the cache does not evict it.
When the panel clears a page, its bitmaps stay in RAM until the cache needs the space, and the least recently used page loses its bitmaps first.
The cache never moves a bitmap, so a large bitmap may not fit in any gap between the others.
The panel then reads the large bitmap from flash.
If a bitmap is missing, the panel draws a box in its place.

Layout uses separate tables of measurements, each for one family, style, and size.
`RunFaces` uses a table that covers the text, or else extends a table, or else replaces the least recently used table.
Each table has a set of the common characters that it covers.
The viewer therefore reads the plan for this check only if the text has an uncommon character, or a pair that could begin a ligature.
Each stretch of text needs one complete table, so that kerning and ligatures apply across it.
If a reading face lacks a character, a second table supplies it from another font file at the same size.

To test the cache, use `pictures.epub`, whose first page has four sizes and an illustration.
After the first page of a `-HOT` run without ` RESUME`, `reused` must cover every glyph.

### Large glyph pictures on X4

At a large size, a page's bitmaps can exceed the cache.
The panel's *list of placements* has the position of each glyph on the page.
The cache borrows the unused bytes at the end of the list (`draw::PageInk`) until the panel clears the page.

Compare `BN-GLYPHS-RAM-32` and `BN-GLYPHS-RAM-38`, which draw every page again, with `BN-GLYPHS-RAM-SD-METRIC-FIFO-32` and `-38`, which read the bitmaps from the card.
The pages must match, `failed` must be 0, and after the cold run `drawn` must be 0.

### Pages with many distinct glyphs

A page can also have more distinct glyphs than handles.
The cache then borrows further entries from the same bytes, in blocks of 16, until the panel clears the page.
The panel's limit on placements still applies (`kSmallReaderPlacements` without PSRAM).

`handles.epub` has such a page: three alphabets in different families.
The glyphs of its body text come last, so they have borrowed entries, and the next page needs them.
When such a page closes, `RetireCrowded()` therefore copies the body text's bitmaps into the cache first.
After a forward turn with `-KEEP`, `reused` must cover every glyph of the second page.

### Reusing glyphs from the SD card

The glyph store in flash can fill, and the firmware never erases it.
When the store has no room for a new bitmap, the viewer saves the bitmap to `glyphs.bin` on the card.
`CardGlyphs` (`fonts/card_glyphs.h`) reads the file only for glyphs that RAM and flash both lack.
It writes one group in each background step while the panel refreshes, and stops at a page change or after a step that saves nothing.

With `BN-GLYPHS-RAM-SD COLD`, the `saved` counts must add up to the first page's glyphs if the refresh lasts long enough.
On the next run without a suffix, the first page's `hits` must equal that total, and `drawn` must be 0.
`BN-GLYPHS-SD` must log no `card glyphs` line if flash has every glyph.
With `pictures.epub`, only `...-SIZE-SPLIT` must log a `splits` count above 0.

#### SD cache layout

The file has the format `BNC4`, in sectors of 512 bytes.
It grows to `kDefaultLimit`, and then `CardGlyphs` overwrites the oldest data.

1. The header has the format, the drawing rules, the length, the next write position, the generation, and a map of the directory.
2. Eight directory sectors follow, with up to 82 tags each.
   A tag identifies 128 consecutive glyphs of one font at one size.
3. A range index of one sector has, for each of those glyphs, the position of its group.
4. A group of one to eight sectors has records with the glyph number, the measurements, and the bitmap.

The viewer reads an index and the adjacent group in one transfer if at least two glyphs of the range are missing and the index is not in RAM.
Devices with PSRAM keep directory and index sectors in RAM.

To save a group, `CardGlyphs` writes the index and the group, then updates the directory sector and the header, and syncs the file.
When a directory sector is full, `CardGlyphs` splits it.
It replaces the oldest tag instead after 120 added sectors, when the file has reached its size limit, or when the sector cannot be divided further.

Each part has a CRC-32, and the viewer checks every offset, length, and key.
An interrupted write or an old pointer therefore causes only a miss.

### Reusing measurements on X4

Layout needs a glyph's measurements before anything draws it.
The viewer looks for them in this order:

1. the fonts partition, which has the measurements of common characters at every size;
2. `MetricCache` (`fonts/metric_cache.h`), in RAM;
3. the header of the glyph's bitmap in the flash store;
4. the card's file for the body size, such as `m31.bin`, which the viewer loads after a first miss;
5. FreeType, for the glyphs that are still missing.

The file begins with a 16-byte header and the checksums of thirteen font files.
Rows of 12 bytes follow, for glyphs of every family and CSS size at that body size: up to 165 in `BNM4`, and up to 250 in the larger `BNM5`.
If the file is damaged, or has other drawing rules or another body size, the viewer starts with an empty cache.
It saves a changed cache at most once for each page, during the refresh.

On an X4, the cache borrows 3 KiB of the [viewer's workspace](import-memory.md#reader-workspace), or 2 KiB if the worker would otherwise have too little.

After a run with ` COLD`, the next run of a command with `-METRIC` must show 0 `measure opens`.
To compare the replacement policies or the files for each body size, alternate between a command and its `-SANS` and `-28` forms.
Count the font opens and the saves when you return to the first command.

### Batching measurements on X4

The pager and the drawer look ahead up to 128 bytes of text in one style.
If the text's glyphs do not fit in a table, `MetricBatch` (`fonts/runtime_face.h`) collects up to 128 that lack measurements, and the worker measures them in one job.
Otherwise the worker could open the font for each word.

With `handles.epub` and ` COLD`, `-BATCH` must show fewer `measure opens` than `-WIDE`.
With `pictures.epub`, `-BATCH` must log `batched 0`.

## Comparing pages on the host

`font_reader_tests` opens the sample books in two viewers, each with its own simulated card.
One viewer draws from font files, and the other from a raster image that has every size.
Their lines, page boundaries, and pixels must match, also after a restart inside a paragraph.
FreeType uses the desktop's memory, so these tests do not show that a job fits on a device.

```sh
cmake --build --preset host --target font_reader_tests
build/host/tests/font_reader_tests
```

### Mixing a runtime face with installed glyphs

`FontReader.FallsBackForOneParagraphAndResumesAt31Pixels` measures a fixed set of characters.
If a paragraph has any other character, the viewer must use the raster face for the whole paragraph.
`FontReader.ChoosesOneFaceAcrossTextItemsAndForcedBreaksEvenAfterResume` checks this for a paragraph in several text items.

### Several sizes on one page

`FontReader.ReadsThreeSizesOnOnePage`, `FontReader.ScalesTheSameBookFromAnotherBodySize`, and `Reader/RuntimeBodySize.*` scale three CSS sizes from one font file, at every body size.
`FontReader.ReflowsAtAdjacentPreferredSizesWithOnlyOneInstalledSize` changes the size in the Text menu.

`FontReader.MeasuresOnlyTheSavedSizeUntilTurningBack` compares ways to avoid measuring after a restart: a table for the saved page, a fixed table for the body, both, or neither.
Compare `*_resume_measures` and `*_back_measures` in the XML.
The book viewer uses neither table, because it has the [measurement cache](#reusing-measurements-on-x4).

## Checking runtime fonts across books

The `RuntimeCoverage` tests of `bn-reader-coverage` open the books in `corpus/` with the built-in font files.
The first test reads every book with the display and the memory of an X4, and then with those of a T5.
`ctest --preset host-release` runs it too.

```sh
cmake --preset host-release -DBN_SHAPING_CHECK=ON
tools/queued cmake --build --preset host-release --target bn-reader-coverage
tools/queued --cores 1 build/host-release/tests/bn-reader-coverage --gtest_filter='RuntimeCoverage.*'
```

For each book, the test shows up to 100 pages, waits until the viewer saves the place, and restarts the viewer with empty RAM.
It fails unless:

- each glyph from a font file has a bitmap;
- the viewer opens at the same place with the same pixels;
- every shaped word has ink ([Memory for shaped words](fonts.md#memory-for-shaped-words));
- the raster face supplies text only in the Chinese book, or, without `BN_SHAPING_CHECK`, also in the Hebrew and Arabic books and for at most three glyphs of each edition of *Moby-Dick*;
- with `BN_SHAPING_CHECK`, the viewer shapes text in the Hebrew and Arabic books.

The test turns no pages of `svg-in-spine.epub`, which has no chapter that the viewer can show.
It fails if the viewer finds nothing to show in any other book.

Add `-DBN_COMPACT_BOOK_FONTS=ON` to apply the limits on shaped words of a device without PSRAM.

The second test reads the Chinese book with the [font file for Chinese](fonts.md#chinese-japanese-and-korean-text) on the card.
It needs `BN_SHAPING_CHECK`, and the path of that file in the environment variable `BN_CJK_PACK`.
On an X4 the glyphs of a dense page may not fit, so there the test does not require ink for every word.

### Which characters a fixed table covers

The `ReaderCoverage` tests of the same program count the pages of `corpus/` whose text a fixed table of measurements would cover.
The tests compare the fixed table with a table chosen by frequency in the other collections (folders) of `corpus/`.
The book viewer uses neither table.

```sh
cmake --build --preset host-release --target raster-fonts bn-reader-coverage
build/host-release/tests/bn-reader-coverage --gtest_filter='ReaderCoverage.*'
```

Of the `eligible` pages, the table serves the `covered` ones, and the `worker` ones would start the font worker.
On a `blocked` page, the viewer needs the missing glyphs only while the workspace is busy.
