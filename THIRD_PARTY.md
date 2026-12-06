# Third-party components

Everything Biblionaut builds against or ships that it did not write.
Add an entry, with the licence checked against the component's own licence file, before a new dependency lands.

## What it builds against, or ships

### ESP-IDF

[ESP-IDF](https://github.com/espressif/esp-idf) 6.1.

- **Used for**: Device SDK: RTOS, drivers, boot, flashing tools.
- **Licence**: Apache-2.0.
- **How it is obtained**: Installed separately; not in this repository.
- **Shipped in firmware**: Yes (linked).

### FatFs

[FatFs](http://elm-chan.org/fsw/ff/) R0.16, as ESP-IDF carries it.

- **Used for**: The file system on the SD card.
- **Licence**: FatFs licence: a one-clause BSD-style licence by ChaN (source must keep the copyright notice; no condition on binaries).
- **How it is obtained**: With ESP-IDF, in its `fatfs` component; not in this repository.
- **Shipped in firmware**: Yes (linked).

### Expat

[Expat](https://libexpat.github.io) 2.11.0.

- **Used for**: The XML parser: reads the files an EPUB describes itself with, and its chapters (`epub/xml.h`).
- **Licence**: MIT.
  Copyright (c) 1998-2000 Thai Open Source Software Center Ltd and Clark Cooper; Copyright (c) 2001-2025 Expat maintainers.
- **How it is obtained**: Downloaded by CMake when a build is configured, from expat's releases on GitHub, and checked against the SHA-256 in `third_party/expat/CMakeLists.txt`.
  Compiled as it comes, with our settings (`third_party/expat/expat_config.h`), and without the compiler's assumptions about aliasing, as expat asks.
  Not in this repository.
- **Shipped in firmware**: Yes (linked), once something in the firmware reads XML.
  Its licence asks that the notice go with every copy, so it has to go with a firmware that is given out.

### TeX's hyphenation patterns for American English

[TeX's hyphenation patterns for American English](https://github.com/hyphenation/tex-hyphen) (`hyph-en-us`, from the hyph-utf8 package at commit `29e003ea`, tagged CTAN-2024.12.31): Gerard D.C. Kuiken's patterns, which hold Donald E. Knuth's from `hyphen.tex`.

- **Used for**: Where an English word may be broken: `bn-hyphen` makes them into the table that `layout/hyphenator.h` reads, as part of the build, and the table, which says it is of `en-US`, is compiled in among the built-in tables (`hyphenation/built_in.h`).
- **Licence**: The file's own notice, read from the header of `hyph-en-us.tex` at that commit: "Copyright (C) 1990, 2004, 2005 Gerard D.C. Kuiken.
  Copying and distribution of this file, with or without modification, are permitted in any medium without royalty provided the copyright notice and this notice are preserved."
  Knuth's patterns, which are the file's first 4,447 of 4,938, unchanged, come under the notice of `hyphen.tex`, which lets them be changed so long as the result is not called `hyphen.tex`, and has no copyright line.
- **How it is obtained**: Downloaded by CMake when a build is configured: the plain-text form of the patterns and of the words written out with their breaks (`hyph-en-us.pat.txt`, `hyph-en-us.hyp.txt`), each checked against the SHA-256 in `third_party/hyph-en-us/CMakeLists.txt`.
  Not in this repository.
- **Shipped in firmware**: Yes (as the table), in a firmware that uses it: so far one built with the layout check.
  The copyright line and notice are compiled in with the table.

### The Unicode Character Database

[The Unicode Character Database](https://www.unicode.org/ucd/), version 17.0.0: each character's canonical combining class, which characters decompose into which, and which are excluded from composition.

- **Used for**: Composing a letter and the marks after it as a book's text is imported (`epub/mark_composer.h`).
  As part of the build, `third_party/unicode/composition.cmake` picks out of `UnicodeData.txt` each character's class and each pair of characters that composes, leaving out those `CompositionExclusions.txt` names, and `third_party/unicode/composition.cpp` packs them into the tables it compiles in.
  The tests hold the composer to Unicode's own test of normalization, `NormalizationTest.txt`.
- **Licence**: The Unicode License v3, read from <https://www.unicode.org/license.txt>: Copyright © 1991-2026 Unicode, Inc.
  It lets the data files be used, copied, changed and given out, so long as the copyright and permission notice go with every copy or are in the documentation that goes with it.
- **How it is obtained**: Downloaded by CMake when a build is configured, from `https://www.unicode.org/Public/17.0.0/ucd/`: `UnicodeData.txt` and `CompositionExclusions.txt`, and for a build with tests `NormalizationTest.txt`, each checked against the SHA-256 in `third_party/unicode/CMakeLists.txt`.
  Not in this repository.
- **Shipped in firmware**: Yes (as the tables), in a firmware that imports books: so far one built with the book viewer or the import check.
  Its licence asks that the notice go with every copy, or in the documentation that goes with it, so it has to go with a firmware that is given out.

### GoogleTest

[GoogleTest](https://github.com/google/googletest) 1.18.0.

- **Used for**: Host unit tests.
- **Licence**: BSD-3-Clause.
- **How it is obtained**: Downloaded by CMake when the tests are configured.
- **Shipped in firmware**: No.

### FreeType

[FreeType](https://freetype.org) 2.15.0.

- **Used for**: Draws the glyphs of font files for `bn-font` (`tools/font`), the program that makes the fonts image, on the computer that builds.
- **Licence**: The FreeType License (`docs/FTL.TXT`), the one chosen of the two its `LICENSE.TXT` offers: BSD-like, with a clause that a product's documentation credits the FreeType Project.
  Copyright 1996-2002, 2006 by David Turner, Robert Wilhelm, and Werner Lemberg.
- **How it is obtained**: Downloaded by CMake when a host build is configured, from FreeType's own releases, and checked against the SHA-256 in `third_party/freetype/CMakeLists.txt`.
  Built by its own CMake files, as a static library with none of the libraries it can use besides.
  Not in this repository.
- **Shipped in firmware**: No.
  A fonts image holds the glyphs FreeType drew and none of its code.
  Should `bn-font` itself ever be given out as a program, its documentation has to say it uses FreeType.

### Courier Prime

[Courier Prime](https://quoteunquoteapps.com/courierprime) 3.018, at commit `7fd585a2` of [quoteunquoteapps/CourierPrime](https://github.com/quoteunquoteapps/CourierPrime): the regular and the bold.

- **Used for**: The monospace face of the presets (`tools/font/presets/mono-courier-prime.preset`), unless a preset's own family's is asked for; and in the host tests, the real font the font builder is tried on (`tests/unit/tools/font_tool_test.cpp`, `tests/e2e/font_tool.py`, `tests/e2e/text_viewer.py`).
- **Licence**: SIL Open Font License 1.1, read from `OFL.txt` at that commit and from the font files themselves.
  Copyright 2015 The Courier Prime Project Authors.
  No reserved font name.
- **How it is obtained**: For the tests, downloaded by CMake when they are configured, each file checked against the SHA-256 in `third_party/courier-prime/CMakeLists.txt`.
  For a fonts image: downloaded by CMake when the `fonts` target is built with that preset, from the typeface's repository on GitHub, each file checked against the SHA-256 in `third_party/fonts/CMakeLists.txt`.
  Not in this repository.
- **Shipped in firmware**: In a fonts image made with that preset, as the pictures of its glyphs and their measures, and so in a firmware given out with that image: see Fonts in a firmware, below.

### Noto

[Noto Serif, Noto Sans](https://notofonts.github.io) 2.015 and Noto Sans Mono 2.014, at commit `d14cc173` of [notofonts/notofonts.github.io](https://github.com/notofonts/notofonts.github.io): the unhinted TrueType files, four styles of the serif and the sans and two of the monospace; and from the same commit the regular of Noto Sans Math 3.000, Noto Sans Symbols 2.003 and Noto Sans Symbols 2 2.008.

- **Used for**: The preset a fonts image is made of unless another is asked for (`tools/font/presets/noto.preset`, `mono-noto.preset`); Noto Sans is the fallback face of the other presets, and Noto Sans Math, Noto Sans Symbols and Noto Sans Symbols 2 are the fallback for symbols of every preset (`symbols.preset`); and in the host tests, Noto Serif Italic and Noto Sans Regular are the real fonts the font builder's reading of kerning, of ligatures and of small capitals is tried on (`tests/e2e/font_kerning.py`, `font_ligatures.py`, `font_small_capitals.py`), and Noto Sans Regular, with Courier Prime, a fallback drawn from two files (`tests/unit/tools/font_tool_test.cpp`).
- **Licence**: SIL Open Font License 1.1, read from `fonts/LICENSE` at that commit and from the font files themselves.
  Copyright 2022 The Noto Project Authors; Noto Sans Math's file says Copyright 2022 Google LLC.
  No reserved font name.
- **How it is obtained**: Downloaded by CMake when the `fonts` target is built with any of the build's presets, and the two files the tests use when a build with tests is built, from the typeface's repository on GitHub, each file checked against the SHA-256 in `third_party/fonts/CMakeLists.txt`.
  Not in this repository.
- **Shipped in firmware**: In a fonts image made with that preset, or with another of the build's, whose fallback it is, as the pictures of its glyphs and their measures, and so in a firmware given out with that image: see Fonts in a firmware, below.

### IBM Plex

[IBM Plex](https://github.com/IBM/plex) Serif and Sans 3.006 and Mono 2.005, at commit `ba3013d7` of that repository: four styles of the serif and the sans and two of the monospace.

- **Used for**: The `plex` preset (`tools/font/presets/plex.preset`, `mono-plex.preset`).
- **Licence**: SIL Open Font License 1.1, read from `LICENSE.txt` at that commit and from the font files themselves.
  Copyright © 2017 IBM Corp. with Reserved Font Name "Plex".
- **How it is obtained**: Downloaded by CMake when the `fonts` target is built with that preset, from the typeface's repository on GitHub, each file checked against the SHA-256 in `third_party/fonts/CMakeLists.txt`.
  Not in this repository.
- **Shipped in firmware**: In a fonts image made with that preset, as the pictures of its glyphs and their measures, and so in a firmware given out with that image: see Fonts in a firmware, below.

### Source Serif, Sans and Code Pro

[Source Serif 4](https://github.com/adobe-fonts/source-serif) 4.005 (commit `80d3f889`), [Source Sans 3](https://github.com/adobe-fonts/source-sans) 3.052 (commit `87b37a2d`) and [Source Code Pro](https://github.com/adobe-fonts/source-code-pro) 2.042 (commit `803b7e23`), each from its repository's `release` branch: four styles of the serif and the sans and two of the monospace.

- **Used for**: The `source` preset (`tools/font/presets/source.preset`, `mono-source.preset`).
- **Licence**: SIL Open Font License 1.1, read from each repository's `LICENSE.md` at that commit and from the font files themselves.
  Copyright Adobe (http://www.adobe.com/): 2014 - 2023 for the serif, 2010-2024 for the sans and 2023 for the monospace, each with Reserved Font Name 'Source'.
  Source is a trademark of Adobe.
- **How it is obtained**: Downloaded by CMake when the `fonts` target is built with that preset, from the typeface's repository on GitHub, each file checked against the SHA-256 in `third_party/fonts/CMakeLists.txt`.
  Not in this repository.
- **Shipped in firmware**: In a fonts image made with that preset, as the pictures of its glyphs and their measures, and so in a firmware given out with that image: see Fonts in a firmware, below.

### SDL

[SDL](https://libsdl.org) 3.4.22.

- **Used for**: The desktop application's window (`hw/desktop/panel_window_sdl.cpp`), in a build configured with `BN_DESKTOP_WINDOW`.
- **Licence**: zlib licence.
  Copyright (C) 1997-2026 Sam Lantinga.
- **How it is obtained**: Downloaded by CMake when such a build is configured, from SDL's releases on GitHub, and checked against the SHA-256 in `third_party/sdl/CMakeLists.txt`.
  Built by its own CMake files, as a static library with only what a window needs.
  Not in this repository.
- **Shipped in firmware**: No.

### zlib

[zlib](https://zlib.net/).

- **Used for**: On the computer that builds only.
  `bn-font sizes` (`tools/font`) compresses a fonts image's pictures with it, to say what they would take compressed.
  In the host tests, what our own inflater produces is compared with what zlib does, in the unit tests and in the inflater's fuzz target, and the tests' ZIP files are made with it; so are the PNG reader's test pictures, and its fuzz target reads each picture a second way with it.
- **Licence**: zlib licence, read from `LICENSE` in the 1.4 release: Copyright (C) 1995-2026 Jean-loup Gailly and Mark Adler.
  It asks that its origin not be misrepresented, that changed copies be marked as such, and that the notice stay with the source; nothing of a program built with it.
- **How it is obtained**: The computer's own copy, whatever its version: macOS has one (1.2.12 when this was written), and on Linux it is the `zlib1g-dev` package (1.3 on Ubuntu 24.04).
  Windows has none, and there 1.4 is downloaded by CMake when a build with the tests or `bn-font` is configured, from zlib's releases on GitHub, checked against the SHA-256 in `third_party/zlib/CMakeLists.txt`, and compiled as it comes.
  Not in this repository.
- **Shipped in firmware**: No.

### libFuzzer

[libFuzzer](https://llvm.org/docs/LibFuzzer.html), part of LLVM.

- **Used for**: The fuzzing engine: `tools/fuzz.py` links the fuzz targets (`tests/fuzz`) with it, on a developer's computer, to look for inputs that make a reader of books go wrong.
  No other build has it.
- **Licence**: Apache-2.0 with LLVM Exceptions.
- **How it is obtained**: The computer's own LLVM, of the major version in `tools/llvm-version`, which the format and tidy checks need too.
  Not in this repository.
- **Shipped in firmware**: No.

### OpenX4 E-Paper Community SDK, for the X4

[OpenX4 E-Paper Community SDK](https://github.com/open-x4-epaper/community-sdk).

- **Used for**: What it worked out about the X4: for the panel, the set-up sequence, the values sent in it, which refresh commands it takes, and the waveform and drive voltages of the gray pass (its own gray table, not the ones it says were taken from the maker's firmware); for the buttons, which pins they are on and the voltage each one gives; for the battery, which pin its voltage is on and that two resistors halve it there.
- **Licence**: MIT.
- **How it is obtained**: Nothing is downloaded or copied.
  The values are written into `hw/x4/display.cpp`, `hw/xteink/input.cpp` and `hw/x4/power.cpp`, which are otherwise our own code.
- **Shipped in firmware**: Yes (as those values).

### OpenX4 E-Paper Community SDK, for the X3

[OpenX4 E-Paper Community SDK](https://github.com/open-x4-epaper/community-sdk), as CrossPoint carries it (its `open-x4-sdk`, `libs/display/EInkDisplay/src/EInkDisplay.cpp`).

- **Used for**: What it worked out about the X3's panel: the set-up sequence and the values sent in it, and the waveform tables of the full, half and fast refreshes and of the gray pass.
  The SDK says where each came from: the full and half refreshes' from Xteink's own firmware for the X3 (V5.6.21), the fast refresh's from [papyrix-reader](https://github.com/bigbag/papyrix-reader), and the gray pass's written by its community.
  The tables taken from the maker's firmware are used by the owner's decision, as CrossPoint uses them, with where they came from said here and in `hw/x3/waveforms.h`.
- **Licence**: MIT.
  Copyright (c) 2025 Open X4 E-Paper Contributors. papyrix-reader, where the fast refresh's tables came from: MIT, Copyright (c) 2025 Dave Allie.
- **How it is obtained**: Nothing is downloaded or copied.
  The tables are written into `hw/x3/waveforms.h`, taken out of the SDK's source by a script, not retyped; the set-up into `hw/x3/display.cpp`, which is otherwise our own code.
- **Shipped in firmware**: Yes (as those values).

### FreeInk SDK

[FreeInk SDK](https://github.com/Free-Ink/freeink-sdk).

- **Used for**: Two things about driving the X3's panel: that the gray pass's tables can be given to other pixels than the SDK gives them to, as FreeInk's own gray pass does, so that the planes are marked as `core/display.h` has them; and that switching the drive voltages on when they are already on gives no spell of BUSY.
- **Licence**: MIT.
  Copyright (c) 2026 FreeInk.
- **How it is obtained**: Nothing is downloaded or copied.
  The method is written into `hw/x3/display.cpp`, which is our own code.
- **Shipped in firmware**: Yes (as that method).

### CrossPoint, for telling an X3 from an X4

[CrossPoint](https://github.com/crosspoint-reader/crosspoint-reader).

- **Used for**: How an X3 is told from an X4: that the X3 has a fuel gauge, a clock and a motion sensor on I2C (GPIO 20 and 0), at which addresses, which register of each is read and what it has to hold to count, and that two looks must each find two of them.
- **Licence**: MIT.
  Copyright (c) 2025 Dave Allie.
- **How it is obtained**: Nothing is downloaded or copied.
  The method is written into `hw/xteink/board.cpp`, which is our own code.
- **Shipped in firmware**: Yes (as that method).

### CrossPoint, for the X4's power

[CrossPoint](https://github.com/crosspoint-reader/crosspoint-reader), reader firmware for the same devices.

- **Used for**: What its source says of the X4's power: which pin reads high while USB power is there, which pin keeps the battery connected while it is high, and that the device is switched off by pulling that pin low, holding it there and going into deep sleep with the Power button set to wake it.
- **Licence**: MIT.
  Copyright (c) 2025 Dave Allie.
- **How it is obtained**: Nothing is downloaded or copied.
  The two pins and that order of doing things are in `hw/x4/power.cpp`, which is otherwise our own code.
- **Shipped in firmware**: Yes (as those values and that method).

### LilyGo's T5 S3 Pro repository, for the T5's wiring

[LilyGo's T5 S3 Pro repository](https://github.com/Xinyuan-LilyGO/T5S3-4.7-e-paper-PRO): its pin map (`docs/pinmap.md`) and the schematic of board H752-01.

- **Used for**: Which pins and I2C addresses the T5's parts are on: the card's SPI bus, BOOT, the I2C bus and the addresses on it, the PCA9535's lines (the panel's OE and MODE, the user key, the TPS65185's PWRUP, VCOM_CTRL, WAKEUP, PWR_GOOD and INT, the radio's rail), the panel's bus, and the front light's enable on GPIO 11, dimmed by a PWM at or below about 1 kHz.
- **Licence**: The repository states no licence.
  What is taken is how the board is wired.
- **How it is obtained**: Nothing is downloaded or copied.
  The pins and addresses are written into `hw/t5`, which is our own code.
- **Shipped in firmware**: Yes (as those values).

### epdiy, for driving the T5's panel

[epdiy](https://github.com/vroland/epdiy), as LilyGo's repository above carries it for the T5 (`lib/epdiy`: the board `src/board/epd_board_v7.c`, the S3's output `src/output_lcd/lcd_driver.c`, and `src/waveforms/epdiy_ED047TC1.h`).

- **Used for**: How the T5's panel is driven: the order the expander's lines are raised in to bring the TPS65185 up, and that its power-good register is waited on for every rail (0xFA); VCOM 1600 mV, as the board's code gives it; the codes a pixel is driven with in a frame (01 toward black, 10 toward white, 00 nothing), four pixels a byte, the first in the lowest bits as it reads there, which on the T5 turns a line a pixel wide into dots; the order of a frame's lines (the gate driver started by STV low at a rising CKV, each row shifted while the one before is driven and latched by LE before its own clock, one latch more after the last, STH low while a row is shifted); and that its two-level mode for the ED047TC1 is five frames of 100 us a row, which the first light's frame counts start from.
- **Licence**: LGPL-3.0.
- **How it is obtained**: Nothing is downloaded or copied.
  The method and those values are written into `hw/t5/panel_power.cpp`, `hw/t5/panel_bus.cpp`, `hw/t5/first_light.cpp`, `hw/include/hw/drive_codes.h` and `hw/panel/frame_clock.cpp`, which are our own code.
- **Shipped in firmware**: Yes (as that method and those values), in a firmware built for the T5's first light.

### M5GFX, for driving the T5's panel

[M5GFX](https://github.com/m5stack/M5GFX).

- **Used for**: How its `Bus_EPD` drives the ED047TC1 on an ESP32-S3: the LCD unit's i80 bus with the source driver's start line (STH) as the bus's select, a row's order of LE and CKV around the bus's transfer, a frame begun by STV low over one rising edge of CKV and three more before the first row, the data pins made outputs before the bus is made (from ESP-IDF 5.4), and a byte's first pixel in its top two bits, which first light found right on the T5.
- **Licence**: MIT.
  Copyright (c) 2021 M5Stack.
- **How it is obtained**: Nothing is downloaded or copied.
  The method is written into `hw/t5/panel_bus.cpp`, `hw/panel/frame_clock.cpp`, `hw/include/hw/drive_codes.h` and `hw/t5/first_light.cpp`, which are our own code.
- **Shipped in firmware**: Yes (as that method), in a firmware built for the T5's first light.

### T5S3-Reader, for driving the T5's panel

[T5S3-Reader](https://github.com/ShallowGreen123/T5S3-Reader), CrossPoint for the T5.

- **Used for**: How it drives this board's panel with M5GFX: the bus's data-or-command line put on GPIO 46, the radio socket's select; eight bytes that drive nothing after each row; the source driver's clock at 16 MHz; and ENABLE `0x3F` written after PWRUP.
- **Licence**: MIT.
  Copyright (c) 2025 Dave Allie.
- **How it is obtained**: Nothing is downloaded or copied.
  The values are written into `hw/t5/panel_bus.h`, `hw/t5/panel_bus.cpp`, `hw/t5/panel_power.cpp` and `hw/t5/first_light.cpp`, which are our own code.
- **Shipped in firmware**: Yes (as those values), in a firmware built for the T5's first light.

## Methods, standards and values taken from elsewhere

### Granlund and Montgomery's division by multiplication

Granlund and Montgomery's division by multiplication (Torbjörn Granlund and Peter L. Montgomery, *Division by Invariant Integers using Multiplication*, PLDI 1994, figure 4.1).

- **Used for**: How `draw/divide.h` divides every pixel of a row by the same number: a multiplier and two shifts worked out once, giving the quotient division gives.
- **Licence**: A published method.
  No code was taken.
- **How it is obtained**: Nothing is downloaded or copied.
  `Divider` is our own code.
- **Shipped in firmware**: Yes (as that method).

### The JPEG standard

The JPEG standard (ITU-T Recommendation T.81, *Digital compression and coding of continuous-tone still images*, 1992).

- **Used for**: How `draw/jpeg.h` reads a JPEG picture: its markers, Huffman codes, scans and inverse transform.
  For the tests, the tables of its Annex K (tables K.1 and K.2 of quantization, K.3 to K.6 of Huffman codes) and the way its section K.2 makes a table of codes for a picture, with which `tests/support/jpeg_builder.h` and the encoder in `tests/e2e/jpeg_tool.py` write the tests' pictures.
- **Licence**: A published standard.
  No code was taken.
- **How it is obtained**: Nothing is downloaded or copied.
  The reader and the tests' encoders are our own code, and the Annex K tables are written into them from the standard.
- **Shipped in firmware**: Yes (as that method).

### The HTML Standard

The HTML Standard (WHATWG, *HTML: Living Standard*), its section on rendering.

- **Used for**: What `epub/style_stack.h` gives an element by being the element it is, when a book says nothing: which elements are blocks and which are not shown, the sizes and the margins of headings, the 40 pixels a `blockquote` stands in and a list is padded, which elements are bold, italic, underlined, struck through, raised, lowered or monospace, and the line a pixel wide all round an `hr` (`border-style: inset; border-width: 1px`).
  The tests' second working-out has the same values (`tests/e2e/styles_tool.py`).
- **Licence**: A published standard.
  Copyright © WHATWG (Apple, Google, Mozilla, Microsoft), under the Creative Commons Attribution 4.0 International License, and under the BSD 3-Clause License for what is taken into source code, as its section on intellectual property rights says.
  Its style sheet was not copied.
- **How it is obtained**: Nothing is downloaded or copied.
  The values are written into a table of our own in `epub/src/style_stack.cpp`, and into the test.
- **Shipped in firmware**: Yes (as those values).

### CSS Backgrounds and Borders Module Level 3

[CSS Backgrounds and Borders Module Level 3](https://www.w3.org/TR/css-backgrounds-3/) (W3C, the Candidate Recommendation Draft of 11 March 2024), its properties for borders.

- **Used for**: How wide a border is by name (`epub/css.h`): `thin`, `medium` and `thick` as 1, 3 and 5 pixels; and that a border left out of `border` is no line, of a medium width.
  The tests' second reading has the same (`tests/e2e/css_tool.py`).
- **Licence**: A published standard.
  Copyright © 2024 World Wide Web Consortium; "W3C® liability, trademark and permissive document license rules apply", the licence being the W3C Software and Document License at https://www.w3.org/copyright/software-license/, as the page says.
- **How it is obtained**: Nothing is downloaded or copied.
  The values are written into `epub/src/css.cpp`, which is otherwise our own code, and into the test.
- **Shipped in firmware**: Yes (as those values).

### CSS Counter Styles Level 3

[CSS Counter Styles Level 3](https://www.w3.org/TR/css-counter-styles-3/) (W3C, the Candidate Recommendation Snapshot of 27 July 2021), its predefined counter styles.

- **Used for**: The text of the marker before an item of a list (`layout/list_marker.h`): the symbols of `disc`, `circle` and `square`; figures, and figures of two at the least; letters as the alphabetic system writes a number; roman numerals as the additive system does, from 1 to 3999; figures where a style has no way to write a number; and the full stop after a number.
  The tests' own working-outs have the same (`tests/e2e/pages_tool.py`, `tests/fuzz/list_marker_fuzz.cpp`).
- **Licence**: A published standard.
  Copyright © 2021 W3C® (MIT, ERCIM, Keio, Beihang); "W3C liability, trademark and permissive document license rules apply", the licence being W3C's at https://www.w3.org/Consortium/Legal/2015/copyright-software-and-document, as the page says.
- **How it is obtained**: Nothing is downloaded or copied.
  The values are written into `layout/src/list_marker.cpp`, which is otherwise our own code, and into the tests.
- **Shipped in firmware**: Yes (as those values).

### The Adobe Glyph List

[The Adobe Glyph List](https://github.com/adobe-type-tools/agl-aglfn) (Adobe, `glyphlist.txt`, table version 2.0 of 20 September 2002), its names `Asmall` to `Zsmall`.

- **Used for**: The characters a fonts image draws a face's small capitals of a to z as, U+F761 to U+F77A, where the list puts small capitals A to Z (`tools/font/small_capitals.h`).
  The tests' own reading has the same (`tests/e2e/font_small_capitals.py`).
- **Licence**: BSD-3-Clause, as the file's header has it.
  Copyright 2002-2019 Adobe.
- **How it is obtained**: Nothing is downloaded or copied.
  The first of the code points is written into `tools/font/small_capitals.h`, which is otherwise our own code, and into the test.
- **Shipped in firmware**: Yes (as those code points, in a fonts image made with small capitals).

### Blink

[Blink](https://chromium.googlesource.com/chromium/src/+/main/third_party/blink/), Chromium's rendering engine: `InlineLayoutStateStack::ApplyBaselineShift()` in its `third_party/blink/renderer/core/layout/inline/inline_box_state.cc`.

- **Used for**: How far `layout/face_setting.h` has text that is raised or lowered stand from the baseline: a third of the size and a pixel above it, and a fifth and a pixel below, as Blink moves `vertical-align: super` and `sub`.
- **Licence**: BSD-3-Clause, as Chromium's `LICENSE` has it, which the file's header names.
  Copyright 2015 The Chromium Authors.
- **How it is obtained**: Nothing is downloaded or copied.
  The values are written into `layout/src/face_setting.cpp`, which is otherwise our own code.
- **Shipped in firmware**: Yes (as those values).

### The HTML 4.01 Specification's character entities

The HTML 4.01 Specification (W3C Recommendation, 24 December 1999), its section 24, *Character entity references in HTML 4*.

- **Used for**: The names a document may write a character by, and the character each stands for: the 252 of its three sets (Latin-1, symbols, and markup and internationalization), in `epub/src/html_entities.cpp`, with `apos`, which XHTML 1.0 adds.
  The tests' second working-out has them from Python's own list, `html.entities` (`tests/e2e/import_tool.py`).
- **Licence**: A published standard.
  Copyright © 1997-1999 W3C (MIT, INRIA, Keio).
  Its entity sets carry the notice of ISO 8879, from which their names come, which gives leave to copy them for use with conforming SGML systems and applications.
  Only the names and the numbers of the characters are taken, which are facts; none of its text is.
- **How it is obtained**: Nothing is downloaded or copied.
  The names and numbers are written into a table of our own, made once from Python's list of the same names.
- **Shipped in firmware**: Yes (as those names and numbers).

### ISO 639-2

ISO 639-2 (*Codes for the representation of names of languages, Part 2: Alpha-3 code*), as its registration authority, the Library of Congress, lists its codes with each one's ISO 639-1 code beside it (`https://www.loc.gov/standards/iso639-2/ISO-639-2_utf-8.txt`).

- **Used for**: Which three-letter code of a language is read as which two-letter one, as some books name their language (`layout/src/chapter_hyphenators.cpp`): every code of the list that has a two-letter one, the bibliographic and the terminological forms both, 203 codes.
- **Licence**: A published standard, whose list the Library of Congress publishes for anyone to read.
  Only the codes are taken, which are facts; none of its text is.
- **How it is obtained**: Nothing is downloaded or copied by the build.
  The codes are written into a table of our own, made once from the list.
- **Shipped in firmware**: Yes (as those codes).

### The Unicode Character Database

The Unicode Character Database, version 17.0.0: the property `Default_Ignorable_Code_Point` of its `DerivedCoreProperties.txt`.

- **Used for**: Which characters are never drawn (`FaceMeasure::Drawn()` in `layout/src/face_measure.cpp`): the 4,174 with that property, as 17 runs of numbers.
  The tests and the measure's fuzz target have the same runs written out again.
- **Licence**: The Unicode License v3, which the file's header points to (`https://www.unicode.org/terms_of_use.html`). © 2025 Unicode, Inc.
  It lets the data be used and passed on with its notice kept with the data or in the documentation that goes with it.
  Only the numbers of the characters are taken, which are facts; none of the file's text is.
- **How it is obtained**: Nothing is downloaded or copied.
  The numbers are written into a table of our own.
- **Shipped in firmware**: Yes (as those numbers).

### Liang's hyphenation method

Liang's hyphenation method (Franklin Mark Liang, *Word Hy-phen-a-tion by Com-put-er*, Stanford University, 1983), as TeX uses it.

- **Used for**: How `layout/hyphenator.h` finds where a word may be broken: patterns laid over the word, the largest number at each place deciding.
- **Licence**: A published method.
  No code and no patterns were taken.
- **How it is obtained**: Nothing is downloaded or copied.
  The hyphenator, the form of its table and `bn-hyphen` are our own code.
- **Shipped in firmware**: Yes (as that method).

### The Chicago Manual of Style

The Chicago Manual of Style (University of Chicago Press), its rule for breaking a URL or an e-mail address at the end of a line.

- **Used for**: Where `layout/paragraph_setter.h` lets a line end inside an address: after a colon, but not inside `://`, and after a double slash; before a single slash, a dot, a hyphen-minus, an underscore, a tilde, a question mark, a number sign, a percent sign, a comma or an at sign; before or after an equals sign or an ampersand; and with no hyphen added.
  The tests' second reading has the same (`tests/support/address_reading.h`).
- **Licence**: A published style guide.
  No text was taken.
- **How it is obtained**: Nothing is downloaded or copied.
  The rule is written into `layout/src/paragraph_setter.cpp`, which is our own code.
- **Shipped in firmware**: Yes (as that rule).


ESP-IDF bundles further components under their own licences; those that end up in the firmware image need their own entries here once the image contents settle.

## Fonts in a firmware

No font is in this repository, and making a fonts image on one's own computer asks nothing of anyone.
Giving a firmware out with an image in it is passing the fonts on in another form, and the SIL Open Font License 1.1, which every preset's fonts are under, has terms for that.
As its text reads:

- The fonts may be bundled and given out with any software, and are not to be sold by themselves.
- Each copy has to carry the fonts' copyright notices and the licence.
  So a firmware given out with an image made of a preset has to come with the notices of that preset's typefaces (the entries above have each, and Noto's as well for a preset that falls back to it, as every preset of the build's does) and the licence's text.
- What is made from the fonts stays under the Open Font License.
  An image is such a thing: glyphs chosen from the fonts and drawn at a few sizes.
  It is not under this project's licence, though the firmware beside it is.
- A version of a font that has been changed may not go by a reserved font name.
  "Plex" and "Source" are reserved, and an image is a changed version.
  The image holds no names, only roles (serif, sans, monospace, fallback), and the firmware is to name faces to whoever reads on it by those roles and not by the typefaces' names.
  A preset's file here is named for the fonts it is a recipe for, which are the makers' own files, unchanged.

Nothing yet puts the notices into a firmware or beside one: that is to be done before a firmware with fonts is given out.
A preset of one's own may name fonts under any terms, and what may be done with an image made of them is for whoever builds it to find out.

No hyphenation patterns are in this repository.
A language's patterns are someone's work and come under terms of their own, which differ from one language to the next: each set needs an entry here, with its terms read from its own file, before a table made from it is shipped or kept here.
American English's has one, above.

## Test books

`corpus/` holds 28 EPUB files that the tests read.
They are not this project's work and are not under its licence.
Each is kept unchanged, under the terms it came with.
None of it is in the firmware.

| From | Files | Terms |
|---|---|---|
| [Project Gutenberg](https://www.gutenberg.org) | 16 | The Project Gutenberg License, which is in each file. The works are in the public domain in the United States |
| [Standard Ebooks](https://standardebooks.org) | 7 | Texts and artwork in the public domain in the United States; Standard Ebooks' own work on each dedicated to the public domain (CC0 1.0) |
| [IDPF's EPUB 3 samples](https://github.com/IDPF/epub3-samples), release `20230704` | 5 | Three under CC BY-SA 3.0, one under CC BY-SA 2.5, one under the GNU Free Documentation License 1.2, as each file states. Two carry fonts under the fonts' own free licences (DejaVu Sans; STIX) |

`corpus/README.md` lists every file, with its authors, where it came from and its terms.
