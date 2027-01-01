# Fonts

On a device, the book viewer draws a book's text from TrueType files, at the size that the text needs.
Most of these files are in the [fonts partition](#built-in-font-partition).
Drawing every glyph of a page again would delay each page turn, so the viewer keeps the glyphs that it has drawn: in flash, or in RAM and on the card where flash has no room for them.

The build can also draw glyphs in advance, at a few fixed sizes, into a file called a *raster image*.
Every device uses a raster image for its menus and for the lines above and below a page, with the typeface Barlow at three sizes ([Drawing a menu](menus.md#drawing-a-menu)).
The desktop application and the controls viewer draw all of their text from another raster image, which has the reading faces too.

- To try the reader, follow the [desktop walkthrough](../README.md#try-it-on-your-desktop).
- To choose device typefaces, see [Choose reading fonts for a device](#choose-reading-fonts-for-a-device).
- To choose desktop typefaces, start with the [built-in presets](#the-presets) or [make a custom image](#making-the-image).
- To install an image, see [fonts on a device](#fonts-on-a-device) or the [complete X4 and X3 setup](building.md#install-the-reader-on-an-x4-or-x3).

## What the image contains

The host tool `bn-font` draws the characters that a preset names, from each of its font files and at each of its sizes, and writes the glyphs into a raster image.

A face is one role (serif, sans, monospace, fallback for missing characters, or interface text), one style (regular, italic, bold, bold italic), and one size in pixels.
It holds its metrics, a table that maps code points to glyphs, a record for each glyph, and the glyphs' bitmaps (which `bn-font` calls pictures).
A glyph's bitmap has two bits per pixel: four levels of ink, from blank paper to full ink.
A glyph's advance width, the distance it moves the pen, is in quarters of a pixel.
It is the outline's own advance width, not rounded to the pixel grid that the bitmap was fitted to; the measure rounds once for each pen step, after it adds the kerning and the stem moves ([Reading the image](#reading-the-image)).
A face's glyph 0 is the glyph drawn for a character that the face has no glyph for, when the style's fallback face has none either.
`draw/font.h` describes the layout byte by byte.

An image may also store the outlines of some glyphs, independent of size, for letters far larger than text: see "Outlines, for letters larger than text", below.

A face may have kerning: it places two consecutive glyphs closer together, or further apart, than their advance widths alone would.
For kerning, `bn-font` sorts a kerning face's glyphs into classes twice.
Glyphs that kern alike with whatever follows them share a class as the first glyph of a pair, and glyphs that kern alike after whatever precedes them share a class as the second.
A glyph's record holds its two classes, a byte each, with 0 for a glyph that does not kern.
The face has a table with a signed byte, in quarters of a pixel, for each combination of a first class and a second class.
So looking up a pair's kerning reads one byte, located by two bytes that the glyphs hold.
The measure that lays out text (below) adds the kerning to the first glyph's advance width before it rounds.

A face may have ligatures: a single glyph that the face draws in place of two or three consecutive glyphs, such as one glyph for an f followed by an i.
The face has a list of its ligatures, eight bytes each: the glyphs that make up the ligature, by their numbers in the face, and the glyph that replaces them.
The list is in the order in which the ligatures are tried, so a ligature of two f's and an i comes before a ligature of two f's.
A ligature glyph is a glyph of the face like any other, with its own advance width, which seldom equals the sum of its letters' advance widths, and its own kerning classes.
It may be the glyph of a character, as Noto's ligature of an f and an i is its glyph for U+FB01.
Or it may be a glyph that no character maps to, as Source Serif 4's ligature of an f and a j is, and then its number comes after the numbers of all the characters' glyphs.
The measure that lays out text (below) draws a ligature in place of its letters.

A face records where its font draws an underline and a strike-out (a line through the text): the top of each line, in pixels above the baseline, and its thickness in pixels.
An underline's top is below the baseline, so it is negative.
Fonts put these lines in different places.
At 30 pixels, Noto's underline has its top 3 pixels below the baseline and is 1.5 pixels thick; Source Serif 4's is 1.5 below and 1.5 thick; and IBM Plex Serif bold's is 1.5 below and nearly 2 thick.
An image that has no line records reports no lines, and a face whose font does not define a line records nothing for that line.

A serif or sans face may include its font's small capitals of the letters a to z: the capitals that a font draws at about its x-height, for text that a book styles in small capitals.
They are ordinary characters of the face, at the code points where the Adobe Glyph List puts small capitals A to Z, U+F761 to U+F77A.
So code that reads the image finds a small capital as it finds any character, and the small capitals are kerned with the rest.
A face whose font has no small capitals, a monospace face, and the fallback have none.
A serif or sans face may likewise include its font's old-style figures 0 to 9: figures drawn like lowercase letters, some sitting on the baseline and some descending below it, for text that a book styles with old-style figures.
They are U+F730 to U+F739, where the Adobe Glyph List puts them (`zerooldstyle` to `nineoldstyle`), and the image stores them as it stores small capitals.

## Built-in font partition

A device's fonts partition has 14 MiB, in pages of 64 KiB, the unit in which the chip maps flash.
It holds the font files, which the firmware maps and reads in place, and the interface's raster image:

| Pages | Contents |
| --- | --- |
| 0 to 11 | The raster image, which does not need all of them: Barlow at 22, 26, and 30 px, and the names of the reading families |
| 12 to 31 | Fifteen script fonts, each in a slot of a fixed size |
| 32 to 79 | 3 MiB in which the viewer stores [the fonts of the open book and of the card](#storage-for-book-fonts) |
| 80 | The directory of the thirteen files that follow |
| 81 and on | For each of those files, whole pages with its line metrics, the file, and its plan |
| The last MiB | The [glyph store](glyph-store.md) |

A *plan* is a table that the build computes from a font file: the glyph for each character, the kerning, and the ligatures.
With it, the viewer lays out text without opening the font.

The thirteen files are ten reading faces and three symbol faces, by default all from Noto.
Noto Serif and Noto Sans each supply regular, bold, italic, and bold italic, and Noto Sans Mono supplies regular and bold.
[Your own fonts](#choose-reading-fonts-for-a-device) can replace the serif, the sans, or both.
The script fonts, in regular only, are for Hebrew, Arabic, Devanagari, Bengali, Gurmukhi, Gujarati, Tamil, Telugu, Kannada, Malayalam, Thai, Lao, Khmer, Armenian, and Georgian ([Embedded fonts in the book viewer](#embedded-fonts-in-the-book-viewer)).

To build the partition, run `cmake --build --preset host-release --target fonts`, which writes two images into the build directory:

- `builtin/fonts.bin` fills the whole partition, with an empty glyph store.
  Flash it on a device whose partition does not have this layout yet, such as one that holds only a raster image.
- `builtin/fonts-update.bin` leaves out the last MiB, so the device keeps the glyphs that it has stored.
  The key of a stored glyph includes the font file, the size, and the drawing rules, so the viewer never uses a glyph that no longer matches.

Both images erase the fonts of books and of the card that the device has stored.
If you give either image to someone, include `builtin/fonts-notices.txt`.

The `raster-fonts` target builds `fonts/fonts.bnfn`, the image for the desktop application and the [controls viewer](controls.md#the-controls-viewer), from the [selected preset](#the-presets).
The controls viewer cannot use the interface's image, because it needs a serif or a sans face.

The interface's image comes from `builtin.preset`, whose `runtime-reading` directive makes `bn-font` leave out the glyphs of the serif, sans, and monospace faces.
The image's family table still names the two families for body text, so the Text menu can list them and the settings can save the choice.

The book and the reader's settings decide the family, the weight, and the slant of a run.
The viewer then requests the run's glyphs from the file of that family and style, at the run's size, limited to 18 to 47 px.
A short-lived task, the *font worker*, runs FreeType to measure and draw them while the viewer waits.
It also runs the libraries that [shape text](#embedded-fonts-in-the-book-viewer).
Where the files cannot supply a piece of text, the viewer uses Barlow regular at the nearest of its three sizes, even for bold or italic text.
Other documents call Barlow in this role the *emergency face*.

Where Barlow lacks a character of a menu or a title, the viewer draws it from a font file, always in regular.
A letter of one of the fifteen scripts comes from that script's font, and any other character from the first of Noto Sans, Noto Sans Mono, and the symbol files that has it.
A label that Barlow has in full needs no font file.

The slot of a script font begins with a 12-byte header: the little-endian magic `0x01554942`, the length of the file, and its CRC-32.
`fonts/script_faces.h` fixes where each slot begins, so a wrong length in one header cannot move the next slot.
The firmware skips a slot whose file is missing or damaged.

Run `bn-builtin-pack IMAGE NOTO_DIR OUT [UPDATE]` with the installed raster image and the directory containing the pinned Noto files.
The version 7 directory starts with the little-endian word `0x07464E42` and ends with the CRC-32 of the preceding 56 bytes.
Between them are thirteen pairs of little-endian 16-bit numbers giving the first page and page count.
The regular files come first in serif, sans, and mono order, then bold, italic, and bold italic for serif, then the same three for sans and finally bold mono.
The next three files are Noto Sans Math, Symbols and Symbols 2.
A symbol missing from the reading face first tries regular mono, then these three files in order, at the size of the run.
One borrowed face must cover all the missing characters in a stretch.
The primary face supplies the line box.
The extra files supply symbols, including mathematical alphanumerics and playing cards, without extending coverage to shaping scripts.
Each span occupies one to twelve pages.
The reader checks the whole directory for gaps, overlap, and encroachment on the glyph store before mapping a file.
Each span starts with five little-endian 32-bit words giving the same magic, the zero-based directory index, the file length, the plan length, and the CRC-32 of the measurement index and rows seeded with the font file checksum.
A 448-byte index holds up to 112 little-endian 32-bit file glyph numbers in ascending order, padded with `0xFFFFFFFF`.
All sizes share this index.
The next 27,360 bytes hold 30 rows of 912 bytes for whole sizes from 18 through 47 px.
Each row starts with eight little-endian 16-bit values in order.
They give the ascent, descent, line height, space advance in quarter pixels, underline position and thickness, and strike-out position and thickness.
All values except the advance are in pixels.
The ascent, descent, and both positions are signed.
The remaining 896 bytes of each row hold the eight bytes that precede a [stored picture](glyph-store.md) for each indexed glyph, in index order.
For reading faces the pack builder includes printable ASCII, common punctuation, the ligatures selected for “ffi” and “ffl”, and the helper glyphs used by every selection.
The current serif and sans faces have 111 entries each and mono has 106.
Symbol files have their own line and space measurements and the helper glyphs for their selections.
The reader can lay out these glyphs without opening the font, reserving measurement slots, or writing pictures to flash.
The unmodified TrueType file follows the rows.
The plan ends at the end of the span, with any unused space between the file and the plan.
This keeps each current plan on a single flash page even when the font file shares part of that page.
Rebuild and install the partition when updating from an older directory or a pack without hint maps.
The runtime reader requires a version 2 plan for each built-in file.
The plan maps every Unicode scalar value that the file supports and supplies kerning and ligatures.
The raster preset limits only the installed faces.
Looking up a character in the plan costs no file open or raster storage.
The plan lists characters in code order, so in a font that has all of printable ASCII, those characters directly follow the space.
`draw::FacePlan` records the position of the space, and finds each of them with one read.
It finds every other character with a binary search.
The serif and sans plans include the same small capitals and old-style figures as the installed faces.
The pack builder reads the substitutions from the font once, before it computes kerning and ligatures.
FreeType reads the outlines from the file.
The viewer keeps up to three plans mapped without PSRAM, and [up to ten](render-check.md#font-memory-budgets) with it.
For each face, `draw::BuiltinFace::TryOpenPlan` maps the header with its line metrics and a separate span for the plan.
The reader checks the raster header and the whole directory once per immutable pack.
It remembers the location of each face in the same space as the file checksums and retains no directory mapping.
Each open still checks the plan and line metrics against the file checksum pinned in the firmware.
Opening without `FileChecks` reads and checks the directory each time.
The reader can select glyphs, break lines, and place cached pictures with those tables alone.
The current pack uses two 64 KiB pages per face for these mappings.
Before replacing the least recently used plan, the reader retires every measurement table that borrows it.
If a new plan needs more room, the reader releases another mapping and retries until no more can be released.

When measurements or pictures are missing, `draw::BuiltinFace::MappedFont` maps one TrueType file for the worker.
The first use checks the file against the pinned checksum before passing any bytes to FreeType.
The worker releases the mapping after closing FreeType, including on failure.
A failed mapping or checksum supplies no file bytes.
The checksum cache keeps no borrowed addresses and lasts only while the pack is read-only.
Only use this path for immutable files with independently known checksums.
The single-face controls use `TryOpen` to verify and keep the complete span mapped until close.
Placed glyphs keep the file checksum, style, glyph number, size, and expected metrics, so a page can use more files than fit at once.
Its [memory budget](render-check.md#font-memory-budgets) sets separate limits for page handles, retained pictures, and reusable measurements.
The [SD cache](render-check.md#reusing-glyphs-from-the-sd-card) looks for pictures on the card only when both RAM and flash miss.
Its [range indexes](render-check.md#sd-cache-layout) locate a picture directly and share group reads across glyphs on the page.
Neither the files nor the plans take up space in the application image.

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

Flash the firmware and the image together while the [device is idle](building.md#when-to-reset-or-flash), and select the device by its [configured name](building.md#which-device):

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

## Embedded fonts in the book viewer

A book can have fonts of its own, and text in scripts that the built-in reading faces lack.
Such text often cannot be drawn one character after another: Arabic letters join, a Devanagari vowel sign can stand before the consonant that it follows in the text, and Hebrew and Arabic run from right to left.
The viewer therefore *shapes* this text: HarfBuzz chooses and positions the glyphs of a word, and SheenBidi decides the order of the words on a line.
Every firmware with `BN_BOOK_VIEWER` does this, except one that also has a trial switch, `BN_LIVE_FONTS` or `BN_GLYPH_TRIAL`, which uses only the built-in files.

At startup the firmware logs `book shaping: ready`, or `unavailable` if the device has too little memory for it, or has no PSRAM and its fonts partition fails the checks [below](#storage-for-book-fonts).
When the viewer opens a book, it logs how many fonts of the book and the card it opened, how much flash their pages take, and how long that took (`book fonts: faces`).
For each page with shaped words, it logs how many distinct glyphs they have, and how many words have no ink (`book fonts: page glyphs`).

### The font for each word

The typeface that the reader chose draws ordinary text, even where the book names a font for it.
A font of the book draws only text that the book sets apart, and only if the text's `font-family` names that font first:

- headings and [drop caps](face-setting.md#drop-caps);
- text whose [family class](css-families.md) differs from the body's, such as sans serif beside a serif body, or monospace;
- text in a handwriting typeface.

Elsewhere, a typeface whose class is not known, such as a display face or a font of ornaments, counts as the body's, so the reader's typeface draws its text.
To find the font, the viewer uses the [key of the family](css-families.md) that the importer stores with each run's style.
If the font lacks a character of a word, the built-in face draws the word.
The built-in face also draws every word with letter spacing, because the viewer does not shape such a word.

More fonts can draw a word in certain scripts, also in ordinary text: the scripts of the fifteen built-in fonts, Chinese, Japanese, and Korean, and the other scripts from U+0590 to U+0DFF, such as Syriac and Sinhala.
The viewer tries them in this order, and uses the first one that has every glyph of the word:

1. the font that the word's style names, in the word's weight and slant, and then in regular;
2. the other fonts of the book and the card, first those in the word's weight and slant, and then the regular ones;
3. the optional file for [Chinese, Japanese, and Korean](#chinese-japanese-and-korean-text), for any word with such a character, even if the file lacks some of the word's characters;
4. the built-in font for the script of the word's first character;
5. several built-in fonts together.

If none of them can draw the word, Barlow draws it, with a placeholder for each character that it lacks.
Barlow does the same for a word of these scripts that has letter spacing, and for ordinary text in any other script that the reading faces lack, such as Burmese, even if the book has a font for it.

The card's fonts are `NotoNaskhArabic-Regular.ttf`, `NotoSansDevanagari-Regular.ttf`, and `NotoSansHebrew-Regular.ttf`, in its folder `/fonts`.
The viewer needs none of them, because the partition has fonts for these scripts too.

The fonts for a script often lack digits and Latin letters, so no single font may have all of a word such as a Hebrew letter with a number after it.
In that case the viewer splits the word wherever the script changes, into at most 16 parts, and puts the parts in their order on the line.
It shapes each part in the context of the whole word, with the built-in font for its script, or with Noto Sans for digits, Latin letters, and punctuation.
It rounds the width of the whole word to a pixel, and not the width of each part, so that the rounding errors do not add up.
The viewer does not split a word that has a Chinese, Japanese, or Korean character, that needs more parts, or that is too long for its buffers.

The library, the menus, and the lines above and below a page can show a title, an author, or a chapter in the scripts of the built-in fonts, and in Chinese, Japanese, or Korean if the card has the optional file, even before a book is open.
For them the viewer uses only the built-in script fonts and the optional file, and Barlow draws the Latin letters, digits, and punctuation in the same label.
It orders the ellipsis of a shortened label by itself, so the ellipsis stands at the end of a right-to-left label even after a number.

### The order of words on a line

The pager measures, and the page drawer draws, one word in one style at a time.
Before the page drawer draws a line, the [line placer](line-placer.md) collects the line's words, and SheenBidi puts them in the order in which they stand on the page.
This leaves some text in another form than a browser would give it:

- Letters do not join where the style changes within a word.
- A line runs from right to left if its block does, or if the first letter on the line that has a direction belongs to a right-to-left script.
  The rest of the paragraph has no effect.
- The words of a line stay in the order of the book's text if the line has an inline picture, ends in a hyphen that the viewer adds, or has more text than the buffers hold (`kLine` and `kFragments` in `fonts/book_fonts.h`).
- Shaped words have no small capitals or old-style figures, even if the book asks for them.

### Finding a book's fonts

When the viewer opens a book, it looks for `@font-face` rules in the book's style sheets, one entry of the EPUB's directory or one piece of a sheet in each step.
The search ends after 2,048 entries, 32 files whose names end in `.css`, or 12 rules that the viewer can use (`BookFonts::kFiles`).
It skips a sheet that would bring the sheets to more than 512 KiB.
A rule applies to the whole book, because the search does not record which chapters use a sheet.
After the search, the viewer opens the card's fonts, which count toward the same 12.

The viewer uses a rule only if all of this is true:

- its source is a single TrueType file in the book;
- its weight is normal or bold, and its style is normal or italic;
- it sets nothing else, such as a range of characters, except `font-display`.

The viewer does not read the rules in a chapter's `<style>` elements, and it cannot read a font that the book has obfuscated.

### Storage for book fonts

The font worker reads a font as one block of memory, and a device without PSRAM has no room for a whole font in RAM.
So the viewer copies the open book's fonts into pages 32 to 79 of the fonts partition, and maps one of them at a time.
On a device with PSRAM, the viewer first fills a 1 MiB buffer there, and stores only the remaining files in flash.
On such a device, it shapes text only if the PSRAM is more than 2 MiB larger than the buffers for book fonts.

Before the firmware uses those pages, it checks the size of the partition, the directory, and that the raster image ends before page 32.
If a check fails, or if the partition is encrypted, the viewer stores no fonts in flash, and does not use the partition's script fonts.
A device without PSRAM then shapes no text.

Writing flash is slow and wears it out, so the viewer writes only what differs.
Each time it opens a book, it compares every font with the bytes in flash, one 4 KiB sector in each step, and checks the book's own fonts against their checksums in the EPUB.
If the bytes differ, it reads the font again, rewrites only the sectors that differ, and checks each one after writing it.
So a loss of power during a copy needs no repair, because the next opening finds the difference.
On an X4, opening a book with four fonts takes about 2 s if the viewer has to write them, and about 0.3 s if flash holds them already (measured).

The viewer stores the book's fonts from the start of the space and the card's from its end, so a book overwrites the card's fonts only if its own fonts need that space.
It starts each font on a new page of the partition, so a font of up to 64 KiB needs only one page of address space.
It keeps one such font mapped from one word to the next, and unmaps a larger one after each word.
The viewer leaves out a font for which it has no storage or address space.
The copies stay in flash after you delete the book or remove the card, until another book needs the space or you flash the fonts.

### Memory for shaped words

An X4 takes about 9 ms to shape a word, and about 0.1 ms to find a width that it has kept (measured).
So the viewer keeps the widths of recent short words, and the glyphs of the page that it draws.
The buffers have fixed sizes (`fonts/book_fonts.h`), which are smaller on a device without PSRAM (`BN_COMPACT_BOOK_FONTS`).

Without PSRAM, the glyphs of shaped words have no memory of their own: the viewer keeps their bitmaps in the free end of the [panel's list of glyphs](glyph-panel.md#the-list-of-a-pages-glyphs), until the panel clears the page.
For a word from one font, the viewer knows how many entries of that list the word needs before it draws the word, so it can use all the rest for bitmaps.
For a word from several fonts, it keeps as many entries free as the longest word can need, because the later parts can still add glyphs.
If a word's glyphs do not fit, or the viewer cannot draw one of them, the word keeps its width on the page and has no ink, and the log counts it as `unpainted`.

The font worker starts each job with an empty heap that cannot grow, so nothing that FreeType or HarfBuzz allocates there outlives the job.
HarfBuzz keeps the tables that it needs again in 4 KiB of their own (`kShapingTables`).

While the viewer has fonts of the book or the card open, it saves no page counts, because the [key of a saved count](pagination-key.md) does not identify those fonts.

### Tests

These tests are in `font_reader_tests` if you configure the host build with `-DBN_SHAPING_CHECK=ON`.
Add `-DBN_COMPACT_BOOK_FONTS=ON` to run them with the smaller buffers of a device without PSRAM.

- `FontReader.SelectsEmbeddedFacesInTheViewerAndReopensTheBook` imports a small EPUB with a font of its own, opens it again after a restart, and checks which font draws each word.
- `FontReader.SelectsEmbeddedFacesFromFlashWithSharedPageMemory` does the same with the fonts in flash and the glyphs in the panel's list.
- `FontSources.OpensIsraelSailingWithOneMappingPageAndNoFileRam` interrupts the first copy of a book's fonts, and checks that the next opening completes it with one page of address space.
- `FontSources.ShapesLibraryAndChromeBeforeOpeningAnyBook` draws labels in every built-in script at the three sizes of the interface, before a book is open.

### Chinese, Japanese, and Korean text

The built-in fonts have no characters for these languages.
If the card has the file `/fonts/cjk.bin`, the viewer draws from it every word with such a character that no font of the book or the card has in full.
It sets the characters horizontally, each in a square as wide as the text's size.
ASCII and half-width kana take half a square, so the pager can measure such text without reading the card.

The file is optional because an X4 cannot draw a dense page of Chinese in full.
The bitmaps of such a page can take about 34 KB (measured on the desktop), and the panel's whole list of glyphs has about 18 KB.
The words that do not fit have no ink.

To make the file, download [Noto Sans CJK JP 2.004](https://raw.githubusercontent.com/notofonts/noto-cjk/523d033d6cb47f4a80c58a35753646f5c3608a78/Sans/Variable/TTF/NotoSansCJKjp-VF.ttf), install fontTools 4.60.1 and skia-pathops 0.9.2, and run:

```sh
python3 tools/font/cjk.py NotoSansCJKjp-VF.ttf cjk.bin
```

If you give the file to someone, include the font's [license](https://github.com/notofonts/noto-cjk/blob/Sans2.004/Sans/LICENSE) and its copyright notice.
To run the tests that draw from the file, configure the host build with `-DBN_SHAPING_CHECK=ON`, and set the environment variable `BN_CJK_PACK` to the file's path when you run `font_reader_tests` or the [check across books](render-check.md#checking-runtime-fonts-across-books).

The script divides the characters into blocks of 512 code points, and writes a small TrueType file for each block, so that FreeType needs only one block's tables in memory.
It also joins outlines that overlap, because FreeType would draw those at four times the resolution in each direction, for which the worker has too little memory.
The file begins with the magic `CJK1` and 513 little-endian 32-bit offsets: where each block below U+40000 begins, and where the file ends.
When the viewer opens a book, or first needs the file for a label, it checks the magic, and that the offsets ascend to the size of the file.
It does not check the blocks, so a damaged block leaves its words without ink.

The font has the Japanese forms of the characters that Chinese and Japanese share.
The viewer does not choose regional forms, set text vertically, or apply variation sequences.

## Multilingual shaping check

The shaping check tests HarfBuzz and SheenBidi without the book viewer, on a computer or on a device.
The option `BN_SHAPING_CHECK` builds it.
It shapes and draws four samples at 30 px: an Arabic word with joined letters and vowel marks, a Devanagari conjunct whose vowel sign moves before it, Hebrew with digits, and digits alone in a Hebrew paragraph.
It compares each glyph's number, position, and advance with values from HarfBuzz's own `hb-shape`, and a checksum of the pixels with a stored one (`tools/font/shaping_trial.h`).

On a computer, configure a build with `-DBN_SHAPING_CHECK=ON`, build `bn-shape`, and run `ctest -R '^font-shaping$'` in the build directory.
The test also measures and places words with the classes that the book viewer uses, and checks which `@font-face` rule supplies a font.
To see how a font of your own shapes a text at 30 px, run `tools/font/bn-shape --font FILE.ttf 'TEXT'` there.
It prints the glyphs in their order on the line, and for each the glyph's number, the position in the UTF-8 text that it came from, and its origin and advance in 64ths of a pixel.

Each sample goes through `fonts::ShapeLine()`, which finds the directions and the scripts of a paragraph of up to 4,096 bytes, and shapes the part of it that is on the line from one font.
It rejects a line that has more than 64 script runs, a character that the font lacks, or malformed UTF-8, or for which it has too little memory.

For a device, configure a separate firmware build with `-DBN_SHAPING_CHECK=ON`, and without the book viewer.
The firmware contains the font (DejaVu Sans) and the style sheet of a Hebrew book in `corpus/`, and two fonts that the build downloads, Noto Naskh Arabic and Noto Sans Devanagari.
Do not distribute this firmware, because the notices that the build writes do not name these fonts.
It uses neither the card nor the panel nor the fonts partition.
It runs each sample three times, prints the times and the peaks of the heap on the serial port, and stops.
The times cover only the shaping and the drawing of one line, and include opening the font, which is part of the firmware.

### Stressing the installed script fonts

Add `-DBN_SHAPING_STRESS=ON` to that build to run many words through the script fonts in the partition, which shows whether the shaping code leaks memory, fragments the heap, or runs short of stack.
Leave `BN_SHAPING_PANEL` and `BN_T5_PANEL` off.
The device needs the current fonts in its partition, and the run writes nothing to flash.

After the samples, the run draws a Hebrew word with digits and a period, and a long Arabic word with parentheses and digits.
Then it measures and draws a word in each of the fifteen scripts at five sizes, twice each, in 16 cycles.
It fails unless all of this is true:

- the second measurement comes from the kept widths;
- every cycle gives the same widths and the same pixels;
- the second drawing adds no glyphs to the page;
- the worker's heap is empty after each job;
- the free memory of the device's heap, and its largest free block, are never less than after the first cycle;
- at least 4 KiB of the check's stack stay unused;
- a word that did not fit in the memory for glyphs leaves nothing there, and can be drawn once there is room.

It prints the times of each cycle (`stress: cycle=`).

### Visual comparison

Add `-DBN_SHAPING_PANEL=ON` to show the four samples on an X4, or add `-DBN_T5_PANEL=ON` as well to show them on a T5.
Watch the T5 each time this firmware starts, also after a reset, because the firmware switches on the panel's high voltages.
The firmware starts the panel only if the checksums of all four samples match.
It shows each sample at its own size and at twice that size on one page, puts the panel to sleep, and prints `shape: panel shown=1 sleep=1`.
The page stays on the panel until another firmware draws on it.

## Making the image

`bn-font` (`tools/font`) makes a raster image from font files.
The host build downloads FreeType, with which `bn-font` draws the glyphs.
The firmware of the book viewer, and of the render, paragraph, and shaping checks, has its own build of FreeType ([FreeType on a device](render-check.md#freetype-on-a-device)).
Configuring with `-DBN_FONT_TOOL=OFF` leaves out `bn-font`, the targets `fonts` and `raster-fonts`, the host's FreeType, and the fonts for the tests.
The firmware configures its own build of the host tools this way.
A preset, a text file, names the font files and the sizes (the build has some presets of its own: The presets, below):

```
sizes 26 30 34
mono regular  CourierPrime-Regular.ttf
mono bold     CourierPrime-Bold.ttf
```

A line names a face's role (`serif`, `sans`, `mono`, `fallback`, `ui`), its style (`regular`, `italic`, `bold`, `bold-italic`) and its font file.
The font file is the rest of the line, and `bn-font` looks for it relative to the preset's folder unless the path begins with `/`.
A line such as `family serif Noto Serif` names the family of the following serif faces in that preset until another `family serif` line.
The same rule applies to `family sans`.
For example, a preset can offer two serifs in the reader's Typeface row.

```
sizes 26 30 34
family serif Noto Serif
serif regular noto/NotoSerif-Regular.ttf
family serif IBM Plex Serif
serif regular plex/IBMPlexSerif-Regular.ttf
```

An image can name up to 32 families, each with a regular face and a unique UTF-8 name of 1 to 46 bytes.
Use stable names because the reader saves the exact name and role on the card.
If one family of a role has a name, all families of that role need names.
A preset without names still produces the original image format.

A preset names each face once per family, except the fallback, which it may name more than once for a style.
`bn-font` then draws the fallback face from the first of those files, and draws the characters that file lacks from the others (A fallback of several files, below).
`sizes` lists the reading sizes in pixels per em.
An optional `ui regular barlow/Barlow-Regular.ttf` supplies a dedicated face for [screen text](screen-text.md) and [page chrome](page-chrome.md).
Add `ui-sizes 22 30` to rasterize only those two sizes for all interface styles.
Without `ui-sizes` they use the reading sizes.
The interface requires a regular face, has no family name or outlines, and never appears in the Typeface row.
`characters U+0020-U+007E U+00A0 ...` chooses the characters to draw.
Without it, `bn-font` draws Latin with its extensions, the International Phonetic Alphabet, the combining diacritical marks, Greek, Cyrillic, punctuation, currency and letterlike symbols, number forms, arrows, mathematical operators, the Latin ligatures, and the replacement character, U+FFFD.
`default` in a `characters` line stands for that set, so `characters default U+2070-U+209F` draws the superscripts and subscripts as well.
`bn-font` leaves out any character that the font has no glyph for, and counts it.
`outlines capitals`, or `outlines` followed by characters written the same way, makes the image also store those characters' outlines, for letters far larger than text (Outlines, below).
`small-capitals`, on a line by itself, makes each serif and sans face also draw its font's small capitals of a to z; `oldstyle-figures` does the same for its old-style figures 0 to 9.
`bn-font` ignores everything from a `#` to the end of a line.

```
$ bn-font build courier.preset --out courier.bnfn
mono     regular     26 px:  381 glyphs (2075 lacking), pictures   20715 bytes; ascent 21, descent 9, line 29, x-height 12; underline at -2, 2 thick, strike-out at 7, 2 thick; no kerning; no ligatures; stems aligned in 173 glyphs
mono     regular     30 px:  381 glyphs (2075 lacking), pictures   27837 bytes; ascent 24, descent 11, line 34, x-height 14; underline at -3, 2 thick, strike-out at 8, 2 thick; no kerning; no ligatures; stems aligned in 176 glyphs
mono     regular     34 px:  381 glyphs (2075 lacking), pictures   35677 bytes; ascent 27, descent 12, line 38, x-height 16; underline at -3, 2 thick, strike-out at 9, 2 thick; no kerning; no ligatures; stems aligned in 178 glyphs
mono     bold        26 px:  381 glyphs (2075 lacking), pictures   22278 bytes; ascent 21, descent 9, line 29, x-height 12; underline at -2, 2 thick, strike-out at 7, 2 thick; no kerning; no ligatures; stems aligned in 165 glyphs
mono     bold        30 px:  381 glyphs (2075 lacking), pictures   29593 bytes; ascent 24, descent 11, line 34, x-height 14; underline at -2, 2 thick, strike-out at 8, 2 thick; no kerning; no ligatures; stems aligned in 166 glyphs
mono     bold        34 px:  381 glyphs (2075 lacking), pictures   37483 bytes; ascent 27, descent 12, line 38, x-height 16; underline at -3, 2 thick, strike-out at 9, 2 thick; no kerning; no ligatures; stems aligned in 174 glyphs
faces 6, pictures 173583 bytes, kerning 0 bytes, image 208897 bytes
```

`bn-font` rasterizes glyphs with FreeType's light hinting, which for TrueType fonts means FreeType's auto-hinter in light mode.
Light hinting snaps an outline to the pixel grid vertically but not horizontally.
`bn-font` reduces FreeType's 256 gray levels to the image's four levels.
One function draws a glyph through all of these steps, the stem alignment below among them (`fonts/include/fonts/glyph.h`).

Horizontally, the builder moves a glyph's vertical stems itself before FreeType rasterizes the glyph, in every face except italic ones (`fonts/include/fonts/stems.h`).
If a stem stayed where its outline puts it, it would fall on a different fraction of a pixel in each letter, and the same stem would be drawn as different columns of ink: on a panel that shows one bit per pixel, two pixels wide in one letter and three in the next.
So the builder moves each stem until its left edge lies on a pixel boundary, and the stem keeps its width.
It moves the parts of the outline between two stems in proportion, and the parts beyond the outermost stems by the same amount as the nearest stem.
Every stem of a given width is then drawn the same way in every letter of a face.

- The first stem of a glyph moves to one of the two pixel boundaries on either side of it.
  Each later stem moves to the whole number of pixels from the first stem that is nearest its original distance, so the space between two stems of a letter stays within half a pixel of the font's.
  For the first stem, the builder picks the boundary whose largest stem move is no larger than the other boundary's.
- In a glyph with one stem, the stem first moves at most half a pixel; in a glyph with several, each stem first moves less than a pixel.
  If the moved bitmap would then reach further past the advance width, or further before the pen, than it did, the builder shifts the whole glyph a pixel back, so a stem moves less than two pixels in all.
  If neither shift fits, the builder leaves the glyph unchanged.
- The glyph's advance width is still the outline's.
  Its record stores how far its left side and its right side moved, in 64ths of a pixel, and the measure includes these moves in the pen step (below).
  So two letters end up as far apart as the font places them, to the nearest pixel.
- A monospaced font, whose letters all have one width, keeps them that way.
  Its glyphs' records store no moves, and each letter is placed the same whole number of pixels after the one before, so the font's columns line up.
- In a face whose glyph records store no moves (an italic face, a face of a monospaced font, or a face where no glyph's sides moved), the records are two bytes shorter.
  So the moves occupy space only where there are some: 0.1 MB of a `noto` image.
- The builder finds a stem by a straight vertical edge of the outline that is at least a sixth of an em long.
  The stem's other side is the next point where a horizontal line meets the outline, at a curve or a straight edge, no more than a sixth of an em away.
  The builder leaves round and slanted strokes where they are.
- The alignment computes in 32-bit numbers, so it leaves a glyph unchanged if its outline reaches further than 16,384 pixels from the origin.
  A preset's largest size is 96 pixels, so no glyph of an image comes near that.

`build` reports, for each face except italic ones, how many of its glyphs had their stems aligned.
If a preset names a regular style for a serif or a sans but not all three of the other styles, `build` still builds it, with a warning for each missing style: the code that reads the image substitutes the nearest style that the role has.

**A fallback of several files** is one face, built from its first file.
Its metrics, its underline and strike-out, its glyph 0, its kerning, and its ligatures come from that font, and so do its outlines, where the preset requests them.
`bn-font` draws a character that the first font has no glyph for from the first of the later files that has a glyph for it, at the same size.
That character is not kerned with anything, and is not part of any ligature: a font's kerning and ligatures refer to its glyphs by numbers that mean nothing in another font.
`build`'s line for such a face counts the glyphs that the later files supplied:

```
fallback regular     30 px: 1458 glyphs (1848 lacking, 537 from the files after the first), pictures  145578 bytes; ascent 33, descent 13, line 45, x-height 17; underline at -5, 2 thick, strike-out at 10, 2 thick; kerning 2 pairs, 2 by 2; no ligatures; stems aligned in 575 glyphs
```

Whoever builds the image chooses which fonts a preset names: the repository contains no fonts, and a preset that names fonts on the builder's own computer need not be in the repository either.
Git ignores a folder named `fonts` at the top of the repository, so font files kept there cannot be committed by accident.
The bitmaps are not compressed; `bn-font sizes` (below) reports how many bytes they would occupy if they were.

A face has the kerning its font has.
The presets' fonts store their kerning in the GPOS table, as pair adjustments.
FreeType reads only part of GPOS, so `bn-font` reads the table itself (`tools/font/kerning.h`):

- the lookups of the `kern` feature for the default language system of every script that the font lists;
- each lookup's subtables in order, where a subtable that lists pairs passes a pair it does not list on to the next subtable, and a subtable of classes answers for every pair whose first glyph it covers;
- and, where several lookups adjust the same pair, the sum of their adjustments.

`bn-font` then rounds each pair's kerning to the nearest quarter of a pixel at the face's size, and groups the face's glyphs into classes that kern every pair by its rounded value.
It clamps a pair kerned by more than a signed byte of quarters (about 32 pixels) to that limit, with a warning.
It leaves out three things that a font may have, and `build`'s line for a face counts the first two:

- A kerning lookup that looks at more than two glyphs.
  The four fonts of Noto Sans have one each, for an accent on a dotless i before a bracket, and the four of Source Serif 4 have one, for the dot between two l's.
- Any adjustment of a pair other than to the first glyph's advance width.
  No font of the presets has any.
- Kerning across a mark that stands between two letters, since a table looked up by adjacent glyphs cannot express it.

`bn-font` does not read where a font positions a combining mark on each letter (the anchors in the `mark` and `mkmk` features of GPOS), so the image lacks those positions.
The line placer computes them from the bitmaps of the letter and the mark instead ([The line placer](line-placer.md)).

A monospaced font has no kerning, and its faces have none.
A face with more than 255 classes of either kind would be built without kerning, and `build` would report it; the most any font of the presets needs is 212.

A face has the ligatures that its font applies by default, and no others.
Which letters form ligatures differs from font to font, and a font that has a glyph for a ligature need not apply it.
A font records its ligatures in the GSUB table, which FreeType does not read, so `bn-font` reads that table too (`tools/font/ligatures.h`):

- the lookups of the `liga` feature, the feature for ordinary text, for the default language system of every script that the font lists;
- of those lookups, the ligature substitutions;
- and each substitution's ligatures in the order the font lists them, which is the order in which the font tries them.

`bn-font` keeps a ligature if every glyph in it is the glyph of a character that the image draws.
It rasterizes the ligature's own glyph for it if that glyph is not already some character's glyph.
The fonts of the presets form ligatures only of an f with the letters that follow it:

- Noto Serif and Noto Sans: two f's, an f and an i, an f and an l, and two f's with an i or an l, each with the glyph of its character (U+FB00 to U+FB04).
- IBM Plex Serif: an f with an i or an l; IBM Plex Sans: an f with an i.
- Source Sans 3: two f's, and one or two f's with a t.
- Source Serif 4: nine in its upright styles and sixteen in its italics, with a j, a b, an h, and a k among the letters an f joins with.
  Four of the nine and eleven of the sixteen use glyphs that no character has.

The monospaced fonts form no ligatures.
`build`'s line for a face counts what `bn-font` leaves out:

- a ligature of more than three glyphs, or one beyond the 255 that a face holds;
- anything under `liga` that is not a ligature substitution;
- and, where a font has more than one ligature lookup, a ligature of a later lookup that a single list cannot express as the font forms it.

A font applies one lookup to the whole line, and then applies the next lookup to the result; the image's list, in contrast, is tried once at each position in turn.
So `bn-font` leaves out a later lookup's ligature if it contains a glyph that an earlier lookup produces, or if an earlier lookup's ligature lies within it, because the font has formed that earlier ligature by then.
(One difference remains: where an earlier lookup's ligature begins inside a later lookup's ligature and extends past its end, the font forms the earlier lookup's ligature, and the list forms whichever begins first in the line.
No font of the presets has more than one ligature lookup.)
`bn-font` treats a lookup that skips marks as one that does not, so letters with a mark between them do not form a ligature.

A face's underline and strike-out are its font's own.
`bn-font` reads the top and the thickness of the underline from the `post` table, and those of the strike-out from the `OS/2` table; OpenType defines both as the top of the line measured from the baseline, in the font's units (OpenType 1.9.1).
`bn-font` rounds each value to the nearest pixel at the face's size, rounding halves up, the top and the thickness separately; a line with any thickness at all is at least one pixel thick.
So at 30 pixels, Noto's underline, whose top is a tenth of an em below the baseline and which is a twentieth of an em thick, is 3 pixels below and 2 thick; and its strike-out, 0.322 of an em up, is 10 pixels up and 2 thick.
A line for which the font specifies a thickness of zero, or has no table, is 0 thick in the image, which then records nothing for that line.

Where the preset requests small capitals, a face's small capitals are the glyphs its font draws in place of the letters a to z that the face draws.
A font records these in GSUB too, under the `smcp` feature, which `bn-font` reads (`tools/font/small_capitals.h`):

- the feature's lookups for the default language system of every script that the font lists;
- of those lookups, the single substitutions in either of their two formats: a number added to each glyph's number, or a substitute glyph listed for each glyph;
- and each letter's glyph passed through the lookups in turn, as a font applies them.

A letter that the font does not change has no small capital.
`bn-font` draws and kerns small capitals as it does the face's other characters, and kerns them with those characters: a capital before a small capital is kerned as the font kerns the two.
Noto has small capitals of a to z in all eight of its faces, and Source in its four upright faces, its italics having none; IBM Plex and Courier Prime have none.
Nearly all the lowercase letters that books style in small capitals are a to z, so `bn-font` draws no others: an accented letter, or a letter of another script, stays as written.

`bn-font` reads a face's old-style figures the same way, under the `onum` feature, for the figures 0 to 9 the face draws, and draws and kerns them the same way.

`bn-font info` prints what an image holds, and reads it with the same code that the firmware uses.
With `--glyphs` and some characters, it prints what each face has for those characters:

- the glyph's number;
- its advance width in quarters of a pixel;
- its bitmap's size, and the position of the bitmap's top left corner relative to the pen on the baseline;
- the sum of its ink levels;
- its two kerning classes;
- and how far its left side and its right side moved to align its stems, in 64ths of a pixel.

A face's own line ends with the number of kerning classes of each kind, and the number of ligatures.

```
$ bn-font info courier.bnfn --glyphs U+0041 U+0067 U+0020 U+03B1
image 208897 bytes, faces 6
mono     regular     26 px:  381 glyphs; ascent 21, descent 9, line 29, x-height 12; underline at -2, 2 thick, strike-out at 7, 2 thick; kerning 0 by 0; ligatures 0
  U+0041: glyph 34, advance 62, 16 by 15 at 0, 15, ink 249, kerning classes 0 and 0, sides moved 0 and 0
  U+0067: glyph 72, advance 62, 14 by 17 at 1, 12, ink 288, kerning classes 0 and 0, sides moved 0 and 0
  U+0020: glyph 1, advance 62, 0 by 0 at 0, 0, ink 0, kerning classes 0 and 0, sides moved 0 and 0
  U+03B1: no glyph
mono     regular     30 px:  381 glyphs; ascent 24, descent 11, line 34, x-height 14; underline at -3, 2 thick, strike-out at 8, 2 thick; kerning 0 by 0; ligatures 0
  U+0041: glyph 34, advance 72, 18 by 18 at 0, 18, ink 340, kerning classes 0 and 0, sides moved 0 and 0
  U+0067: glyph 72, advance 72, 16 by 20 at 2, 14, ink 392, kerning classes 0 and 0, sides moved 0 and 0
```

(The output continues in the same way for the other four faces.)

With `--kerning` and some characters, it prints every pair of those characters that a face kerns, and how many quarters of a pixel the face's kerning adds before the second glyph; a negative number places it closer.
The example below uses an image of the `noto` preset ([The presets](#the-presets)), with an A, a V, an r, a comma, and an o in the serif at 30 pixels.
A comma after an r moves four pixels closer, and a V after an A two and a half pixels closer.

```
$ bn-font info fonts.bnfn --kerning U+0041 U+0056 U+0072 U+002C U+006F
image 10647671 bytes, faces 50
...
serif    regular     30 px: 1982 glyphs; ascent 33, descent 9, line 41, x-height 17; underline at -3, 2 thick, strike-out at 10, 2 thick; kerning 111 by 92; ligatures 5
  U+0041 U+0056: -10
  U+0041 U+006F: -2
  U+0056 U+0041: -10
  U+0056 U+002C: -13
  U+0056 U+006F: -7
  U+0072 U+002C: -16
  U+002C U+0056: -13
  U+006F U+0056: -7
```

With `--ligatures` and some characters, it prints every sequence of two or three of those characters that a face replaces with a ligature, in the order the characters were given: the number of the ligature glyph, and its advance width.
For the same image, with an f, an i, and an l in the serif at 30 pixels:

```
$ bn-font info fonts.bnfn --ligatures U+0066 U+0069 U+006C
image 10647671 bytes, faces 50
...
serif    regular     30 px: 1982 glyphs; ascent 33, descent 9, line 41, x-height 17; underline at -3, 2 thick, strike-out at 10, 2 thick; kerning 111 by 92; ligatures 5
  U+0066 U+0066: glyph 1974, advance 85
  U+0066 U+0066 U+0069: glyph 1977, advance 120
  U+0066 U+0066 U+006C: glyph 1978, advance 120
  U+0066 U+0069: glyph 1975, advance 80
  U+0066 U+006C: glyph 1976, advance 79
```

And for an image of the `source` preset, in the serif's italic, where the last glyph that belongs to a character is 859 and the glyphs after it belong to the ligatures alone:

```
$ bn-font info source.bnfn --ligatures U+0066 U+0069 U+006C U+006A U+0074
image 7437286 bytes, faces 55
...
serif    italic      30 px:  871 glyphs; ascent 32, descent 11, line 41, x-height 15; underline at -1, 2 thick, strike-out at 9, 2 thick; kerning 161 by 145; ligatures 16
  U+0066 U+0066: glyph 855, advance 68
  U+0066 U+0066 U+0066: glyph 861, advance 101
  U+0066 U+0066 U+0069: glyph 858, advance 100
  U+0066 U+0066 U+006C: glyph 859, advance 100
  U+0066 U+0066 U+006A: glyph 863, advance 93
  U+0066 U+0066 U+0074: glyph 865, advance 105
  U+0066 U+0069: glyph 856, advance 67
  U+0066 U+006C: glyph 857, advance 67
  U+0066 U+006A: glyph 868, advance 60
  U+0066 U+0074: glyph 870, advance 72
```

`bn-font sizes` reports how many bytes an image's bitmaps would occupy in encodings other than the image's own, which stores them uncompressed.
It helps in choosing an encoding, and in estimating from the fonts themselves how many sizes a partition has room for.
It modifies nothing, and the firmware reads none of these encodings.
It reports, for the faces of each size and for all faces together:

- **run-length, per glyph**: each glyph by itself, as runs of pixels of one level, a byte per run: the level in two bits and the length, at most 64, in six bits;
- **DEFLATE, per glyph**: each glyph by itself, compressed by zlib at its highest compression level;
- **smallest, per glyph**: each glyph in whichever of those two encodings, or uncompressed, is smallest for it; the last line reports how many glyphs used each;
- **DEFLATE, groups** of 16, 64, and 256 glyphs, in the order the face stores them, and **DEFLATE, per face**, the whole face as one group: compressed together, so that drawing one glyph requires decompressing its group.

```
$ bn-font sizes courier.bnfn
image 204274 bytes: tables 30742, pictures 173532
26 px: 2 faces, 762 glyphs
  uncompressed               42936 bytes  100%
  run-length, per glyph      59808 bytes  139%
  DEFLATE, per glyph         40227 bytes   94%
  smallest, per glyph        39164 bytes   91%
  DEFLATE, groups of 16      24637 bytes   57%
  DEFLATE, groups of 64      22265 bytes   52%
  DEFLATE, groups of 256     19509 bytes   45%
  DEFLATE, per face          17993 bytes   42%
```

(The output continues in the same way for 30 px and 34 px.)

```
all: 6 faces, 2286 glyphs
  uncompressed              173532 bytes  100%
  run-length, per glyph     212260 bytes  122%
  DEFLATE, per glyph        147191 bytes   85%
  smallest, per glyph       145003 bytes   84%
  DEFLATE, groups of 16      87311 bytes   50%
  DEFLATE, groups of 64      79295 bytes   46%
  DEFLATE, groups of 256     69193 bytes   40%
  DEFLATE, per face          63406 bytes   37%
smallest, per glyph: 699 uncompressed, 76 run-length, 1511 DEFLATE
```

Antialiased letters compress poorly as runs: an edge is a pixel or two of each gray level, so at a byte per run the encoding occupies more than the uncompressed bitmap.
A single glyph is too little data for DEFLATE to find much to compress, and DEFLATE saves more on a glyph the larger the size; compressed together, glyphs shrink to between about a third and three fifths of their size, less in larger groups.
The compressed sizes are zlib's, and another version of zlib may produce a few bytes more or fewer.

## The presets

You can make a fonts image without supplying any fonts.
The build has presets, each a serif and a sans in four styles and a monospace face in two styles.
The build downloads their font files from their makers' repositories, at a commit it names, and checks each file against a hash (`third_party/fonts`).
It downloads them when an image is requested, not when the build is configured:

```
cmake --preset host
cmake --build --preset host --target raster-fonts      # writes build/host/fonts/fonts.bnfn
```

The build also writes `fonts-notices.txt` beside the image, with the licenses that have to go with an image that you give to someone ([Give someone a firmware](building.md#give-someone-a-firmware)).
For a preset file of your own it writes none, because it does not know the terms of your fonts.

Options given when the build is configured choose the typefaces:

| | |
|---|---|
| `-DBN_FONTS=noto` | Noto Serif and Noto Sans. This is the default |
| `-DBN_FONTS=plex` | IBM Plex Serif and IBM Plex Sans |
| `-DBN_FONTS=source` | Source Serif 4 and Source Sans 3 |
| `-DBN_FONTS=/a/preset/of/ones/own` | Whatever that preset names: its own font files, at its own sizes |
| `-DBN_FONTS_MONO=courier-prime` | Courier Prime as the monospace face. This is the default |
| `-DBN_FONTS_MONO=family` | The family's own: Noto Sans Mono, IBM Plex Mono, or Source Code Pro |

Each of the build's own presets, `noto`, `plex`, and `source`, is six files in `tools/font/presets`, read together:

- `ladder.preset`, which lists the sizes;
- the family's faces;
- a monospace face;
- `oldstyle-figures.preset`, which requests old-style figures;
- `small-capitals.preset`, which requests small capitals;
- and `symbols.preset`, which adds symbols (below).

`bn-font build` accepts any number of presets and reads them together.
With `--fonts FOLDER`, it finds the font files that the presets name relative to that folder instead of each preset's own folder, which is how the build points the presets at the files it downloaded.
There are five sizes, 22, 26, 30, 34, and 38 pixels per em, each 12% to 18% larger than the one before; 30 is the book viewer's initial text size.
On the X4's panel they correspond to about 7, 8.5, 10, 11.5, and 12.5 points in print.
Plex and Source have fewer of the image's characters than Noto has (about 900, and about 900 to 1,500, per face, against about 2,030).
So their images also include Noto Sans, as the fallback face, for the characters they lack.

`symbols.preset` adds characters that books use beyond the default set (`characters default ...`): the superscripts and subscripts, the two- and three-em dashes, the full block and the three shades, and the technical symbols, the geometric shapes, the miscellaneous symbols, and the dingbats.
Books repeat the full block, U+2588, to black out a name or a passage: its glyph is as wide as its advance width, so a run of them is a solid bar.
The books of `corpus/` use only the dashes of the Supplemental Punctuation block.
The rest of the block, editorial marks and historic punctuation, would occupy 0.25 MB of a `noto` image, and the preset notes where to widen its range to include it.
Noto Serif and Noto Sans have the superscripts and the dashes, and almost none of the arrows, the mathematical operators, or the symbols.
So `symbols.preset` adds three of Noto's files to the fallback, after Noto Sans where the family's preset names it:

- Noto Sans Math, which has every arrow and mathematical operator, the geometric shapes, the full block and the shades, and over half the technical symbols;
- then Noto Sans Symbols and Noto Sans Symbols 2, which between them have the rest of the symbols and the dingbats, all but 19 characters, 15 of them emoji.

The images as built, measured against the 14 MB (14.68 million bytes) of the `fonts` partition that they must fit in:

| Preset | Monospace face | Faces | Image | Of it kerning | Of it outlines |
|---|---|---|---|---|---|
| `noto` | Courier Prime | 55 | 11.93 MB | 0.63 MB | 0.45 MB |
| `noto` | Noto Sans Mono | 55 | 14.03 MB | 0.63 MB | 0.45 MB |
| `plex` | Courier Prime | 55 | 8.49 MB | 1.71 MB | 0.30 MB |
| `plex` | IBM Plex Mono | 55 | 9.00 MB | 1.71 MB | 0.30 MB |
| `source` | Courier Prime | 55 | 8.69 MB | 1.18 MB | 0.29 MB |
| `source` | Source Code Pro | 55 | 9.38 MB | 1.18 MB | 0.29 MB |

Each image has:

- the outlines of the capitals that a paragraph may begin with, for every style of its serif, its sans, and its fallback (`ladder.preset` requests them: "Outlines, for letters larger than text", below);
- the old-style figures 0 to 9 in each face of its serif and its sans, which all three families have in every face (`oldstyle-figures.preset`);
- the small capitals of a to z in each face of its serif and its sans that has them (`small-capitals.preset`);
- and the characters and the fallback of `symbols.preset`.

`noto` with its own monospace face is the largest, and leaves 0.65 MB of the partition free.
Old-style figures occupy 0.04 MB of each image, and add nothing to its kerning.
Small capitals occupy 0.22 MB of a `noto` image, 0.12 MB of it in kerning, since a face's small capitals add their own classes to its kerning table.
They occupy 0.17 MB of a `source` image.
`plex` has no small capitals to store.
The symbols occupy 0.97 MB of a `noto` image: 0.1 MB of it is the superscripts and the dashes that its serif and its sans draw, and the rest is the fallback.
With them, the `noto` image with Courier Prime leaves 2.75 MB of the partition free.
They occupy 1.08 MB of a `plex` image, 0.28 MB of it in kerning, since IBM Plex kerns its superscripts, and 1.00 MB of a `source` image.

Ligatures occupy little of an image: eight bytes each, 2 KB of a `noto` image and under 1 KB of a `plex` image.
They occupy 45 KB of a `source` image, where `bn-font` rasterizes and kerns glyphs for most of them.

```
$ bn-font build ladder.preset noto.preset mono-courier-prime.preset oldstyle-figures.preset small-capitals.preset symbols.preset --fonts FOLDER --out fonts.bnfn
serif    regular     22 px: 2063 glyphs (1279 lacking), pictures  108426 bytes; ascent 24, descent 7, line 30, x-height 12; underline at -2, 1 thick, strike-out at 7, 1 thick; 26 small capitals; 10 old-style figures; kerning 43337 pairs, 131 by 104; 5 ligatures; stems aligned in 846 glyphs
serif    regular     26 px: 2063 glyphs (1279 lacking), pictures  145955 bytes; ascent 28, descent 8, line 35, x-height 14; underline at -3, 1 thick, strike-out at 8, 1 thick; 26 small capitals; 10 old-style figures; kerning 43368 pairs, 131 by 104; 5 ligatures; stems aligned in 954 glyphs
...
mono     bold        38 px:  383 glyphs (2923 lacking), pictures   47209 bytes; ascent 30, descent 13, line 43, x-height 18; underline at -3, 2 thick, strike-out at 10, 2 thick; no kerning; no ligatures; stems aligned in 176 glyphs
fallback regular     22 px: 1458 glyphs (1848 lacking, 537 from the files after the first), pictures   79742 bytes; ascent 24, descent 10, line 33, x-height 12; underline at -4, 2 thick, strike-out at 7, 2 thick; kerning 2 pairs, 2 by 2; no ligatures; stems aligned in 571 glyphs
...
serif    regular     outlines:  451 glyphs (7 lacking, 0 left out), 22160 points, 63889 bytes; 1000 units to the em, ascent 1069, descent 293, cap height 714, x-height 536
...
fallback regular     outlines:   68 glyphs (390 lacking, 0 left out), 1374 points, 4475 bytes; 1000 units to the em, ascent 1069, descent 423, cap height 714, x-height 536
faces of outlines 9, outlines 451548 bytes
faces 55, pictures 9535097 bytes, kerning 631257 bytes, image 11927179 bytes
```

The `raster-fonts` target runs this command.

All of these typefaces are under the SIL Open Font License; `THIRD_PARTY.md` (Fonts in a firmware) describes what the license requires of a firmware distributed with an image made from them.
The tests read each preset with either monospace face, and with `symbols.preset`.
`e2e.FontTool` checks that every font file a preset names is one that the build pins with a commit and a hash.
The reader tests use all thirteen built-in Noto files.
The kerning, ligature, small capitals, and outline tests use Noto Serif Italic and Noto Sans Regular.
The fallback test uses Noto Sans Regular with Courier Prime.

## A fonts image for the books on a card

`bn-bundle characters` lists the characters that the imported chapters of the given bundles use, as a preset that names only characters ([Segments](segment.md) describes where a chapter stores them).
Its `characters` line names:

- the books' characters that a page draws (no control characters, and none that are never drawn, such as a soft hyphen);
- and the characters that the firmware draws itself, whatever a book contains: Basic Latin, the hyphen shown at the end of a line that ends inside a word, the disc, circle, and square that mark a list item, and U+FFFD.

Its lines that begin with `#` report how many characters there are.
With `--fonts IMAGE`, they also report how many of the characters a page draws are in no face of that image, and which ones.
When `bn-font build` reads it with a family's presets, its characters replace the default set, because `bn-font build` draws exactly the characters that the presets name between them, and draws the default set only when none of them names any.
So you can make an image for exactly the books on a card.
`symbols.preset` names the default set as well as its own characters, so leave it out of an image of only the books' characters.

```
./build/host/tools/bundle/bn-bundle characters /Volumes/CARD/imported/*.bundle > library.preset
./build/host/tools/font/bn-font build tools/font/presets/ladder.preset tools/font/presets/noto.preset \
    tools/font/presets/mono-courier-prime.preset library.preset --fonts build/host/_deps/fonts --out library.bnfn
```

For *Alice's Adventures in Wonderland* and the Pushkin in `corpus/`, checked against an image of Courier Prime alone, which has no Cyrillic (`characters alice.bundle pushkin.bundle --fonts courier.bnfn`):

```
# 2 bundles, 18 chapters: characters 145 in 4 rows.
# 144 drawn, 54 of them in no face of courier.bnfn: U+0410-U+0415 U+0417-U+0418 U+041A-U+041B U+041D-U+0423 U+0425-U+0427 U+042D-U+0449 U+044B-U+044F
characters U+0020-U+007E U+00A0 U+00F9 U+0410-U+0415 U+0417-U+0418 U+041A-U+041B U+041D-U+0423 U+0425-U+0427 U+042D-U+0449 U+044B-U+044F U+2010 U+2014 U+2018-U+2019 U+201C-U+201D U+2022 U+2122 U+25AA U+25E6 U+FFFD
```

The tool holds the characters of all the bundles together in at most 120 rows of 256, as a chapter holds its characters; if they need more, its first `#` line ends ", and more with no room".
The tool and the reader check the same rows in character order, 32 bits at a time.
They skip empty words, visit just the set bits in sparse words, and scan all 32 positions in dense words.
It writes no preset only where the characters it would draw, the books' and the firmware's own, need more than 120 rows.
`bn-bundle figures --fonts` and the import check report the same for one book: [Importing books on a device](import-check.md).

## Measuring a new size on the host

The host trial in `tools/font/size_metrics.h` measures one scalable serif or sans face at a requested size without rasterizing its glyphs.
The reader still uses the sizes and pictures in its installed image.
The trial leaves that image, the settings file, and the size menu unchanged.

`SizeMetrics::Open()` borrows the font bytes, opens the first face, and reads the kerning and ligatures for the requested character ranges.
The builder and the trial use the same glyph numbers and font units, including glyphs that represent ligatures but have no character in those ranges.
The builder collects every kerned pair.
The trial builds an index one row at a time as it reads the font.
Glyphs that kern alike before all other glyphs share a row, and glyphs that kern alike after all others share a column.
The index lists the row of each first glyph and the column of each second glyph.
For each row it stores only the nonzero adjustments, each with a two-byte column number and a four-byte signed amount in font units.
`Choose()` prepares one size at a time and keeps it until the size changes.
It hints and aligns each covered glyph, including the space and the missing glyph, and derives the picture bounds from the aligned outline.
This costs a pass over the chosen character set even for a short paragraph.

For a single style, `PrepareParagraph(size, text, limit)` prepares the entries needed by a UTF-8 paragraph.
It includes the missing glyph, space, x for the x-height, and the hyphen the layout uses (U+2010 if available, otherwise U+002D).
It keeps two- and three-letter substitutions in the font's order, including shorter ones that can occur at a line break.
A line feed ends the line without requesting a glyph and prevents ligatures across the break.
By default, at the same size it appends new entries, so a later paragraph can introduce an earlier character without changing any existing glyph index.
Only the new entries need hinting and alignment, though growth rebuilds the layout tables.
Reacquire the face after each call.
The limit counts all entries at this size, up to 65,536.
If the text would exceed it, the call returns `kLimit` and leaves the current face intact.
`LastMeasured()` counts the entries measured by the last call to either method.

The [paragraph setter](paragraph-setter.md) and [line placer](line-placer.md) use the usual face with its quarter-pixel advances, stem moves, scaled kerning classes, and substitutions.
Letter spacing needs the actual bounds to distinguish ink from a gap.
The in-memory face points all its pictures at one blank area as large as the largest picture.
Only the metrics and glyph indices of that face are for use in layout.
`TableBytes()` counts these tables, the blank area, and the mapping to the size-independent plan.
It excludes the font file, FreeType, the size-independent plan, temporary working memory, and the cache.
The plan still maps the whole requested character set to font glyphs.
`PlanBytes()` counts the bytes in that mapping, the ligature records, and any kerning index the trial owns.
It excludes fixed-size views, read-only images, and the kerning workspace supplied by the caller.
Neither count includes unused vector capacity or allocation overhead.

For each selected row the trial reads the adjustments for the selected columns and rounds them to quarters of a pixel.
It uses one glyph per class on each side of a pair, then assigns the resulting classes to every glyph that shares them.
An image omits kerning for a face with more than 255 classes on either side, so a paragraph from that face must omit it too.
The index gives the class counts for the full set in font units.
Rounding to a size can merge classes but never split them, so a font within the limit there is within it at every size.
Only a font over that limit needs its full set counted again at each new size.

After the placer has chosen each glyph, `PictureFor()` looks up its picture in the [glyph store](glyph-store.md).
The key uses the font file checksum, the font's glyph number, the size, and the drawing rules.
Plans that apply light hinting uniformly use rules version 2.
Built-in plans with selective hinting use version 4 so their measurements and pictures stay separate from earlier results.
This keeps the key stable when the character set changes, even for ligatures.
On a miss the trial draws just that glyph, checks its metrics against the layout, and tries to store it.
A full store still allows drawing from scratch memory.
The caller controls eviction.

### Reading kerning from a mapped image

After opening a font on the host, call `SizeMetrics::KerningImage()` to build a read-only index for its character set.
Pass that image and a separate writable buffer to another `SizeMetrics::Open()` as `SizeMetrics::MappedKerning`.
Keep both buffers available while the face is open.
The second trial still reads the font's glyph mapping and ligatures, but skips building the kerning index.
It rejects an image for a different font or a different sequence of font glyph numbers.

`draw::KerningTable` reads the image in place and allocates no memory.
For `n` glyphs, including glyph zero, `WorkBytes(n)` gives the required buffer size of `n * (n + 2)` bytes.
The trial caps the selection at 64 glyphs to bound the pair matrix and the work of comparing its rows and columns.
At that limit the buffer occupies 4,224 bytes.
The buffer holds two class numbers for each glyph, and then a matrix of adjustments.
The matrix has one row and one column for each class of the image that the selection uses.
Many glyphs share a class, so the reader looks up far fewer pairs than if each glyph had its own row and column.
It scales the adjustments to the size, merges the rows and columns that are then identical, and compacts the matrix in place.
The host copies the resulting classes and table into the layout image before reusing the buffer.
This bound covers only kerning.
FreeType, the remaining plan, and the layout builder use other memory.

`PrepareParagraph()` returns `kLimit` before changing the face if the selection exceeds either the workspace or the glyph limit.
`Choose()` still requests the full set, so it clears the size and returns false if the full set cannot fit.
Opening without a mapped image retains the host trial's original limits.

The image uses little-endian integers.
The 36-byte header holds `BNK` and version 1, then CRC-32 values for the font file and the ordered list of four-byte font glyph numbers.
Four two-byte counts give the number of first glyphs, second glyphs, rows, and columns.
The last fields are four bytes for units per em and a 12-byte mask for sizes 1 through 96.
Bit zero of the first byte represents size 1.
A set bit means the entire face fits the class limit at that size.
The host computes these bits so the reader can decide whether to apply kerning without preparing the full face.

The first and second glyph lists follow, each in increasing glyph order.
Each entry holds a two-byte font glyph number and a two-byte row or column number, starting at zero.
Four-byte indices give each row's first pair and the end of the last row.
Each pair holds a two-byte column number and a signed four-byte adjustment in font units, in increasing column order within each row.
A final CRC-32 covers all preceding bytes.

### Reading a complete face plan

Use `SizeMetrics::PlanImage()` on a host face opened without a mapped image to prepare the character map, font glyph numbers, ligatures, and kerning together.
Call `draw::FacePlan::Bind(font, image)` once for the built-in font.
It checks both checksums, the order of the characters, the glyph and ligature records, and the embedded kerning index.
A failed bind clears the view.

A plan opened by `TryOpenPlan` reports `HasTables()` but leaves `Font()` empty and `IsBound()` false.
Keep the built-in face open while using the tables.
Pass the bound view, a face role, and a `SizeMetrics::Workspace` to `SizeMetrics::OpenMapped()`.
The trial copies the view and opens FreeType without repeating the checksum scans or building the tables again.
Keep the font and image unchanged as long as any view or open face uses them.
Supply two separate writable buffers, both outside the font and its image, for the lifetime of the face.
The trial uses `scratch` during preparation and keeps the current layout in `tables`.
The caller can reuse the contents of `scratch` between calls.

The 20-byte little-endian header holds `BNP` and the version number, the font file's CRC-32, and three four-byte counts for characters, glyphs, and ligatures.
The sorted four-byte code points start at plan index one.
The four-byte font glyph numbers start with the missing glyph at index zero, followed by one entry per character and then any unencoded ligature outputs.
Each ligature holds four two-byte plan indices in substitution order, with three inputs and one output.
A zero third input denotes a two-letter ligature.
Version 1 applies light hinting uniformly.
Version 2 adds a bitmap after the ligatures, one bit per file glyph number through the largest mapped number, rounded up to a whole byte.
Bit zero of the first byte selects light hinting for glyph zero.
Characters that share a glyph always share its hinting, even when a picture lookup has only the file glyph number.
The complete kerning image follows, including its own checksums.
A final CRC-32 covers all preceding bytes in the plan.

### Fitting a paragraph in the workspace

The mapped trial selects up to 64 glyphs, including the missing glyph.
It reserves 256 bytes in the open face for their indices in the plan.
`TableBytes()` counts only the used entries in that array plus the occupied bytes in `tables`.
The trial calculates the whole image size, including the shared blank area, before writing any part of it.
It writes the same ranges, metrics, kerning, and ligatures as the offline builder.

`ScratchBytes()` reports how much of `scratch` the last preparation used.
For a successful build, let `c` be the smallest of the requested limit, 64, and the number of glyphs in the plan.
For `n` selected entries and `l` ligatures in the complete plan, allow the following space.

| Temporary data | Bytes |
|---|---:|
| Candidate indices | `4 * c` |
| Original glyph numbers, character ranges, and measurements | `24 * n` |
| Ligature records | `8 * l` |
| Kerning | `n * (n + 2)` |

An 8 KiB scratch buffer fits the maximum of 64 entries and 255 ligatures, including up to three bytes for alignment.
The output buffer has its own limit because the sizes of the kerning table and the largest blank picture depend on the face and size.
These bounds cover selection and layout.
FreeType, the working memory for aligning a glyph's stems, drawing, and the picture store use separate memory.

The [X4 paragraph check](render-check.md#the-x4-paragraph-check) also bounds the memory for a single glyph.
The builder normally grows the arrays in `GlyphWork` and `Picture` as needed.
Calling `GlyphBuffer::Bind()` supplies fixed storage for one array, which must remain available until the last use of that buffer.
If the points or stem arrays fill up, alignment stops before moving any point.
`MeasureGlyph()` and `DrawGlyph()` report `kTooLarge` if the outline exceeds these limits.
`DrawGlyph()` also reports `kTooLarge` if the packed pixels do not fit.
Discard the failed glyph before reusing the buffers.

If `PrepareParagraph()` returns `kLimit`, finish using all local glyph indices before retrying with `SizeMetrics::Coverage::kReplace` as the fourth argument.
This selects just the new paragraph and can change every local index.
The mapped trial keeps FreeType open and reuses the measurements of any entries shared at the same size, by their indices in the plan.
Picture keys still use the original font glyph numbers.
Reacquire the face on success.
If even the replacement exceeds the glyph limit or either buffer, the old face remains usable at its previous size.
Use the installed font for the entire new paragraph in that case.
Splitting the paragraph or changing fonts midway can change kerning, ligatures, and line breaks.

### Running the comparison

Run the comparison with a host build that includes `bn-font`.

```sh
cmake --build --preset host --target tools_tests
build/host/tests/tools_tests --gtest_filter='SizeMetrics.*:KerningTable.*' --gtest_output=xml:build/size-results.xml
```

At 31 pixels per em the tests compare Noto Sans Regular against a separate image built at that size for printable ASCII.
They compare line breaks, letter spacing, pair adjustments, ligatures, pen positions, and placed glyph bytes with an empty store, on a second pass, and after erasure.
The XML records the table and image sizes and the number of draws on each pass.
For the default character set it also records the bytes in the full pair list, the index, the mapped image, the remaining plan, and the sample paragraph's kerning buffer.
The tests compare both sets of class assignments and every adjustment in the resulting tables.
The complete plan tests report the image size, the size of the bound view, and the bytes in tables the trial owns.
The paragraph tests also record how many entries each method measures for printable ASCII and for the default character set.
They check that growing the face keeps the first paragraph's glyph indices and reuses its pictures.
They report scratch usage and the number of new measurements when one paragraph replaces a full selection.
They check that a short buffer leaves the previous face usable even for a picture that the cache lacks.
The [X4 paragraph check](render-check.md#the-x4-paragraph-check) uses the same selector and layout writer to compare preparation costs on a device.
The tests also draw Noto Serif Italic through a one-slot store and check reuse after changing the character set or size.
One test draws a space after a letter whose stems moved, because the trial draws every glyph into the same picture.

## Reading the image

`draw::FontImage` (`draw/font.h`) opens an image and returns its faces.
A device maps only the parts of the image that it needs, and the desktop application and the command-line tools read the whole file into memory first.
`FontImage` finds a face by number, by role, style, and size, or as the nearest style that a role has at a size: bold italic falls back to bold, then to italic, and any of them to regular.
`draw::FontCatalog` groups records of one open image into families without copying their tables or pictures.
A `FamilyId` pairs the image role with a family number, and a `FaceId` adds the style.
A bitmap lookup also takes the pixel size.
The catalog tries the nearest style within the requested family for both bitmaps and outlines.

The catalog numbers families from zero in declaration order within each role.
A lookup by role alone uses family zero.
`Count()` and `Name()` enumerate reading families and `Preferred()` maps a saved name to its current number, falling back to zero.
An image without names has at most one reading family per role, with an empty name.
A caller can override the image's mapping with a separate table of one byte per bitmap and outline record in image order.
The catalog borrows that table for its lifetime.
A nonempty override of the wrong length matches no faces.
The [face setting](face-setting.md) uses only family zero for monospace text, fallback characters, the serif or sans that contrasts with the reader's choice, and [screen text](screen-text.md).
So a table must number those faces zero, because the setting ignores them under any other number and reports no error.

A `draw::Face` returns the glyph for a code point, with the glyph's bitmap as a span of the image's own bytes; nothing is copied, and nothing is allocated.
`Face::Kern()` returns how much further along a glyph is placed after another glyph of the same face, in quarters of a pixel.
Before kerning or joining glyphs the face checks both the face number and the address of each picture in its image.
Two runtime tables can each supply face zero, but a pair or ligature cannot span their images.
`Face::Ligature()` accepts consecutive glyphs and reports whether the face draws one glyph in place of the first two or three, and which glyph: the first ligature in its list that is made of them.
It forms ligatures only of its own glyphs.
`FontImage::Lines()` reports where a face's font draws its underline and its strike-out, from a record that the image stores for each face after the faces' own records.
Two bytes of the header count these records, and are zero in an image that has none.
Such an image reports no lines, and firmware that does not read line records opens an image that has them as it would open one without.

`bn-font` also writes a checksum so the reader can tell when a change of fonts could affect pagination.
Bit 0 of header byte 5 marks its presence in a version 2 image.
The four bytes after the tables of faces, outlines, and lines hold the checksum in little-endian order.
`bn-font` computes the CRC-32 in file order, skipping those four bytes and the pixels of each face's bitmaps.
It includes the outlines because the pager measures them to fit text beside a drop cap.
`FontImage::LayoutChecksum()` reads this value without mapping any faces or verifying the image contents.
It returns an empty optional for older images, distinct from a checksum of zero.
Older readers ignore the flag and find the glyphs by their offsets as before.

When the preset names families, bit 1 of header byte 5 marks a family table immediately after the checksum.
Bits 2 through 7 give the number of named families.
One byte per bitmap record followed by one per outline record gives each face's number within its role, zero for roles without names.
Each name then occupies 48 bytes in declaration order, with one byte for the role, one for the length, and up to 46 UTF-8 bytes padded with zeros.
The layout checksum includes these assignments and names.
Bit 7 of the role byte marks a family whose glyphs come from a font file in the partition and not from this image.
`bn-font` sets the bit for every family of a preset that has the `runtime-reading` directive, and rejects the preset if one of them has no regular font file.
When the image opens, `FontImage` checks the names and the numbers, and that every other family has a regular face or a regular face of outlines in the image.

The code that reads the image does not trust it, even though the firmware's own build made it: a partition can hold anything.

- **Opening** checks the header and each face's record, and rejects an image with more than 1,024 faces.
  It rejects an image in which any face's tables extend outside the image, or that has line records for some of its faces but not all.
  It reads only as many bytes as the length that the image records, so a partition larger than its image causes no problem.
- **Finding a glyph** is a binary search of the face's ranges of code points: at most 33 steps (`Face::kMostSteps`), whatever the tables hold, and `LastSteps()` reports how many steps it took.
  A face does not return a glyph whose bitmap would extend outside the face's bitmaps.
- **Kerning** two glyphs reads one byte of the face's table.
  Opening the image checks that the whole table lies inside the image.
  `Face::Kern()` returns no kerning for a glyph whose record names a class that the table has no row or column for.
- **Finding a ligature** reads the face's list of at most 255 ligatures once.
  Opening the image checks that the list lies inside the image.
  `Face::Ligature()` does not form a ligature whose glyph the face cannot return.
  So that a caller need not search the list for every glyph of a text, `Face::LigatureFirsts()` returns a bitmask of the glyphs that begin a ligature (64 bits, one for each remainder of a glyph's number divided by 64), which it computes by reading the list once.
  A glyph whose bit is not set begins no ligature.
- **RAM**: an image uses under 300 bytes, mostly for the list of faces it holds (below).
  The hardware layer uses about 0.6 KB to track the ranges it has mapped.
  On the X4 and X3 with the ROM flash driver, the [mapping pool](#fonts-on-a-device), its metrics, and the callback code in RAM together use about 1.7 KB more.
  **Flash**: about 5 KB for the code that reads the image, about 6 KB for the measure below, and under 1 KB for mapping the partition, as compiled for the device, besides the image itself.

There are two ways to open an image.
When code opens an image from a span of bytes, the whole image is readable and every face has its glyphs from the start.
The tools and the tests open images this way.
A device does not have the address space to map a whole image ([Fonts on a device](#fonts-on-a-device)).
There the firmware opens the image through a `core::ByteMap` (`core/byte_map.h`), which maps a range of bytes on request and unmaps it when it is released.
Only the header, the tables of faces and of their lines, and the optional checksum and family table stay readable, at most 62,292 bytes.
A face then reports its role, style, size, metrics, and lines, and can be found by them, but has no glyphs until it is held (`FontImage::Hold()`).
Holding a face maps the one range of the image from the start of the face's first table to the end of its last.
In an image that `bn-font` made, that range is the face and nothing else, since `bn-font` writes a face's tables and bitmaps together.
A `FontImage` keeps at most sixteen faces held at once, and `ReleaseFaces()` releases them all.
The code that lays out a page holds the faces that the page uses, and releases them when it changes faces.
The book viewer's page finder releases them when a page begins with more than eight held.
`Hold()` fails for a face that there is no room to map, and that face has no glyphs.
A glyph records where in the image its bitmap is, and `FontImage::Bytes()` returns the bitmap again from that position while the glyph's face is held.
A page stores a glyph in four bytes this way.
For the live reader trace, `FaceForPicture()` identifies a placed bitmap by its offset and length using only the face directory.
An empty span, a span outside the picture data, or a span shared by several faces returns an invalid face.
`FontImage` does not choose a held face to release to make room for another.
Code that needs to lay out a page in more faces than there is room for must make that choice itself.

`layout::FaceMeasure` (`layout/face_measure.h`) is the `TextMeasure` that measures text in these faces.
The caller assigns each of the paragraph setter's styles a face and a fallback face of its own, because a page's styles may use more than one size.
The face setting assigns a book's styles their faces ([The face setting](face-setting.md)).
The caller may also set a style's rise (`SetRise()`), which is how far above or below its line's baseline the style's text is drawn.
The rise changes nothing that the measure measures.
A style may use small capitals (`SetSmallCapitals()`).
Its lowercase letters a to z are then drawn and measured as its face's small capitals of them (U+F761 to U+F77A) where the face has them.
A letter that the face has no small capital of is drawn as written where the face has small capitals of other letters, and as its capital, from the face or else the fallback, where the face has none at all.
The measure never uses the fallback face's small capitals.
Looking up such a letter takes one search of the face's ranges, for the small capital instead of the letter, or two searches where the face has no small capital of it but has the letter or, in a face without small capitals, the capital.
The measure examines a face for small capitals once, the first time it needs to, and again only after a face is set: at most 26 searches.
Looking up a letter that is not in small capitals costs one check of its style besides the usual search.
A style may use old-style figures (`SetOldstyleFigures()`), and its figures 0 to 9 are then drawn and measured as its face's old-style figures (U+F730 to U+F739) in the same way.
A style may have letter spacing (`SetLetterSpacing()`), a whole number of pixels, positive or negative, which the measure adds after each character ([The face setting](face-setting.md#letter-spacing)).
The letters of such a style form no ligatures.
For a character, the measure uses the glyph of its style's face if that face has one, otherwise the glyph of the style's fallback face if that face has one, and otherwise the style's face's glyph 0.
A byte that is not valid UTF-8 is drawn as U+FFFD, which the measure finds as it finds any other character (among the presets' typefaces, Noto and IBM Plex have a glyph for it, and Source and Courier Prime do not).
A style number from 0x8000 up stands for an inline picture, and states the picture's width (`PictureStyle()`, [The paragraph setter](paragraph-setter.md)).
Such a style has no face and no rise: the measure counts each byte in it that does not continue a character as a picture of that width, with no kerning beside it and no hyphen after it.

Some characters are never drawn and occupy no space, whatever glyph a face has for them.
They are the 4,174 code points that Unicode recommends displaying as nothing when no glyph is available for them (the property `Default_Ignorable_Code_Point`; `FaceMeasure::Drawn()`).
A soft hyphen and a zero width space are two of them.
Books use others:

- a word joiner (U+2060) or U+FEFF before a dash or an ellipsis, where no line may end;
- a variation selector (U+FE0E) after an arrow or another symbol, which requests the symbol's plain form rather than its colored one;
- a zero width non-joiner between letters that must not form a ligature;
- and the marks that set the direction of text.

If the measure looked these up like other characters, each would be drawn as the face's glyph for a missing character, in the middle of a line.
Nothing is kerned or joined into a ligature across one of them: the glyph before it is followed by the next glyph the way the last glyph of a word is, by its own advance width.
So an `f` and an `i` with a zero width non-joiner between them stay two glyphs, as the non-joiner intends.
An `f` and an `i` with a word joiner between them also stay two glyphs, although a shaping engine would join them.

Every glyph is drawn on a whole pixel, and for any given pair of glyphs, the second is always the same number of pixels after the first.
That distance is the first glyph's advance width plus the face's kerning for the pair, added in quarters of a pixel and then rounded to the nearest pixel, with halves rounded up, and never less than zero (`FaceMeasure::PenStep()`).
An image stores advance widths in quarters of a pixel.
The obvious way to use them, adding them up and drawing each glyph at the pixel nearest the pen's position, places the same two letters a pixel further apart in one place than in another, depending on the fraction left over before them.
With an `o` of 17 and a quarter pixels, two of them are 17 pixels apart three times out of four and 18 pixels apart the fourth time.
That unevenness is visible on a page, so the measure rounds each step, not the pen position.
It adds the kerning before rounding, because half a pixel of kerning rounded by itself would become either a whole pixel or nothing.
So a kerning of less than half a pixel moves a letter either a whole pixel or not at all, depending on how far the preceding advance width exceeds a whole number of pixels, and it does the same for that pair everywhere.
A style's letter spacing is added after the rounding, and is a whole number of pixels itself.

The builder moves a glyph's stems horizontally to align them with the pixels (above), and the pen step takes that into account.
`FaceMeasure::PenStep()` adds how far the first glyph's right side moved and subtracts how far the second glyph's left side moved, in 64ths of a pixel, before rounding.
So two letters are as far apart as the font places them, to the nearest pixel, as they would be if nothing had moved, and not off by the sum of their two moves.
The last glyph of a stretch has its right side's move included as well; the first glyph is drawn at the pen position, with its left side offset from where the font places it by as much as it moved.

Letters that a face joins are drawn as the face's ligature.
`layout::GlyphRun` walks a stretch of text from its start, and at each position returns the first of the face's ligatures that is made of the two or three glyphs there; the measure counts with it, and the code that draws the text follows it too.
A ligature moves the pen by its own step, and is kerned with the glyphs beside it as any glyph is.

Two glyphs are kerned, and letters are joined into a ligature, when one follows the other in a stretch that the paragraph setter has measured as one unit, which is as much of a word as is in one style, and when one face supplied both.
So nothing is kerned or joined across a space, across a change of style, or between a letter and a glyph that the fallback face supplied.
Nor is anything kerned or joined across a soft hyphen or a zero width space, since the paragraph setter measures the text before one separately from the text after it.

The code that draws a line (`layout::LinePlacer`) draws the line's text as it would draw the same text with nothing before or after it, and the measure counts the line's width the same way.
Where a line ends at a break point that the hyphenator found, the letters before the break are joined with one another and not with those after it.
The last of them is kerned with the hyphen, not with the letter that begins the next line, and the next line's letters are joined starting from its first letter.
So "office" is drawn as an o, one glyph for its two f's and its i, a c, and an e when the word is whole.
Where a line ends between its f's, it is drawn as an o, an f, and a hyphen, and then the glyph for an f and an i, a c, and an e.
So the same letters are the same distance apart on every line, a hyphen is the same distance from an f at the end of every line, and no ligature is left unformed just because a word could have been broken there and was not.

The measure provides the paragraph setter with three numbers for each piece of a word, for counting widths:

- The piece's width, defined so that the widths of the pieces from any break point onward add up to the width of the text from that point onward, laid out by itself.
- What a hyphen after the piece adds: how much wider a line that ends there is than the sum of its pieces' widths.
  That is the hyphen itself, plus what the letters before the break gain by being drawn apart from the letters after it, plus how far the last of them moves for having a hyphen beside it.
- What ending a line after the piece with nothing shown adds, as a line may after a dash or inside an address: how much wider such a line is than the sum of its pieces' widths.
  That is what the letters before the break gain by being drawn apart from the letters after it, plus how far the last of them moves by its own step instead of its step kerned with the next letter.
  Where the line would be narrower than its pieces, as it is where the face kerns the last letter away from the next, the measure returns 0.

With these numbers, a line is exactly as wide as it was counted, whether a word on it is whole, begins on it, or ends on it.
The exception is a line that ends with nothing shown after a letter that the face kerns away from the next: it is drawn narrower than it was counted, by the amount of that kerning, rounded.
The same holds for a line that has only the middle of a word, broken at both ends, provided it has a glyph that is the same glyph as in the whole word.
To find the width of the letters after a break that falls inside a ligature, the measure finds the glyphs after the break afresh until they match the glyphs of the whole word, which, with the ligatures that fonts have, happens at once or one glyph later.
The measure stops after eight glyphs, so that no text can make a call take long.
It then counts the text after the break with the ligature whole, which is wider than it is drawn; only a word made of nothing but f's leads to this.

A piece of a word is as wide as the sum of its glyphs' steps, and a space is rounded as a letter is, so what is drawn from the same glyphs with the same steps lines up with what was measured.
Widths are still counted in quarters of a pixel, as the paragraph setter receives them, and each is a whole number of pixels.
(A stretch of letters too wide for a line, or too long for the paragraph setter to accept as one word, is measured one letter at a time, and so without kerning or ligatures; code that draws it kerned and with ligatures draws it a little narrower than it was counted.)
The hyphen shown at the end of a line is the style's U+2010, or its hyphen-minus.
The measure looks up the hyphen once per style, as it does the bitmask of glyphs that begin a ligature, and keeps both until the caller sets a face.
So the caller passes the measure its faces once they are held, and again after it has released them and held them again.
`core/utf8.h` reads UTF-8 strictly, one character at a time, and the hyphenator shares it.

The tests of the code that reads the image write their images by hand from the layout description (`tests/support/font_image.h`).
They test:

- what that code finds and what it does not;
- an image truncated at every byte, with line records and without;
- and an image with line records and every byte changed in three ways, from which that code must return nothing outside the image.

The tests also open each of those images through a map that returns every range as a copy of exactly its size and frees the copy when the range is released, so that the address sanitizer detects a read outside a face's own range, or after the face was released.
An image opened that way must behave as it does when opened whole, and every face, once held, must return the same glyphs and kern them the same way.
Kerning also has its own tests: a face kerns the pairs it was given and no others, kerns no glyph of another face, and kerns nothing by a class that its table lacks.
The tests check the builder's reading of a font's kerning on tables written for the test one number at a time, with a separate test for each case the builder must handle, and on tables truncated at every byte and with every byte changed.
`e2e.FontKerning` compares `bn-font` with a second reader of two real fonts that kern, Noto Serif Italic and Noto Sans Regular, which shares none of its code: it reads the fonts' tables from the description of their layout.
Every pair of characters in every face must be kerned in the image by the amount the tables specify at the face's size, and `bn-font info --kerning` must report the same.
Ligatures are tested in the same three ways:

- a face forms the first ligature in its list that fits, of its own glyphs only, and none whose glyph it cannot return;
- the builder reads ligatures from tables written for the test, truncated and changed as the kerning tables are;
- and `e2e.FontLigatures` reads the same two fonts' tables a second way, checks an image's lists against them, and checks that `bn-font info --ligatures` reports the same.
  It checks two images: one that draws the ligatures' own characters, and one that does not, in which no character has the ligatures' glyphs.

Small capitals and old-style figures are tested in the same ways.
The builder reads `smcp` from tables written for the test, in both formats, with lookups applied in turn, and truncated and changed.
The tests also check that the builder reads old-style figures under `onum` and no other feature.
`e2e.FontSmallCapitals` reads the same two fonts' `smcp` and `onum` a second way, and checks an image's small capitals and old-style figures against them.
Each must be as wide as the font's glyph for it, kerned with every other glyph of its kind, and, for a small capital, kerned after every capital, as the fonts' tables specify.
Courier Prime's face must have none, and neither must an image whose presets do not request them.
The measure's tests pass it hand-written faces that kern and form ligatures, and check what it reports for a word against figures that the test computes.
They then make 3,000 random words from the letters those faces join and kern, break them at random, and check that every line a word could be broken into, with a hyphen or with nothing shown, has the width that a simple, separate second layout computes for that line's text on its own.
They also lay out, with the paragraph setter at many widths, a paragraph of words that the hyphenator breaks between two f's and of words with a hyphen-minus that the face kerns with the letter after it, and apply the same check to every line of it.
The measure has its own fuzz target (`face_measure`).
The builder's tests, and `e2e.FontTool`, test `bn-font` on a real font, Courier Prime, which the build downloads for them (`third_party/courier-prime`).
The test parses the image itself, and parses the font file as far as its tables of characters and widths and of its underline and strike-out.
It checks that the image has a glyph for exactly the characters the font has, each moving the pen by the font's width for it at that size, and that each face has the lines that the font's tables specify at its size.
It checks that `bn-font info --glyphs` reports for every glyph what the image's bytes hold, and that `bn-font sizes` reports the sizes that the test computes a second time, by writing the runs again and compressing them with Python's zlib.
The tests check the stem alignment on outlines made for them, with a separate test for each thing it does (`tests/unit/tools/font_stems_test.cpp`).
They also compare it with a second alignment, written in the plainest way with 64-bit numbers (`tests/support/font_stems_reference.h`).
The two must move every point alike in 20,000 outlines made at random, some of them nearly as large as the alignment allows, and in every glyph of Noto Sans, Noto Serif Italic, and Courier Prime at six sizes.
They also check it on Noto Sans, whose lowercase stems must come out as the same columns of ink in every letter at every size of the ladder (`presets/ladder.preset`), and on an italic face, Noto Serif Italic, none of whose stems may be aligned.
The tests check a fallback of two files on Noto Sans and Courier Prime, each as the first file.
Every character must be drawn, bitmap for bitmap, as it is drawn in an image of the first of the files that has it.
The face's metrics and glyph 0 must be its first file's, and so must its kerning.
A glyph supplied by a later file must kern with nothing, even though its number in its own file is that of a glyph of the first file that kerns.
No test rasterizes a glyph a second way: whoever looks at a bitmap judges whether it shows its letter.
The code that reads the image has a fuzz target as well (`font`, see [Fuzzing](fuzzing.md)).

## Outlines, for letters larger than text

A capital that stands beside the first lines of a paragraph is three or five times the size of the text, at a size that depends on the line spacing.
On a device, the [font worker](#built-in-font-partition) measures and draws the capital from its font file, also beyond 47 px, the limit for other text ([Drop caps](face-setting.md#drop-caps)).
The worker draws into the capital's two-bit bitmap directly, in tiles of 48 by 48 pixels, so that it needs no grayscale copy of the whole capital, and FreeType's rasterizer needs little memory.

A raster image cannot draw a glyph at a new size, so it can include the outlines of some glyphs for these capitals.
The rest of this section describes those outlines.

- **A face of outlines** is one role and style.
  It holds its font's metrics in the font's own units (units per em, ascent and descent, cap height and x-height), a table that maps code points to glyphs as a face has, and for each glyph its advance width and its outline.
  Its records come after the faces' records in the image.
  Two bytes of the header count them, and are zero in an image that has none.
  Such an image opens as any other does, and firmware that does not read outlines opens an image that has them and reads its faces as it would without.
  `draw/font.h` describes the layout.
- **An outline** (`draw/outline.h`) is a glyph's contours as its font has them.
  It has on-curve points, quadratic control points (two consecutive ones imply an on-curve point halfway between them that is not stored, as in TrueType), and cubic control points.
  Each point is stored as its offset from the previous point, in numbers of one to three bytes: three or four bytes per point, 141 bytes per glyph for Noto Serif's capitals and 95 for Noto Sans's.
- **`draw::OutlineReader`** passes an outline to whatever consumes a path, and measures its bounding box.
  It does not trust the bytes: it rejects an outline that ends early, has a number that is too long or a point of no known kind, has more than 1,024 points, or has a cubic curve stored in a form no valid outline can produce.
  A point is never further than 32,767 units out.
- **`draw::LetterPainter`** (`draw/letter.h`) makes a letter's bitmap: it passes the outline through the flattener and the filler that drawings use ([Drawings](svg.md)), at a size in pixels per em that need not be a whole number.
  The bitmap is in a glyph's format, two bits per pixel, placed relative to the pen and the baseline as a glyph's is, at most 255 pixels in each direction.
  Each pixel receives as much ink as the outline covers of it, to the nearest third.
  The builder aligns the glyphs of text to the pixel grid, but the painter aligns nothing to it: at these sizes, a letter does not need it.
  `CapitalsAt()` returns a face's cap height at a size, and `SizeForCapitals()` returns the size that produces a wanted cap height.
  The face setting fits a letter to its lines with `SizeForCapitals()`.
- **Which outlines.**
  A preset's `outlines` line names the characters, in the same way a `characters` line does, or names `capitals`.
  `capitals` means the capital letters of the Latin, Greek, and Cyrillic alphabets (U+0041 to U+024F and U+0370 to U+052F), the quotation marks and the Spanish opening marks that may stand before one, and the digits: 458 characters.
  Every style of the serif, the sans, and the fallback has them, from its own font file; monospace and interface faces have none.
  The repository's presets request `capitals`.
  The capitals in U+1E00 to U+1FFF (the Latin of Vietnamese and other languages, and polytonic Greek), which a chapter may also mark as drop caps, would occupy as many bytes again.
  `capitals` leaves them out, and a preset that needs them may name them.

What outlines cost:

- **Flash**: the outlines are in the image, 0.45 MB of a `noto` image and 0.3 MB of the others (The presets, above).
  The code is 1.8 KB for the painter and 1.5 KB for the outline reader, as compiled for the device, besides the flattener and the filler it fills with, 15.5 KB, which a firmware that shows drawings already has.
- **Memory**: the bitmap and the filler's working memory, all supplied by the caller.
  Filling `rows` rows at once of a letter `width` pixels wide needs two bytes per pixel and four bytes per row of cells, plus a byte per pixel of gray.
  For a letter 120 pixels wide filled sixteen rows at a time, that is 3.9 KB and 1.9 KB, besides a bitmap of 3.6 KB for a letter 120 pixels high.
  With less memory, the painter fills fewer rows at once, and the letter comes out the same.
  The painter occupies 92 bytes on the device.
- **Work**: a step fills one strip, and reads the outline once.
  A capital of Noto Serif at 141 pixels per em, the size of one beside three lines of text at 30 pixels, is 400 to 1,000 lines and 6,000 to 10,000 pixels examined, in nine strips.
  On an X4, filling a capital beside three lines of text at 30 pixels takes 12.9 ms, and one beside two lines 4 to 6 ms ([The book viewer](book-viewer.md)).

`bn-font build` reports what went into each face of outlines, after the faces:

```
serif    regular     outlines:  451 glyphs (7 lacking, 0 left out), 22160 points, 63889 bytes; 1000 units to the em, ascent 1069, descent 293, cap height 714, x-height 536
...
sans     bold-italic outlines:  451 glyphs (7 lacking, 0 left out), 13991 points, 45427 bytes; 1000 units to the em, ascent 1069, descent 293, cap height 714, x-height 546
faces of outlines 8, outlines 447073 bytes
faces 50, pictures 8629148 bytes, kerning 494212 bytes, image 10647671 bytes
```

`bn-font info` lists an image's faces of outlines after its faces.
With `--outlines`, it reports what each face of outlines has for the characters named: the glyph's number, its advance width in units, the length of its outline, its number of points, and their bounding box.

```
$ bn-font info fonts.bnfn --outlines U+0054 U+201C U+0061
...
serif    regular     outlines:  451 glyphs; 1000 units to the em, ascent 1069, descent 293, cap height 714, x-height 536
  U+0054: glyph 31, advance 613, outline 78 bytes, 28 points, from 20,0 to 593,714
  U+201C: glyph 446, advance 450, outline 96 bytes, 34 points, from 56,432 to 420,715
  U+0061: no outline
```

`bn-font letter` fills a letter as the firmware does, and writes the bitmap as a PGM file to look at.
`--rows` sets how many rows it fills at once.
`--against` compares the bitmap with FreeType's own rendering of the character from a font file at that size, which checks the whole path from a font's outline to a filled letter:

```
$ bn-font letter fonts.bnfn serif italic U+0051 141 Q.pgm --rows 4 --against NotoSerif-Italic.ttf
U+0051 at 141 px: advance 418, picture 94 by 135, left 7, top 103, ink 11570; cap height 6443 64ths of a pixel
filled 10 rows at a time: 716 lines, 1397 cell updates, 8422 pixels examined
compared with FreeType's rendering: 12574 pixels the same, 116 one ink level apart, 0 more than one
```

(With `--rows 4`, the command had memory for four rows of a letter 255 pixels wide, which is enough for ten rows of this one.)

**Checked.**
The unit tests of the outline reader and the painter write outlines one point at a time and check each behavior above: every way a contour may begin and end, each rejection, bounding boxes that lie on whole pixels and on fractions of one, a ring's ink against its area, and a letter that comes out the same whether filled one row at a time or sixteen.
The image's tests add faces of outlines to images written for them, and corrupt each number of a record.
`e2e.FontOutlines` (`tests/e2e/font_outlines.py`) tests the whole path with real fonts.
It parses the image itself and reads every outline from the description of the outline format, and parses the font files as far as their own outlines (`glyf`).
It checks that each glyph's points in the image are the font's, point for point, with the points of a composite glyph (one a font builds from other glyphs) computed in the test: 1,049 outlines of Noto Serif Italic, Noto Sans, and Courier Prime Bold, 480 of them composite.
It checks which characters have outlines against Python's own Unicode tables.
And it checks that `bn-font letter --against`, for capitals of each face, finds no pixel more than one ink level from FreeType's.
There are two fuzz targets ([Fuzzing](fuzzing.md)): `outline`, for the outline reader and the painter on any bytes, and `font`, which also opens images with faces of outlines.

## Fonts on a device

Flashing the firmware installs its partition table and leaves the fonts image unchanged.
The table in `app/firmware/partitions.csv` reserves nearly 2 MB for one application and 14 MB for fonts.
The firmware updates over USB, so it uses the remaining space for fonts instead of a second application slot.

For a first installation, follow the [firmware and fonts instructions](building.md#install-the-reader-on-an-x4-or-x3).
To replace just the fonts on an X4 that already runs Biblionaut, use its [configured name](building.md#which-device) or substitute `-p PORT` for `--device x4`.
For [other boards](building.md#other-boards), include the matching `--board` option.

```sh
cmake --preset host-release
cmake --build --preset host-release --target fonts
tools/idf --device x4 -DBN_BOOK_VIEWER=ON -DBN_FONTS_IMAGE="$PWD/build/host-release/builtin/fonts.bin" fonts-flash
```

For a book viewer, flash `builtin/fonts.bin` on a device that has no [built-in partition](#built-in-font-partition) yet, and `builtin/fonts-update.bin` after that, to keep the glyphs that the device has stored.
Before it flashes either one, the build checks that the image has the length of one of these two and the signature of a raster image, and that its directory, font files, measurements, and plans have the checksums that the firmware expects (`app/firmware/check_fonts.py`).
The hardware layer provides the partition to the rest of the firmware as a `core::ByteMap` (`hw::SystemFonts()`): it reads a range of the partition by mapping it, and the mapping occupies every 64 KB page that the range touches.
On the X4 and X3 with the ROM flash driver, board startup installs a fixed pool for every ROM flash mapping.
The pool reserves 1,368 bytes of RAM even when no font is mapped.
This leaves less space for the heap but keeps short-lived page lists and longer-lived mapping records from fragmenting it.
Each mapping needs a 20-byte record and a temporary list of four bytes per page.
The pool has 33 slots of 24 bytes for the 32 live mappings and a temporary request, plus one 512-byte slot for a list of up to 128 pages.
A request that does not fit fails without using the general heap.
The release callback accepts only the start of a slot that is in use.
It ignores null pointers, pointers inside a slot, and releases of unused slots.
It passes pointers outside the pool to ESP-IDF to free records allocated before board startup.
The heap probe reports the peak number of simultaneous requests as `map_pool_peak`, the largest request as `map_pool_bytes`, and the number refused as `map_pool_refused`.
When upgrading IDF, check the C3 ROM callbacks in `spi_flash_rom_impl_init` and the request sizes again.

The firmware that lays out text with the image is the book viewer's, whose document reports what its pages cost on an X4 ([The book viewer](book-viewer.md#how-it-works-a-turn-at-a-time)).
The firmware counts its mappings in `font_maps`, `font_maps_refused`, and `font_mapped_kb`, with its peak, and reports them with the other metrics.

### The partition check

A firmware built with `-DBN_PARTITION_CHECK=ON` checks the partition itself on a device: that it exists, how much of it can be mapped, and what reading it costs.

```
tools/idf --device x4 -DBN_PARTITION_CHECK=ON build flash
./build/host-release/tools/trace/bn-trace --seconds 20 | tee partition.log
tools/idf --device x4 -DBN_PARTITION_CHECK=OFF build flash      # back to the normal firmware
tools/idf --device x4 -DBN_FONTS_IMAGE=... fonts-flash          # and the fonts image again
```

Flashing this firmware fills `fonts` with 14 MB of a pattern, replacing any image, in which every four bytes hold a number computed from their position (`app/firmware/partition_pattern.py`).
At startup, before the application runs, the check logs (`app/firmware/main/partition_check.h`):

- how large the flash chip is, and what partitions there are;
- how much of `fonts` can be mapped at once, and how long mapping a window takes;
- how fast the whole partition reads, and whether every word of it is correct;
- and what a read of 64 bytes costs when the cache holds it and when it does not.

On an X4:

```
partition check: flash: the chip reports 16384 KB (ESP_OK); the build assumes 16384 KB (ESP_OK).
partition check: partition nvs: type 1, subtype 0x02, at 0x009000, 20 KB.
partition check: partition phy_init: type 1, subtype 0x01, at 0x00e000, 4 KB.
partition check: partition factory: type 0, subtype 0x00, at 0x010000, 4032 KB.
partition check: partition fonts: type 1, subtype 0x40, at 0x400000, 12288 KB.
partition check: pages of address space free for data: 123 (7872 KB).
partition check: mapping the whole partition at once, 12288 KB: ESP_ERR_NO_MEM.
partition check: the most that maps at once: 123 pages (7872 KB).
partition check: a window of 64 KB: mapped in 16 us and unmapped in 4 us, on average over 100 (0 failed).
partition check: a window of 1024 KB: mapped in 79 us and unmapped in 7 us, on average over 100 (0 failed).
partition check: read all 12288 KB in 824 ms (14902 KB/s), through windows of 1024 KB.
partition check: every word holds its expected value (3145728 words).
partition check: scattered over 4096 KB: 20000 reads of 64 bytes in 87541 us (4377 ns per read).
partition check: within 8 KB: 20000 reads of 64 bytes in 17349 us (867 ns per read).
partition check: passed.
```

The processor has 8 MB of address space for flash, in 128 pages of 64 KB, shared by the app's code and constant data and whatever else is mapped.
With an app of 280 KB, 123 pages were free, so the firmware maps a partition larger than that one part at a time.
Mapping a 1 MB window takes five times as long as mapping a 64 KB window, and still takes under a tenth of a millisecond.
The chip's ROM does the mapping, because the firmware uses the ROM's flash driver ([Device build](building.md#device-build)).
ESP-IDF's own driver, measured in the same way on an X4, leaves 124 pages free, maps a window of either size in 26 µs, and reads the partition as fast (822 ms for the 12 MB).
