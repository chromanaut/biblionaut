# Fonts

Biblionaut draws text in two ways, and a build makes a different file for each:

| | Fonts partition image | Raster image |
|---|---|---|
| File | `builtin/fonts.bin` | `fonts/fonts.bnfn` |
| Target | `fonts` | `raster-fonts` |
| Body text | TrueType files, which FreeType draws at the size that the text needs | Glyphs that `bn-font` drew at a few sizes |
| Used by | The book viewer on a device | The desktop application, the tools, and the controls viewer |

The book viewer draws from font files because a book can use many sizes, and the partition has no room for bitmaps of them all.
FreeType is too slow to draw every glyph of a page again at each page turn, so the viewer [caches the glyphs](#caches-of-glyphs-and-measurements) that it has drawn.

The partition image also contains a small raster image, with the typeface Barlow for menus and for the header and footer of a page.
This document calls that image *the interface's image*.

To install either image on a device, see [Fonts on a device](#fonts-on-a-device).
To try the reader with a raster image, follow the [desktop walkthrough](../README.md#try-it-on-your-desktop).

## Built-in font partition

A device's `fonts` partition has 14 MiB, in pages of 64 KiB, the unit in which the chip maps flash.
The firmware maps parts of the partition, and reads them in place:

| Pages | Contents |
| --- | --- |
| 0 to 11 | The interface's image: Barlow at 22, 26, and 30 px, and the names of the reading families |
| 12 to 31 | Fifteen script fonts, each in a slot of a fixed size |
| 32 to 79 | Space for [the fonts of the open book and of the card](#embedded-fonts-in-the-book-viewer) |
| 80 | The directory of the thirteen files that follow |
| 81 and on | For each of those files: its line metrics, the file, and its plan |
| The last MiB | The [glyph store](glyph-store.md), which holds glyphs that the viewer has drawn |

`draw/builtin_face.h` defines this layout, which is version 7, and `fonts/script_faces.h` defines the slots of the script fonts.

A device needs all thirteen files of the directory.
They are ten reading faces and three symbol faces, by default all from Noto:

- Noto Serif and Noto Sans, each in regular, bold, italic, and bold italic;
- Noto Sans Mono, in regular and bold;
- Noto Sans Math, Noto Sans Symbols, and Noto Sans Symbols 2.

[Your own fonts](#choose-reading-fonts-for-a-device) can replace the serif, the sans, or both.
The script fonts, in regular only, are for Hebrew, Arabic, Devanagari, Bengali, Gurmukhi, Gujarati, Tamil, Telugu, Kannada, Malayalam, Thai, Lao, Khmer, Armenian, and Georgian.
The firmware skips a slot whose font is missing or damaged.

A [*plan*](#reading-a-complete-face-plan) is a table that the build computes from a font file.
It contains the glyph for each character, the kerning, and the ligatures.
For a reading face, the line metrics also include the measurements of common glyphs, such as ASCII, at every size from 18 to 47 px.
With both, the viewer can lay out ordinary English text without opening the font.

A short-lived task, the *font worker*, runs FreeType to measure the other glyphs and to draw glyphs, while the viewer waits.
It also [shapes text](#embedded-fonts-in-the-book-viewer) in scripts such as Arabic, whose letters change with their neighbors.

The firmware contains the checksum of each of the thirteen files, and uses only a file that matches.

To build the partition, run `cmake --build --preset host-release --target fonts`, which writes two images into the build directory:

- `builtin/fonts.bin` fills the whole partition, with an empty glyph store.
  Flash it on a device whose partition does not have this layout yet.
- `builtin/fonts-update.bin` leaves out the last MiB, so the device keeps the glyphs that it has stored.
  The viewer never uses a stored glyph that came from another font file.

Flashing either image erases the copies of fonts from books and from the card that the device has stored.
If you give either image to someone, include `builtin/fonts-notices.txt`.

### Choose reading fonts for a device

To use your own serif, sans, or both, write a [preset](#making-the-image) such as `fonts/reading.preset` that names the font files.
Git ignores presets and font files in `fonts/`.

```text
family serif My Serif
serif regular     My Serif/Regular.ttf
serif italic      My Serif/Italic.ttf
serif bold        My Serif/Bold.ttf
serif bold-italic My Serif/Bold Italic.ttf
```

Give each family a name, which the Text menu shows, and a TrueType file for each of the four styles.
The names of the serif and the sans must differ.
Paths are relative to the preset's folder and can contain spaces.
For the sans, write `family sans` and four `sans` lines.
A family that you leave out stays Noto, and the preset cannot replace any other font of the partition.

In menus and titles, your sans also draws characters that Barlow lacks.
In a [word that needs several fonts](#the-font-for-each-word), it draws the digits, Latin letters, and punctuation.
If your font lacks a character, the viewer draws that character from Noto Sans Mono or a symbol font, or else the whole word in Barlow.
Barlow also draws words in small capitals or with old-style figures if your font has no glyphs for them.

Build the images with your preset:

```sh
cmake --preset host-release -DBN_READING_FONTS="$PWD/fonts/reading.preset"
cmake --build --preset host-release --target fonts
```

The `fonts` target then writes the images to `build/host-release/reading`, with the checksums of the thirteen files in `fonts.crc`.
It reads your font files again each time that you build it.
It fails if a font file, with its line metrics and its plan, needs more than `BuiltinFace::kMaxPages` pages of the partition.
It also fails if the thirteen files do not fit before the glyph store.
The firmware uses only font files whose checksums it was built with, so you must build it with `fonts.crc`.

`fonts-notices.txt` covers only Noto and Barlow.
Check the licenses of your own fonts before you give an image to anyone.

The next commands are for an Eegoread A4 that already runs Biblionaut.
For [another board](building.md#other-boards), change `--board`, and add the board's panel option if it has one.
The `bn_fonts_image` target compares the image with the checksums, and needs no device:

```sh
pack="$PWD/build/host-release/reading"
tools/idf --board eegoreada4 -DBN_BOOK_VIEWER=ON \
  -DBN_FONT_CHECKSUMS="$pack/fonts.crc" -DBN_FONTS_IMAGE="$pack/fonts.bin" \
  build bn_fonts_image
```

Flash the firmware and the image together while the [device is idle](building.md#when-to-reset-or-flash), and select the device by its [configured name](building.md#selecting-a-device):

```sh
tools/idf --board eegoreada4 --device a4 reader-flash
```

`reader-flash` does not write the bootloader or the partition table, so use it only on a device that already runs Biblionaut.
Use `fonts-flash` by itself only if the firmware on the device was built with the same `fonts.crc`.
The build cannot check which firmware a device has.
If the device already has the [version 7 partition](#built-in-font-partition), set `BN_FONTS_IMAGE` to `fonts-update.bin` instead, to keep the glyphs that the device has stored.

Both builds keep these options until you change them.
To return to Noto, configure the host build with `-DBN_READING_FONTS=` and build `fonts` again.
Then repeat the firmware commands with `pack="$PWD/build/host-release/builtin"` and an empty `-DBN_FONT_CHECKSUMS=`.

## The font for each word

The book and the reader's settings decide the family, the size, the weight, and the slant of each run of text ([The face setting](face-setting.md)).
The viewer then looks for a font that has every glyph of a piece of the run, usually a word.

**Most words** are in a reading face.
The viewer requests their glyphs from the built-in file of that family and style, at the run's size, limited to 18 to 47 px.
If the file lacks some characters, and the text needs no shaping, the viewer looks for those characters in Noto Sans Mono.
If they are all symbols, it then looks in the three symbol files.
A single file must have all of the missing characters.
The reading face still supplies the line's height.

**If the files cannot supply the whole piece**, Barlow draws all of it, at the nearest of its three sizes.
Barlow is regular even for bold or italic text.
Barlow also draws the whole piece if the run needs small capitals or old-style figures that the file lacks.
For a character that Barlow lacks too, it draws a placeholder.
Other documents call Barlow in this role the *emergency face*.

**The fonts of a book** replace the reading face only in these kinds of text, and only if the text's `font-family` names the book's font first:

- headings and [drop caps](face-setting.md#drop-caps);
- text whose [family class](css-families.md) differs from the body's, such as sans serif beside a serif body, or monospace;
- text in a handwriting typeface.

The reading face draws all other text in the scripts that it has, even if the book names a font for that text.
Except in headings and drop caps, the viewer treats a typeface of unknown class, such as a display face, like the body's typeface.
To find the font, the viewer uses the [key of the family](css-families.md) that the importer stores with each run's style.
If the font lacks a character of a word, the built-in face draws the whole word.
The built-in face also draws every word with letter spacing, because the viewer does not shape such a word.

**Words in other scripts** can use more fonts, even in ordinary text.
This rule covers the scripts of the fifteen script fonts, and every other script from U+0590 to U+0DFF, such as Sinhala.
It also covers Chinese, Japanese, and Korean.
The viewer tries the fonts in this order, and uses the first font that has every glyph of the word:

1. the font that the word's style names, in the word's weight and slant, and then in regular;
2. the other fonts of the book and the card, first those in the word's weight and slant, and then the regular ones;
3. the optional file for [Chinese, Japanese, and Korean](#chinese-japanese-and-korean-text), for any word with such a character, even if the file lacks some of the word's characters;
4. the built-in font for the script of the word's first character;
5. several built-in fonts together.

If none of them can draw the word, or if the word has letter spacing, Barlow draws it.
Barlow also draws ordinary text in any other script that the reading faces lack, such as Burmese, even if the book has a font for it.

**Several fonts together** draw a word such as a Hebrew letter with a number after it.
The fonts for a script often lack digits and Latin letters.
The viewer splits the word wherever the script changes, into at most 16 parts.
It shapes each part in the context of the whole word, with the built-in font for the part's script.
For digits, Latin letters, and punctuation, it uses the partition's regular sans.
It rounds only the width of the whole word to a pixel, so that rounding errors do not add up.
It does not split a word that has a Chinese, Japanese, or Korean character, needs more parts, or is too long for the buffers.

**In menus, titles, and the header and footer of a page**, Barlow draws what it can.
The script fonts and the optional file draw words in their scripts, even before a book is open.
For any other character that Barlow lacks, the viewer tries the partition's regular sans, then Noto Sans Mono, and then the symbol files.
These labels never use a book's font.

## Embedded fonts in the book viewer

A book can contain fonts, and text in scripts that the reading faces lack.
The viewer often cannot draw such text one character at a time.
Arabic letters join, some Devanagari vowel signs move before their consonant, and Hebrew and Arabic run from right to left.
The viewer therefore *shapes* this text, in the class `fonts::BookFonts`.
HarfBuzz chooses and positions the glyphs of a word, and SheenBidi decides the order of the words on a line.

Every firmware with `BN_BOOK_VIEWER` shapes text, except a firmware that also has the trial switch `BN_LIVE_FONTS` or `BN_GLYPH_TRIAL`.
At startup the firmware logs `book shaping: ready`, or `unavailable` if the device lacks the memory for it, or has no PSRAM and cannot store fonts in its partition.

### Finding a book's fonts

When the viewer opens a book, it looks for `@font-face` rules in the book's style sheets, in small steps (`fonts::FaceScan`).
The viewer can [yield to input](architecture.md#time-budgets) between scan steps and between transfers of font data.
It uses a rule only if:

- its source is a single TrueType file in the book;
- its weight is normal or bold, and its style is normal or italic;
- it sets nothing else, such as a range of characters, except `font-display`.

A rule applies to the whole book, because the search does not record which chapters use a sheet.
The viewer does not read the rules in a chapter's `<style>` elements, and it cannot read a font that the book has obfuscated.

After the book's fonts, the viewer opens three optional fonts in the card's folder `/fonts`: `NotoNaskhArabic-Regular.ttf`, `NotoSansDevanagari-Regular.ttf`, and `NotoSansHebrew-Regular.ttf`.
The partition has fonts for these scripts too.

### Storage for book fonts

The font worker reads a font as one block of memory, and a device without PSRAM has no room for a whole font in RAM.
So the viewer copies the fonts into pages 32 to 79 of the partition, and maps one of them at a time.
A device with PSRAM first puts fonts in a buffer in PSRAM, and copies only the remaining fonts to flash.

Writing flash is slow and wears it out, so the viewer writes only what differs.
Each time it opens a book, it compares every font with the bytes in flash, and checks the book's own fonts against their checksums in the EPUB.
If the bytes differ, it reads the font again, rewrites only the sectors that differ, and verifies each one.
After a loss of power during a copy, the next opening therefore finds the difference and completes the copy.
On an X4, opening a book with four fonts takes about 2 s if the viewer must write them, and otherwise about 0.3 s (measured).

The copies stay in flash until another book needs the space or you flash the fonts.
If the partition is encrypted or has another layout, the viewer stores no fonts there, and does not use the script fonts.
A device without PSRAM then shapes no text.

### The order of words on a line

Before the page drawer draws a line, the [line placer](line-placer.md) collects the line's words, and SheenBidi puts them in their order on the page.
The result differs from a browser's in some places:

- Letters do not join where the style changes within a word.
- A line runs from right to left if its block does.
  It also does so if the first letter on the line that has a direction belongs to a right-to-left script.
  The rest of the paragraph has no effect.
- The words of some lines stay in the order of the book's text.
  These are lines that have an inline picture, end in a hyphen that the viewer adds, or have more text than the buffers hold.
- Shaped words have no small capitals or old-style figures, even if the book asks for them.

### Logs of a book's fonts

When the viewer opens a book, it logs the number of fonts, their size in flash, and the time (`book fonts: faces`).
For each page with shaped words, it logs the number of distinct glyphs, and of words that the viewer [left blank](#memory-for-shaped-words) (`book fonts: page glyphs`).

### Tests of shaping

Configure the host build with `-DBN_SHAPING_CHECK=ON`, and run `font_reader_tests`.
Add `-DBN_COMPACT_BOOK_FONTS=ON` to run them with the smaller buffers of a device without PSRAM.

### Chinese, Japanese, and Korean text

The built-in fonts have no characters for these languages.
For a word with such a character, the viewer uses the file `/fonts/cjk.bin` on the card, if the card has it.
A font of the book or the card that has every glyph of the word takes precedence.
The viewer sets the characters horizontally, each in a square as wide as the text's size.
ASCII and half-width kana take half a square, so the pager can measure such text without reading the card.

The file is optional because an X4 cannot draw a dense page of Chinese in full.
The bitmaps of such a page can need about 34 KB (measured on the desktop).
The whole [list of the page's glyphs](glyph-panel.md#the-list-of-a-pages-glyphs) has only about 18 KB.
In the space of a word that does not fit, the viewer draws one replacement character (U+FFFD).

To make the file, download [Noto Sans CJK JP 2.004](https://raw.githubusercontent.com/notofonts/noto-cjk/523d033d6cb47f4a80c58a35753646f5c3608a78/Sans/Variable/TTF/NotoSansCJKjp-VF.ttf), install fontTools 4.60.1 and skia-pathops 0.9.2, and run:

```sh
python3 tools/font/cjk.py NotoSansCJKjp-VF.ttf cjk.bin
```

If you give the file to someone, include the font's [license](https://github.com/notofonts/noto-cjk/blob/Sans2.004/Sans/LICENSE) and its copyright notice.

The script divides the characters into blocks, and writes a small TrueType file for each block (`fonts/cjk_face.h`).
FreeType then needs only one block's tables in memory.
The script also joins outlines that overlap.
FreeType would draw overlapping outlines at four times the resolution in each direction, and the font worker has too little memory for that.

The font has the Japanese forms of the characters that Chinese and Japanese share.
The viewer does not choose regional forms, set text vertically, or apply variation sequences.

To run the tests that draw from the file, set the environment variable `BN_CJK_PACK` to its path when you run `font_reader_tests` or the [check across books](render-check.md#checking-runtime-fonts-across-books).

### Memory for shaped words

An X4 takes about 9 ms to shape a word, and about 0.1 ms to find a cached width (measured).
So the viewer caches the widths of recent short words, and the glyphs of the page that it draws.
The buffers have fixed sizes (`fonts/book_fonts.h`), which are smaller on a device without PSRAM (`BN_COMPACT_BOOK_FONTS`).

Without PSRAM, the viewer keeps the bitmaps of shaped words in the free end of the [panel's list of glyphs](glyph-panel.md#the-list-of-a-pages-glyphs), until the panel clears the page.
It first reserves the entries that the word's glyphs can need in that list.
If the bitmaps do not fit, or the viewer cannot draw one of them, it draws one replacement character in the word's space.
The log counts such a word as `unpainted`.

The font worker starts each job with an empty heap that cannot grow.
HarfBuzz therefore keeps the tables that later jobs need in separate static memory (`kShapingTables`).

While the viewer has fonts of the book or the card open, it saves no page counts.
The [key of a saved count](pagination-key.md) does not identify those fonts.

## Caches of glyphs and measurements

The viewer needs the measurements of glyphs to lay out ordinary words, and the bitmaps to draw them.
It looks for each in several places, and runs FreeType only if none of them has it.

For a measurement, `fonts::MetricCache` looks in this order:

1. the rows of common glyphs in the partition;
2. a snapshot in RAM, which the viewer saves on the card for each text size;
3. the glyph store, whose records include the measurements.

For a bitmap, `fonts::PageGlyphs` looks in this order:

1. RAM, in `fonts::GlyphCache`;
2. the [glyph store](glyph-store.md) in flash;
3. a file on the card (`fonts::CardGlyphs`), which holds more than the flash can.

A page refers to a glyph by the font file, the glyph's number, and the size, and not by an address.
So a page can use more fonts than the viewer can keep open.

`fonts::FontBudget` (`fonts/glyph_cache.h`) sets the size of the RAM cache for bitmaps, and the number of faces that stay measured, from the amount of PSRAM.
The viewer puts bitmaps that do not fit in that cache in the free end of the panel's list of glyphs.
See also [Font memory budgets](render-check.md#font-memory-budgets) and [Reusing glyphs from the SD card](render-check.md#reusing-glyphs-from-the-sd-card).

## Reading a complete face plan

With a plan, layout finds the glyphs, the kerning, and the ligatures of a built-in file without opening the font.
The firmware reads the plan in place.
The plan lists its characters in code order.
If the font has all of printable ASCII, those characters directly follow the space, and `draw::FacePlan` finds each of them with one read.
It finds any other character with a binary search.

A plan covers every character that its file supports, and serves every size, because its kerning is in the font's own units.
It also covers small capitals and old-style figures, which have code points in the private use area (`draw/font.h`).
Its *hint map* has a bit for each glyph that tells FreeType whether to apply light hinting.

`draw/face_plan.h` defines the format of a plan, and `draw/kerning_table.h` defines the format of its kerning.
The viewer keeps a few plans mapped, and unmaps the least recently used one when it needs another.
If a mapping fails, the viewer releases other mappings and tries again.

## Fitting a paragraph in the workspace

Layout code measures text with a `draw::Face`.
A raster image contains such faces, but a built-in font file does not.
So `fonts/measurement.h` makes a small face in RAM from a built-in file.
This face has the glyphs of one *stretch* of text, the text between two spaces in one style, at one size.
It has the same advance widths, kerning, and ligatures as a raster image of that size, but no bitmaps.

A face in RAM has at most `KerningTable::kMostGlyphs` glyphs.
That limit bounds the table of pairs, which grows with the square of the number of glyphs.
A device without PSRAM has a lower limit (`FontBudget::selection`).
The face always includes the missing glyph, the space, the x for the x-height, and the hyphen.

The viewer adds the glyphs of the next stretch to the face while they fit, and their earlier numbers stay the same.
When they do not fit, `Coverage::kReplace` starts a new face with only the new stretch.
The numbers then change, so finish all work with the old numbers first.
If one stretch alone does not fit, use a Barlow face of the interface's image for all of it.
Do not split the stretch, because that can change its kerning, its ligatures, and the line breaks.

Making the face needs at most 8 KiB of temporary memory, besides the face itself and the memory that FreeType and the stem alignment use.
The [X4 paragraph check](render-check.md#the-x4-paragraph-check) measures that memory, and FreeType's, on a device.

### Measuring a new size on the host

`font_tool::SizeMetrics` (`tools/font/size_metrics.h`) makes the same faces on the host from any font file.
`bn-builtin-pack` uses it to compute the plans and the line metrics of the partition.
The `SizeMetrics` tests in `tools_tests` compare its faces with those of a raster image.

## Making the image

`bn-font` (`tools/font`) draws the glyphs of a raster image from font files that a *preset* names.
It also makes the interface's image, from `builtin.preset`.
Configure with `-DBN_FONT_TOOL=OFF` to leave out `bn-font` and the targets `fonts` and `raster-fonts`.

A preset is a text file:

```text
sizes 26 30 34
family serif Noto Serif
serif regular noto/NotoSerif-Regular.ttf
serif italic  noto/NotoSerif-Italic.ttf
mono regular  CourierPrime-Regular.ttf
characters default U+2070-U+209F
outlines capitals
small-capitals
```

| Line | Meaning |
|---|---|
| `sizes` | The sizes in pixels per em |
| `serif`, `sans`, `mono`, `fallback`, `ui` | A style (`regular`, `italic`, `bold`, `bold-italic`) and its font file |
| `family serif`, `family sans` | The name of the serif or sans faces that follow, for the Text menu |
| `ui-sizes` | The sizes of the `ui` faces, if they differ from `sizes` |
| `characters` | The characters to draw; `default` is the default set |
| `outlines` | The characters whose [outlines](#outlines-for-letters-larger-than-text) to store, or `capitals` |
| `small-capitals`, `oldstyle-figures` | Also draw the font's small capitals of a to z, or its old-style figures |
| `runtime-reading` | Leave out the glyphs of the reading faces, which come from font files |

The settings store a family's name, so do not change the name later.
`tools/font/preset.h` defines the syntax.

A *face* is one role, one style, and one size.
`draw/font.h` defines how the image stores it: metrics, glyphs, two-bit bitmaps, kerning, and ligatures.
`bn-font build PRESET... --out IMAGE` makes the image from one or more presets, and prints what each face has.

**Drawing a glyph.**
One function (`fonts/glyph.h`) draws the glyphs of the image and, on a device, those of the thirteen built-in files.
Drop caps and shaped words use neither the hinting nor the stem alignment.
FreeType's light hinting fits an outline to the pixel grid vertically.
Horizontally, `fonts/stems.h` moves each vertical stem of an upright face to a pixel boundary.
Otherwise the same stem could be two pixels wide in one letter and three in the next.
The glyph's record stores how far the glyph's two sides moved, so that layout can keep the font's distance between letters.
For a monospaced font, the records store no moves, so that columns stay aligned.

**Kerning and ligatures.**
FreeType reads only some of a font's kerning, and none of its ligatures, so `bn-font` reads the GPOS and GSUB tables itself.
It uses only the features that are on by default for ordinary text, `kern` and `liga`.
`tools/font/kerning.h` and `tools/font/ligatures.h` describe what it leaves out, and `bn-font build` prints how much that is for each face.
Both the image and the plans leave out the positions of combining marks, which the [line placer](line-placer.md) computes from the bitmaps.

**Fallback.**
A fallback face draws characters that another face lacks.
A preset can name several fallback files for a style.
The first file supplies the metrics, and each later file supplies only characters that the earlier ones lack, without kerning.

**Inspecting an image.**
`bn-font info IMAGE` lists its faces.
Add `--glyphs`, `--kerning`, `--ligatures`, or `--outlines` and some characters to print what each face has for them.
`bn-font letter` draws a large letter from the image's outlines as a PGM file, and `bn-font sizes` computes how small the bitmaps would be in other encodings.

To make an image for only the books on a card, write a preset of their characters with `bn-bundle characters`.
Then give it to `bn-font` with a family's presets:

```sh
./build/host/tools/bundle/bn-bundle characters /Volumes/CARD/imported/*.bundle > library.preset
./build/host/tools/font/bn-font build tools/font/presets/ladder.preset tools/font/presets/noto.preset \
    tools/font/presets/mono-courier-prime.preset library.preset --fonts build/host/_deps/fonts --out library.bnfn
```

`--fonts` names the folder of the font files.
Leave out `symbols.preset`, because it would add the whole default set of characters.

### The presets

You need no fonts of your own to make a raster image.
When you build the image, the build downloads the font files that its presets name, each pinned by commit and hash (`third_party/fonts`):

```sh
cmake --preset host
cmake --build --preset host --target raster-fonts      # writes build/host/fonts/fonts.bnfn
```

These options choose the typefaces when you configure the build:

| Option | Typefaces |
|---|---|
| `-DBN_FONTS=noto` | Noto Serif and Noto Sans (the default) |
| `-DBN_FONTS=plex` | IBM Plex Serif and IBM Plex Sans |
| `-DBN_FONTS=source` | Source Serif 4 and Source Sans 3 |
| `-DBN_FONTS=/a/path/own.preset` | The fonts that your preset names |
| `-DBN_FONTS_MONO=courier-prime` | Courier Prime as the monospace face (the default) |
| `-DBN_FONTS_MONO=family` | Noto Sans Mono, IBM Plex Mono, or Source Code Pro, to match the family |

The build also writes `fonts-notices.txt`, with the licenses that must accompany the image if you give it to someone ([Give someone a firmware](building.md#give-someone-a-firmware)).
It does not write this file for your own preset.

Each of the first three choices combines several files from `tools/font/presets`.
`symbols.preset` adds superscripts, long dashes, blocks, and symbols that books use.
It also adds three Noto symbol files to the fallback, which therefore has the list markers ◦ and ▪.
Plex and Source have fewer characters than Noto, so their presets also use Noto Sans as the fallback.
The largest of these images, Noto with its own monospace face, nearly fills the `fonts` partition.

## Reading the image

This section is about the raster image, and about measuring text in any `draw::Face`.

`draw::FontImage` (`draw/font.h`) opens an image, and finds a face by role, style, and size, or the nearest style that the role has.
It treats the image as untrusted input, because a partition can hold any bytes.

**Holding a face.**
The desktop application and the tools read the whole image into RAM.
A device cannot map a whole image at the same time, so its firmware opens the image through a `core::ByteMap`, and only the header and the tables of faces stay mapped.
A face reports its metrics, but has no glyphs until `FontImage::Hold()` maps it.
A `FontImage` holds at most `kMostHeld` faces, and `ReleaseFaces()` releases all of them.
`FontImage` never chooses a face to release, so code that lays out a page must do that itself.
A page stores each glyph as its bitmap's offset in the image, so keep the glyph's face held until the panel has shown the page.

**Families.**
`draw::FontCatalog` groups the faces into the families that the Text menu lists, and numbers the families of each role from zero.

**The layout checksum.**
`FontImage::LayoutChecksum()` returns a number that changes when a change of fonts can move text.
It covers everything in the image except the pixels of the bitmaps, and the [key of a saved page count](pagination-key.md) includes it.

**Measuring text.**
`layout::FaceMeasure` (`layout/face_measure.h`), called *the measure*, computes the width of text for the layout code.
It applies kerning and ligatures only within a stretch of text, between two spaces in one style, and only between glyphs of one face.

- **Whole pixels.**
  The measure puts every glyph on a whole pixel, and the same two letters are always the same distance apart.
  That distance is the advance width of the first glyph, plus the kerning, plus the moves of the stems, and the measure rounds only the sum (`FaceMeasure::PenStep()`).
  If it rounded each position instead, the same two letters would be a pixel further apart in some places.
- **A missing character** comes from the style's fallback face.
  If that face lacks it too, the measure uses the placeholder of the style's own face.
- **Small capitals.**
  If a raster face has no small capitals at all, the measure uses capitals instead.
  If the face lacks only some, the measure uses those letters as written.
- **Invisible characters**, such as a soft hyphen or a variation selector, take no space, and prevent kerning and ligatures across them (`FaceMeasure::Drawn()`).
- **Line ends.**
  If a line ends inside a word, the measure kerns and joins the letters on each side of the break separately.
  So "office" has one glyph for "ffi", but "of-" and "fice" do not.
  The measure reports how much a break at each place changes the width, so that the computed width of a line matches the drawn line.
  A word that is wider than a line, or too long for the setter, can be drawn narrower or wider than its computed width ([The line placer](line-placer.md)).
  Any other drawn line can be narrower than the computed width in only two cases.
  Either the line ends without a hyphen, after a letter that kerning moves away from the next letter, or it breaks a long run of f's.

### Outlines, for letters larger than text

A [drop cap](face-setting.md#drop-caps) is several times the size of the text, at a size that depends on the line spacing.
With the partition image, the font worker draws the capital from its font file, also above 47 px, in tiles, so that FreeType needs little memory.

A raster image has bitmaps at only a few sizes, so it can also store the outlines of some characters.
The value `capitals` in a preset selects Latin, Greek, and Cyrillic capitals, their combining marks, digits, and opening punctuation.
It leaves out U+1E00 to U+1FFF, for Vietnamese and polytonic Greek, to save space.

`draw/font.h` defines how the image stores an outline, and `draw/outline.h` reads outlines and rejects damaged ones.
`draw::LetterPainter` (`draw/letter.h`) fills an outline at any size into a two-bit bitmap.

### Tests of the raster image

The end-to-end tests `e2e.FontTool`, `e2e.FontKerning`, `e2e.FontLigatures`, `e2e.FontSmallCapitals`, and `e2e.FontOutlines` compare an image with a second reading of the same font files.
The fuzz targets are `font`, `outline`, and `face_measure` ([Fuzzing](fuzzing.md)).

## Fonts on a device

`app/firmware/partitions.csv` defines the partitions.
The firmware is updated over USB and needs no second application partition, so the fonts use that space.
Flashing a firmware leaves the fonts partition unchanged.

For a first installation, follow the [firmware and fonts instructions](building.md#install-the-reader-on-an-x4-or-x3).
The next commands replace only the fonts on an X4 that already runs Biblionaut, by its [configured name](building.md#selecting-a-device).
For [other boards](building.md#other-boards), include the matching `--board` option.
Flash only while the [device is idle](building.md#when-to-reset-or-flash).

```sh
cmake --preset host-release
cmake --build --preset host-release --target fonts
tools/idf --device x4 -DBN_BOOK_VIEWER=ON -DBN_FONTS_IMAGE="$PWD/build/host-release/builtin/fonts.bin" fonts-flash
```

Once the device has the [current layout](#built-in-font-partition), use `builtin/fonts-update.bin` instead.
The build first checks the image against the checksums that the firmware expects (`app/firmware/check_fonts.py`).
If the book viewer does not accept the partition, it logs `Reader fonts unavailable`.

The controls viewer needs the raster image instead, because the interface's image has no serif or sans glyphs.
Set `BN_FONTS_IMAGE` to `fonts/fonts.bnfn` for it, and flash `builtin/fonts.bin` again when you go back to the book viewer.

### Mapping the partition

`hw::SystemFonts()` gives the partition to the rest of the firmware as a `core::ByteMap`.
An ESP32-C3 has 8 MB of address space for flash, and the application's code and constants use part of it.
So the firmware cannot map the whole partition, and a mapping can fail.
The metrics `font_maps`, `font_maps_refused`, and `font_mapped_kb` show the mappings.

On the X4 and X3, the chip's ROM contains the flash driver, which allocates a record and a temporary list for each mapping.
Board startup gives it a fixed pool for them (`hw/esp32/flash_mapping.h`), so that these small blocks do not fragment the heap.
A request that does not fit in the pool fails.
The metrics `map_pool_peak`, `map_pool_bytes`, and `map_pool_refused` show its use.
When you upgrade ESP-IDF, check the sizes of the requests again, in `spi_flash_rom_impl_init`.

### The partition check

Build with `-DBN_PARTITION_CHECK=ON` to check the partition itself on a device:

```sh
tools/idf --device x4 -DBN_PARTITION_CHECK=ON build flash
./build/host-release/tools/trace/bn-trace --seconds 20 | tee partition.log
tools/idf --device x4 -DBN_PARTITION_CHECK=OFF build flash
tools/idf --device x4 -DBN_FONTS_IMAGE=... fonts-flash
```

Flashing this firmware overwrites the whole partition with a pattern, so flash the fonts image again afterward.
At startup the check verifies the pattern, and logs the partitions, how much of `fonts` the chip can map at the same time, and how long mapping and reading take (`app/firmware/main/partition_check.h`).

## Multilingual shaping check

The shaping check tests HarfBuzz and SheenBidi without the book viewer, on a computer or on a device.
It shapes and draws four short samples in Arabic, Devanagari, and Hebrew.
It compares each glyph with values from HarfBuzz's own `hb-shape`, and a checksum of the pixels with a stored one (`tools/font/shaping_trial.h`).

On a computer, configure a build with `-DBN_SHAPING_CHECK=ON`, build `bn-shape`, and run `ctest -R '^font-shaping$'` in the build directory.
To see the glyphs and positions that your own font produces for a text, run `tools/font/bn-shape --font FILE.ttf 'TEXT'` there.

For a device, configure a separate firmware build with `-DBN_SHAPING_CHECK=ON`, and without the book viewer.
This firmware contains its own fonts.
Do not distribute it, because the notices that the build writes do not name these fonts.

Two options add to that firmware:

- `-DBN_SHAPING_STRESS=ON` runs many words through the script fonts in the partition.
  It fails if the results change between cycles, if the heap leaks or fragments, or if too little of the stack stays free.
  The device needs the current fonts, and the run writes nothing to flash.
  Leave `BN_SHAPING_PANEL` and `BN_T5_PANEL` off.
- `-DBN_SHAPING_PANEL=ON` shows the samples on an X4, or on a T5 if you also add `-DBN_T5_PANEL=ON`.
  Watch the T5 each time this firmware starts, also after a reset, because the firmware switches on the panel's high voltages.

## Limits

| Item | Limit | Beyond the limit |
|---|---|---|
| A built-in font file, with its metrics and plan | `BuiltinFace::kMaxPages` pages | The build fails |
| Text size | 18 to 47 px, except drop caps | The viewer uses the nearest size |
| Fonts of a book and the card | `BookFonts::kFiles` | The viewer ignores the others |
| One of those fonts | 16 MiB, and the free storage | The viewer leaves it out |
| The search for fonts in a book | 32 style sheets, 512 KiB of CSS, and 2,048 entries of the ZIP | The viewer ignores other fonts |
| Glyphs of one face in RAM | `KerningTable::kMostGlyphs` | Barlow draws the stretch |
| Held faces of a raster image | `FontImage::kMostHeld` | `Hold()` fails |
| Kerning classes of a face | 255 of each kind | The face has no kerning |
