# Third-party components

This file lists everything that Biblionaut builds against or ships but did not write.
Before a new dependency lands, add an entry for it here, and check its license against the component's own license file.

## What it builds against, or ships

### ESP-IDF

[ESP-IDF](https://github.com/espressif/esp-idf) 6.1.1 (`IDF_VERSION` in `tools/setup-idf.sh`, with the commit of that release in `IDF_COMMIT`).

- **Used for**: Device SDK: RTOS, drivers, boot, flashing tools.
- **License**: Apache-2.0.
- **How it is obtained**: Installed separately; not in this repository.
- **Shipped in firmware**: Yes (linked).

### FatFs

[FatFs](http://elm-chan.org/fsw/ff/) R0.16, as ESP-IDF carries it.

- **Used for**: The file system on the SD card.
- **License**: FatFs license: a one-clause BSD-style license by ChaN (source must keep the copyright notice; no condition on binaries).
- **How it is obtained**: With ESP-IDF, in its `fatfs` component; not in this repository.
- **Shipped in firmware**: Yes (linked).

### FreeRTOS

[FreeRTOS](https://www.freertos.org) 10.5.1, as ESP-IDF changed it for two cores.

- **Used for**: The kernel that ESP-IDF runs on: tasks, queues, semaphores, and timers.
- **License**: MIT.
  Copyright (C) 2021 Amazon.com, Inc. or its affiliates.
- **How it is obtained**: With ESP-IDF, in its `freertos` component; not in this repository.
- **Shipped in firmware**: Yes (linked).

### TLSF

[TLSF](https://github.com/mattconte/tlsf) 3.1, as [Espressif changed it](https://github.com/espressif/tlsf).

- **Used for**: The allocator under ESP-IDF's heap.
  The E-Ink 4 Plus's chip has the allocator in its ROM, so its firmware holds only what the headers define.
- **License**: BSD-3-Clause.
  Copyright (c) 2006-2016 Matthew Conte.
  ESP-IDF's copy names the license without its text, so `third_party/licenses/tlsf.txt` holds the text from the original's `tlsf.h`.
- **How it is obtained**: With ESP-IDF, in its `heap` component; not in this repository.
- **Shipped in firmware**: Yes (linked).

### Mbed TLS

[Mbed TLS](https://github.com/Mbed-TLS/mbedtls) 4.1.1 and the TF-PSA-Crypto 1.1.1 inside it, with Espressif's drivers for the chip's own hashing.

- **Used for**: The hashes with which ESP-IDF checks an app image.
- **License**: Apache-2.0, which this project chose of the two licenses that its `LICENSE` offers (the other is GPL-2.0-or-later).
  Copyright The Mbed TLS Contributors.
- **How it is obtained**: With ESP-IDF, in its `mbedtls` component; not in this repository.
- **Shipped in firmware**: Yes (linked).

### OpenBSD's SD card driver

[OpenBSD's SD/MMC driver](https://github.com/openbsd/src/tree/master/sys/dev/sdmmc), as ESP-IDF adapted it.

- **Used for**: Starting the SD card and reading and writing its blocks.
- **License**: ISC, as the sources' headers state it.
  Copyright (c) 2006 Uwe Stuehler.
- **How it is obtained**: With ESP-IDF, in its `sdmmc` component; not in this repository.
- **Shipped in firmware**: Yes (linked).

### UBSan runtime

The runtime of the undefined-behavior sanitizer from [HelenOS](https://www.helenos.org), as ESP-IDF adapted it (`esp_system/ubsan.c`).

- **Used for**: Nothing here: ESP-IDF links it into every firmware.
- **License**: BSD-2-Clause, as the source's header states it.
  Copyright (c) 2016 Linaro Limited; modified by Jiří Zárevúcky.
- **How it is obtained**: With ESP-IDF, in its `esp_system` component; not in this repository.
- **Shipped in firmware**: Yes (linked).

### RISC-V headers

The University of California's headers for RISC-V processors (`riscv/csr.h` and `riscv/encoding.h`), as ESP-IDF carries them.

- **Used for**: Reading and writing the registers of the X4's, the X3's, and the E-Ink 4 Plus's processors.
- **License**: BSD-3-Clause, as the headers state it.
  Copyright (c) 2010-2017 The Regents of the University of California; Copyright (c) 2018-2019 The libfemto authors.
- **How it is obtained**: With ESP-IDF, in its `riscv` component; not in this repository.
- **Shipped in firmware**: Yes (linked, as what the headers define), in the firmwares of those devices.

### Xtensa support code

Tensilica's and Cadence's code for Xtensa processors, as ESP-IDF carries it: the processor's hardware layer (`libxt_hal.a`), its headers, the code that enters an interrupt and switches tasks, and the `longjmp` patch used by the font trial.

- **Used for**: Running ESP-IDF on the ESP32-S3 of the T5, the PaperS3, the Eegoread A4, and the Metalio E-Ink 4.
- **License**: MIT, as the sources' headers state it.
  Copyright (c) 1998-2021 Tensilica Inc.; Copyright (c) 1999-2021 Cadence Design Systems, Inc.
- **How it is obtained**: With ESP-IDF, in its `xtensa`, `freertos`, and `esp_rom` components.
- **Shipped in firmware**: Yes (linked), in the firmwares of those devices.

### GCC's runtime libraries

libstdc++ and GCC's own headers, from [GCC](https://gcc.gnu.org) 15.2.0 as Espressif builds it.

- **Used for**: The C++ library.
- **License**: GPL-3.0-or-later with the GCC Runtime Library Exception 3.1, which lets a program that GCC compiled hold these libraries and be distributed under any terms.
  Copyright the Free Software Foundation, Inc.
  Parts of libstdc++ are also Copyright (c) 1994 Hewlett-Packard Company and Copyright (c) 1996 Silicon Graphics Computer Systems, Inc., and their notice has to go with every copy.
- **How it is obtained**: With ESP-IDF's toolchains; not in this repository.
- **Shipped in firmware**: Yes (linked).

### picolibc

[picolibc](https://github.com/picolibc/picolibc) 1.8.10, a C library made from newlib and AVR Libc, from ESP-IDF's toolchains, and the string functions that ESP-IDF took from newlib (`esp_libc`).

- **Used for**: The C library.
- **License**: BSD licenses and similar ones, which differ from file to file: `COPYING.picolibc` lists the terms of each file, and `COPYING.NEWLIB` holds newlib's.
  Copyright Keith Packard, Red Hat, Inc., SiFive Inc. and others.
  Those lists also name files under the GPL and the AGPL, which are tests and scripts of picolibc's own and not part of the library.
- **How it is obtained**: With ESP-IDF and its toolchains; not in this repository.
- **Shipped in firmware**: Yes (linked).

### Expat

[Expat](https://libexpat.github.io) 2.11.0.

- **Used for**: The XML parser (`epub/xml.h`), which reads the files that describe an EPUB, and the EPUB's chapters.
- **License**: MIT.
  Copyright (c) 1998-2000 Thai Open Source Software Center Ltd and Clark Cooper; Copyright (c) 2001-2025 Expat maintainers.
- **How it is obtained**: CMake downloads it from expat's releases on GitHub when a build is configured, and checks it against the SHA-256 in `third_party/expat/CMakeLists.txt`.
  The build compiles it unmodified, with our settings (`third_party/expat/expat_config.h`), and with the compiler's strict-aliasing assumptions turned off, as expat asks.
  Not in this repository.
- **Shipped in firmware**: Yes (linked), in a firmware that reads XML.
  Its license asks that the notice go with every copy, so it has to go with a firmware that is distributed.

### TeX's hyphenation patterns for American English

[TeX's hyphenation patterns for American English](https://github.com/hyphenation/tex-hyphen) (`hyph-en-us`, from the hyph-utf8 package at commit `29e003ea`, tagged CTAN-2024.12.31): Gerard D.C. Kuiken's patterns, which hold Donald E. Knuth's from `hyphen.tex`.

- **Used for**: Finding where an English word may be hyphenated.
  As part of the build, `bn-hyphen` packs the patterns into the table that `layout/hyphenator.h` reads.
  The table declares itself `en-US`, and the build compiles it in among the built-in tables (`hyphenation/built_in.h`).
- **License**: The file's own notice, read from the header of `hyph-en-us.tex` at that commit: "Copyright (C) 1990, 2004, 2005 Gerard D.C. Kuiken.
  Copying and distribution of this file, with or without modification, are permitted in any medium without royalty provided the copyright notice and this notice are preserved."
  Knuth's patterns are the file's first 4,447 patterns of 4,938, unchanged.
  They come under the notice of `hyphen.tex`, which lets them be changed so long as the result is not called `hyphen.tex`, and which has no copyright line.
- **How it is obtained**: When a build is configured, CMake downloads the plain-text form of the patterns and of the words written out with their hyphenation points (`hyph-en-us.pat.txt`, `hyph-en-us.hyp.txt`), and checks each against the SHA-256 in `third_party/hyph-en-us/CMakeLists.txt`.
  Not in this repository.
- **Shipped in firmware**: Yes (as the table), in a firmware that uses it: one built with the layout check, the pages check, or the book viewer.
  A firmware for reading books is built with the book viewer.
  The build compiles the copyright line and notice in with the table.

### The Unicode Character Database

[The Unicode Character Database](https://www.unicode.org/ucd/), version 17.0.0: each character's canonical combining class, which characters decompose into which, which are excluded from composition, and each character's case mappings.

- **Used for**: Composing a letter with the combining marks that follow it when a book's text is imported (`epub/mark_composer.h`).
  The line placer (`layout/line_placer.h`) puts each mark that was not composed on its letter by the mark's class.
  As part of the build, `third_party/unicode/composition.cmake` extracts from `UnicodeData.txt` each character's class and each pair of characters that composes, leaving out each pair whose composite `CompositionExclusions.txt` names.
  `third_party/unicode/composition.cpp` then packs them into the tables that it compiles in.
  The tests check the composer against Unicode's own normalization test, `NormalizationTest.txt`.
  Also used for putting a book's text in the case that CSS `text-transform` asks for (`epub/text_caser.h`).
  As part of the build, `third_party/unicode/case.cmake` extracts from `UnicodeData.txt` each character's simple case mappings, and from `SpecialCasing.txt` the mappings to more than one character that hold in every language.
  `third_party/unicode/case.cpp` then packs them into the tables that it compiles in, and the tests check the tables against both files.
- **License**: The Unicode License v3, read from <https://www.unicode.org/license.txt>: Copyright © 1991-2026 Unicode, Inc.
  It lets the data files be used, copied, modified, and distributed, so long as the copyright and permission notice go with every copy or are in the documentation that goes with it.
- **How it is obtained**: When a build is configured, CMake downloads `UnicodeData.txt`, `CompositionExclusions.txt`, and `SpecialCasing.txt` from `https://www.unicode.org/Public/17.0.0/ucd/`, and `NormalizationTest.txt` as well for a build with tests, and checks each against the SHA-256 in `third_party/unicode/CMakeLists.txt`.
  Not in this repository.
- **Shipped in firmware**: Yes (as the tables), in a firmware that imports books or draws lines of text, such as one built with the book viewer or the import check.
  Its license asks that the notice go with every copy, or in the documentation that goes with it, so it has to go with a firmware that is distributed.

### The Unicode Common Locale Data Repository

[The Unicode Common Locale Data Repository](https://cldr.unicode.org) (CLDR), release 49: the quotation marks of each language, from the `delimiters` of each language's file in `common/main` of `cldr-common-49.zip`, and those of `zh_Hant`, `pt_PT`, `fr_CA`, and `fr_CH`, with the regions that `likelySubtags` and `parentLocales` in `common/supplemental` give the first two.

- **Used for**: The quotation marks that the importer writes for a quotation (`q`) in each language (`epub/quote_marks.h`): the 103 languages whose marks differ from those of CLDR's root, which are English's, and the marks that a script or a region gives Chinese, Portuguese, and French.
  The table holds each language's own marks or those of the parent that CLDR names for it, and only the values that CLDR has approved or that a contributor confirmed, as ICU reads them.
  The tests' independent implementation uses the same values (`tests/e2e/reference/styles.py`).
- **License**: The Unicode License v3, read from the `LICENSE` file of `cldr-common-49.zip`: Copyright © 2001–2026 Unicode, Inc.
  It lets the data files be used, copied, modified, and distributed, so long as the copyright and permission notice go with every copy or are in the documentation that goes with it.
  The same file reserves the text of the LDML specification (Unicode Technical Standard #35), which nothing here uses.
- **How it is obtained**: Nothing is downloaded.
  The marks are written into a table of our own in `epub/src/quote_marks.cpp`, and into the test.
- **Shipped in firmware**: Yes (as the table), in a firmware that imports books: one built with the book viewer or the import check.
  Its license asks that the notice go with every copy, or in the documentation that goes with it, so it has to go with a firmware that is distributed.

### GoogleTest

[GoogleTest](https://github.com/google/googletest) 1.18.0.

- **Used for**: Host unit tests.
- **License**: BSD-3-Clause.
- **How it is obtained**: CMake downloads it from GoogleTest's releases on GitHub when the tests are configured, and checks it against the SHA-256 in `tests/CMakeLists.txt`.
  Not in this repository.
- **Shipped in firmware**: No.

### HarfBuzz

[HarfBuzz](https://github.com/harfbuzz/harfbuzz) 13.0.1.

- **Used for**: OpenType glyph substitution and positioning in the multilingual shaping check and the ordinary book reader.
- **License**: Old MIT License, in `COPYING`.
- **How it is obtained**: CMake verifies the release against the SHA-256 in `third_party/shaping.cmake`.
- **Shipped in firmware**: Yes (linked in the ordinary book viewer and the standalone shaping check).

### SheenBidi

[SheenBidi](https://github.com/Tehreer/SheenBidi) 2.9.0.

- **Used for**: Unicode bidirectional ordering and script boundaries in the multilingual shaping check and the ordinary book reader.
- **License**: Apache License 2.0, in `LICENSE`.
- **How it is obtained**: CMake verifies the release against the SHA-256 in `third_party/shaping.cmake`.
- **Shipped in firmware**: Yes (linked in the ordinary book viewer and the standalone shaping check).

### FreeType

[FreeType](https://freetype.org) 2.15.0.

- **Used for**: Rendering the glyphs of font files for `bn-font` (`tools/font`), the program that makes the fonts image on the build computer.
  The book viewer and the [render checks](docs/render-check.md) draw with it on a device.
- **License**: The FreeType License (`docs/FTL.TXT`), which this project chose of the two licenses that FreeType's `LICENSE.TXT` offers: BSD-like, with a clause that a product's documentation credits the FreeType Project.
  Copyright 1996-2002, 2006 by David Turner, Robert Wilhelm, and Werner Lemberg.
- **How it is obtained**: CMake downloads it from FreeType's own releases when a host build is configured, and checks it against the SHA-256 in `third_party/freetype/version.cmake`.
  Its own CMake files build it as a static library, without any of the other libraries it can use.
  Not in this repository.
- **Shipped in firmware**: Yes (linked in the book viewer and render checks).
  A fonts image holds the glyphs that FreeType rendered, and none of FreeType's code.
  `third_party/freetype/device.cmake` compiles FreeType for the device from the same download.
  Anyone who distributes firmware linked with FreeType has to credit the FreeType Project in its documentation.
  If `bn-font` itself is ever distributed as a program, its documentation has to say that it uses FreeType.

### Courier Prime

[Courier Prime](https://quoteunquoteapps.com/courierprime) 3.018, at commit `7fd585a2` of [quoteunquoteapps/CourierPrime](https://github.com/quoteunquoteapps/CourierPrime): the regular and the bold.

- **Used for**: The monospace face of the presets (`tools/font/presets/mono-courier-prime.preset`), unless the build requests the monospace face of a preset's own family.
  In the host tests, it is the real font that the tests run the font builder on (`tests/unit/tools/font_tool_test.cpp`, `tests/e2e/font_tool.py`, `tests/e2e/book_viewer.py`).
- **License**: SIL Open Font License 1.1, read from `OFL.txt` at that commit and from the font files themselves.
  Copyright 2015 The Courier Prime Project Authors.
  No reserved font name.
- **How it is obtained**: For the tests, CMake downloads it when the tests are configured, and checks each file against the SHA-256 in `third_party/courier-prime/CMakeLists.txt`.
  For a fonts image, CMake downloads it from the typeface's repository on GitHub when the `raster-fonts` target is built with that preset, and checks each file against the SHA-256 in `third_party/fonts/CMakeLists.txt`.
  Not in this repository.
- **Shipped in firmware**: In a fonts image made with that preset, as images of its glyphs and their metrics, and so in any firmware distributed with that image: see Fonts in a firmware, below.

### Noto

[Noto Serif, Noto Sans](https://notofonts.github.io) 2.015, and Noto Sans Mono 2.014, at commit `d14cc173` of [notofonts/notofonts.github.io](https://github.com/notofonts/notofonts.github.io): the unhinted TrueType files, four styles of the serif and the sans and two of the monospace; and from the same commit the regular of Noto Sans Math 3.000, Noto Sans Symbols 2.003, and Noto Sans Symbols 2 2.008.

- **Used for**: The preset that a fonts image is made from unless another is requested (`tools/font/presets/noto.preset`, `mono-noto.preset`).
  The built-in pack also includes Noto Sans Hebrew 3.001, Noto Naskh Arabic 2.021 and thirteen further Noto Sans script fonts from the same commit for shaped interface labels and reading fallback.
  The full list and individual copyright notices appear in `tools/font/notices.cmake` and the generated `fonts-notices.txt`.
  The optional SD experiment uses [Noto Sans CJK JP 2.004](https://github.com/notofonts/noto-cjk/tree/Sans2.004/Sans), © 2014–2021 Adobe, under the [SIL Open Font License 1.1](https://github.com/notofonts/noto-cjk/blob/Sans2.004/Sans/LICENSE) with reserved font name “Source”.
  The script `tools/font/cjk.py` checks its input hash and produces static subsets for horizontal text outside the firmware build.
  Noto Sans is the fallback face of the other presets, and Noto Sans Math, Noto Sans Symbols, and Noto Sans Symbols 2 are the fallback for symbols in every preset (`symbols.preset`).
  In the host tests, Noto Serif Italic and Noto Sans Regular are the real fonts on which the tests check how the font builder reads kerning, ligatures, and small capitals (`tests/e2e/font_kerning.py`, `font_ligatures.py`, `font_small_capitals.py`).
  The unit tests also use Noto Sans Regular, with Courier Prime, to test a fallback drawn from two files (`tests/unit/tools/font_tool_test.cpp`).
- **License**: SIL Open Font License 1.1, read from `fonts/LICENSE` at that commit and from the font files themselves.
  Copyright 2022 The Noto Project Authors; Noto Sans Hebrew credits the same authors in 2024, Noto Sans Bengali in 2025 and Noto Sans Math's file says Copyright 2022 Google LLC.
  No reserved font name.
- **How it is obtained**: CMake downloads the files from the typeface's repository on GitHub: the `fonts` target and the reader tests use the complete Noto set.
  It checks each file against the SHA-256 in `third_party/fonts/CMakeLists.txt`.
  Not in this repository.
- **Shipped in firmware**: In a fonts image made with that preset, or with another of the build's presets that falls back to it, as images of its glyphs and their metrics, and so in any firmware distributed with that image: see Fonts in a firmware, below.

The `fonts` partition includes the original Noto Serif, Noto Sans, Noto Sans Mono, and symbol files and their measurement plans.

### Barlow

[Barlow](https://github.com/google/fonts/tree/6d63f9ffb47704699f74fed2aa77f378bd908081/ofl/barlow) Regular, Bold, and Italic at commit `6d63f9ff` of Google Fonts.

- The `fonts` target rasterizes the three styles for the interface and includes the license in `builtin/fonts-notices.txt`.
  The host partition test uses Regular.
- **License** is the SIL Open Font License 1.1 from `ofl/barlow/OFL.txt` at that commit.
  Copyright 2017 The Barlow Project Authors (https://github.com/jpt/barlow).
- CMake fetches the files on demand and checks the hashes pinned in `third_party/fonts/CMakeLists.txt`.
  The partition contains the glyph pictures and metrics only for this typeface.

### IBM Plex

[IBM Plex](https://github.com/IBM/plex) Serif and Sans 3.006 and Mono 2.005, at commit `ba3013d7` of that repository: four styles of the serif and the sans and two of the monospace.

- **Used for**: The `plex` preset (`tools/font/presets/plex.preset`, `mono-plex.preset`).
- **License**: SIL Open Font License 1.1, read from `LICENSE.txt` at that commit and from the font files themselves.
  Copyright © 2017 IBM Corp. with Reserved Font Name "Plex".
- **How it is obtained**: CMake downloads the files from the typeface's repository on GitHub when the `raster-fonts` target is built with that preset, and checks each file against the SHA-256 in `third_party/fonts/CMakeLists.txt`.
  Not in this repository.
- **Shipped in firmware**: In a fonts image made with that preset, as images of its glyphs and their metrics, and so in any firmware distributed with that image: see Fonts in a firmware, below.

### Source Serif, Sans, and Code Pro

[Source Serif 4](https://github.com/adobe-fonts/source-serif) 4.005 (commit `80d3f889`), [Source Sans 3](https://github.com/adobe-fonts/source-sans) 3.052 (commit `87b37a2d`), and [Source Code Pro](https://github.com/adobe-fonts/source-code-pro) 2.042 (commit `803b7e23`), each from its repository's `release` branch: four styles of the serif and the sans and two of the monospace.

- **Used for**: The `source` preset (`tools/font/presets/source.preset`, `mono-source.preset`).
- **License**: SIL Open Font License 1.1, read from each repository's `LICENSE.md` at that commit and from the font files themselves.
  Copyright Adobe (http://www.adobe.com/): 2014 - 2023 for the serif, 2010-2024 for the sans, and 2023 for the monospace, each with Reserved Font Name 'Source'.
  Source is a trademark of Adobe.
- **How it is obtained**: CMake downloads the files from the typeface's repository on GitHub when the `raster-fonts` target is built with that preset, and checks each file against the SHA-256 in `third_party/fonts/CMakeLists.txt`.
  Not in this repository.
- **Shipped in firmware**: In a fonts image made with that preset, as images of its glyphs and their metrics, and so in any firmware distributed with that image: see Fonts in a firmware, below.

### SDL

[SDL](https://libsdl.org) 3.4.22.

- **Used for**: The desktop application's window (`hw/desktop/panel_window_sdl.cpp`), in a build configured with `BN_DESKTOP_WINDOW`.
- **License**: zlib license.
  Copyright (C) 1997-2026 Sam Lantinga.
- **How it is obtained**: CMake downloads it from SDL's releases on GitHub when such a build is configured, and checks it against the SHA-256 in `third_party/sdl/CMakeLists.txt`.
  Its own CMake files build it as a static library that holds only what a window needs.
  Not in this repository.
- **Shipped in firmware**: No.

### zlib

[zlib](https://zlib.net/).

- **Used for**: Only on the build computer.
  `bn-font sizes` (`tools/font`) uses it to compress a fonts image's glyph images, to report how much space they would take compressed.
  In the host tests, the unit tests and the inflater's fuzz target compare the output of our own inflater with zlib's.
  The tests also use it to make their ZIP files and the PNG reader's test pictures.
  The PNG reader's fuzz target uses it to decode each picture a second way.
- **License**: zlib license, read from `LICENSE` in the 1.4 release: Copyright (C) 1995-2026 Jean-loup Gailly and Mark Adler.
  It asks that its origin not be misrepresented, that changed copies be marked as such, and that the notice stay with the source; it asks nothing of a program built with it.
- **How it is obtained**: The build computer's own copy, whatever its version: macOS includes one (1.2.12 in the SDK of macOS 27), and on Linux it is the `zlib1g-dev` package (1.3.1 on Ubuntu 26.04).
  Windows has no copy, so there CMake downloads 1.4 from zlib's releases on GitHub when a build with the tests or `bn-font` is configured and checks it against the SHA-256 in `third_party/zlib/CMakeLists.txt`, and the build compiles it unmodified.
  Not in this repository.
- **Shipped in firmware**: No.

### ccache

[ccache](https://ccache.dev/) caches C and C++ compilations on the build computer.
CI installs 4.14.4 on Windows and checks the archive against the SHA-256 in `.github/workflows/ci.yml`.
Elsewhere the build uses the installed copy if available.
The [license](https://github.com/ccache/ccache/blob/v4.14.4/LICENSE.adoc) is GPL-3.0-or-later.
The tool runs during the build and ships in neither the desktop application nor the firmware.

### libFuzzer

[libFuzzer](https://llvm.org/docs/LibFuzzer.html), part of LLVM.

- **Used for**: The fuzzing engine: on a developer's computer, `tools/fuzz.py` links the fuzz targets (`tests/fuzz`) with it to search for inputs that make one of the book readers misbehave.
  No other build links it.
- **License**: Apache-2.0 with LLVM Exceptions.
- **How it is obtained**: The computer's own LLVM, of the major version in `tools/llvm-version`, which the format and tidy checks need too.
  Not in this repository.
- **Shipped in firmware**: No.

### OpenX4 E-Paper Community SDK, for the X4

[OpenX4 E-Paper Community SDK](https://github.com/open-x4-epaper/community-sdk).

- **Used for**: What the SDK worked out about the X4.
  For the panel: the initialization sequence and the values it sends, which refresh commands the panel accepts, and the waveform and drive voltages of the gray pass (the SDK's own gray table, not the ones that it says came from the maker's firmware).
  For the buttons: which pins they are on, and the voltage each one produces.
  For the battery: which pin its voltage is on, and that two resistors halve the voltage at that pin.
- **License**: MIT.
- **How it is obtained**: Nothing is downloaded or copied.
  The values are written into `hw/x4/display.cpp`, `hw/parts/ssd1677.cpp` (the gray table), `hw/xteink/input.cpp`, and `hw/x4/power.cpp`, which are otherwise our own code.
- **Shipped in firmware**: Yes (as the gray table and those values).

### OpenX4 E-Paper Community SDK, for the X3

[OpenX4 E-Paper Community SDK](https://github.com/open-x4-epaper/community-sdk), as CrossPoint carries it (its `open-x4-sdk`, `libs/display/EInkDisplay/src/EInkDisplay.cpp`).

- **Used for**: What the SDK worked out about the X3's panel: the initialization sequence and the values it sends, and the waveform tables of the full, half, and fast refreshes and of the gray pass.
  The SDK states the source of each: the full and half refreshes' tables came from Xteink's own firmware for the X3 (V5.6.21), the fast refresh's from [papyrix-reader](https://github.com/bigbag/papyrix-reader), and its community wrote the gray pass's.
  The project's owner decided to use the tables that came from the maker's firmware, as CrossPoint uses them.
  This entry and `hw/x3/waveforms.h` record where they came from.
- **License**: MIT.
  Copyright (c) 2025 Open X4 E-Paper Contributors.
  The fast refresh's tables came from papyrix-reader, which Pavel Liashkov built from CrossPoint.
  CrossPoint's copy of the SDK added them on 19 May 2026 (commit `4d93e09`), when papyrix-reader used the MIT License with CrossPoint's notice: Copyright (c) 2025 Dave Allie.
  The project changed its license on 20 December 2026, so check the new terms before using newer code from it.
- **How it is obtained**: Nothing is downloaded or copied.
  A script extracted the tables from the SDK's source into `hw/x3/waveforms.h`; nobody retyped them.
  The initialization sequence is written into `hw/x3/display.cpp`, which is otherwise our own code.
- **Shipped in firmware**: Yes (as those tables and values).

### FreeInk SDK

[FreeInk SDK](https://github.com/Free-Ink/freeink-sdk).

- **Used for**: Two facts about driving the X3's panel.
  First, a driver can apply the gray pass's tables to different pixels than the SDK applies them to, as FreeInk's own gray pass does, so that the planes are marked as `core/display.h` defines them.
  Second, switching the drive voltages on when they are already on produces no BUSY period.
- **License**: MIT.
  Copyright (c) 2026 FreeInk.
- **How it is obtained**: Nothing is downloaded or copied.
  The method is written into `hw/x3/display.cpp`, which is our own code.
- **Shipped in firmware**: Yes (as that method).

### CrossPoint, for telling an X3 from an X4

[CrossPoint](https://github.com/crosspoint-reader/crosspoint-reader).

- **Used for**: How to distinguish an X3 from an X4: that the X3 has a fuel gauge, a clock, and a motion sensor on I2C (GPIO 20 and 0), their addresses, which register of each to read and what it has to hold for the chip to count, and that two probes must each find two of them.
- **License**: MIT.
  Copyright (c) 2025 Dave Allie; since September 2026, Copyright (c) 2025 CrossPoint Reader organization.
- **How it is obtained**: Nothing is downloaded or copied.
  The method is written into `hw/xteink/board.cpp`, which is our own code.
- **Shipped in firmware**: Yes (as that method).

### CrossPoint, for the X4's power

[CrossPoint](https://github.com/crosspoint-reader/crosspoint-reader), reader firmware for the same devices.

- **Used for**: What its source shows about the X4's power: which pin reads high while USB power is present, and which pin keeps the battery connected while it is high.
  It also shows how to switch the device off: pull that pin low, hold it low, and enter deep sleep with the Power button set to wake the device.
- **License**: MIT.
  Copyright (c) 2025 Dave Allie; since September 2026, Copyright (c) 2025 CrossPoint Reader organization.
- **How it is obtained**: Nothing is downloaded or copied.
  The two pins and that sequence of steps are in `hw/x4/power.cpp`, which is otherwise our own code.
- **Shipped in firmware**: Yes (as those values and that method).

### LilyGo's T5 S3 Pro repository, for the T5's wiring

[LilyGo's T5 S3 Pro repository](https://github.com/Xinyuan-LilyGO/T5S3-4.7-e-paper-PRO): its pin map (`docs/pinmap.md`) and the schematic of board H752-01.

- **Used for**: Which pins and I2C addresses the T5's parts are on: the card's SPI bus, BOOT, the I2C bus and the addresses on it, the PCA9535's lines (the panel's OE and MODE, the user key, the TPS65185's PWRUP, VCOM_CTRL, WAKEUP, PWR_GOOD, and INT, the radio's rail), the panel's bus, and the front light's enable on GPIO 11, dimmed by a PWM at or below about 1 kHz.
- **License**: The repository states no license.
  This project takes from it only how the board is wired.
- **How it is obtained**: Nothing is downloaded or copied.
  The pins and addresses are written into `hw/t5`, which is our own code.
- **Shipped in firmware**: Yes (as those values).

### epdiy, for driving the T5's panel

[epdiy](https://github.com/vroland/epdiy), as LilyGo's repository above carries it for the T5 (`lib/epdiy`: the board `src/board/epd_board_v7.c`, the S3's output `src/output_lcd/lcd_driver.c`, and `src/waveforms/epdiy_ED047TC1.h`).

- **Used for**: How to drive the T5's panel.
  It shows the order in which it raises the expander's lines to bring the TPS65185 up, and that epdiy waits on its power-good register until every rail is good (0xFA).
  It sets VCOM to 1600 mV in the board's code.
  It shows the codes that drive a pixel in a frame (01 toward black, 10 toward white, 00 nothing), four pixels to a byte, with the first pixel in the lowest bits as epdiy's code reads them; on the T5 that order turns a line one pixel wide into dots.
  It shows the order of a frame's lines: STV low at a rising edge of CKV starts the gate driver, each row is shifted in while the row before it is driven, and LE latches each row before its own clock.
  One more latch follows the last row, and STH is low while a row is shifted in.
  For the ED047TC1, epdiy's two-level mode is five frames of 100 us per row, and the first light's frame counts start from it.
- **License**: LGPL-3.0.
- **How it is obtained**: Nothing is downloaded or copied.
  The method and those values are written into `hw/parts/tps65185.cpp`, `hw/s3panel/panel_bus.cpp`, `hw/t5/first_light.cpp`, `hw/include/hw/drive_codes.h`, and `hw/panel/frame_clock.cpp`, which are our own code.
- **Shipped in firmware**: Yes (as that method and those values), in a firmware built for the T5's first light.

### M5GFX, for driving the T5's and the PaperS3's panels

[M5GFX](https://github.com/m5stack/M5GFX).

- **Used for**: How its `Bus_EPD` drives the ED047TC1 on an ESP32-S3.
  It uses the LCD unit's i80 bus, with the source driver's start line (STH) as the bus's select line.
  It orders LE and CKV around the bus's transfer for each row.
  It begins a frame with STV low over one rising edge of CKV, and three more rising edges before the first row.
  It makes the data pins outputs before it creates the bus (from ESP-IDF 5.4).
  It puts a byte's first pixel in the byte's top two bits, which first light found correct on the T5.
  Its data for the PaperS3 (`src/board_detect/m5/generated/esp32s3_board_data.hpp`) and `Bus_EPD` also give the PaperS3's panel pins, and the order and times in which it switches the panel's two power pins: GPIO45, then 100 us before GPIO46, and GPIO46 off 10 us before GPIO45.
- **License**: MIT.
  Copyright (c) 2021 M5Stack.
- **How it is obtained**: Nothing is downloaded or copied.
  The method and those values are written into `hw/s3panel/panel_bus.cpp`, `hw/panel/frame_clock.cpp`, `hw/include/hw/drive_codes.h`, `hw/t5/first_light.cpp`, and `hw/papers3/panel.cpp`, which are our own code.
- **Shipped in firmware**: Yes (as that method and those values), in the T5's and the PaperS3's firmwares that drive their panels.

### T5S3-Reader, for driving the T5's panel

[T5S3-Reader](https://github.com/ShallowGreen123/T5S3-Reader), CrossPoint for the T5.

- **Used for**: How it drives this board's panel with M5GFX.
  It puts the bus's data-or-command line on GPIO 46, which is the radio socket's select line.
  It sends eight bytes that drive nothing after each row.
  It runs the source driver's clock at 16 MHz.
  It writes ENABLE `0x3F` after PWRUP.
- **License**: MIT.
  Its license file carries CrossPoint's notice: Copyright (c) 2025 Dave Allie.
  ShallowGreen123, who owns the repository, and its other contributors wrote the T5 code.
- **How it is obtained**: Nothing is downloaded or copied.
  The values are written into `hw/t5/panel_bus.h`, `hw/s3panel/panel_bus.h`, `hw/parts/tps65185.cpp`, and `hw/t5/first_light.cpp`, which are our own code.
- **Shipped in firmware**: Yes (as those values), in a firmware built for the T5's first light.

### M5Stack's PaperS3 documentation, for the PaperS3's wiring

[M5Stack's page for the PaperS3](https://docs.m5stack.com/en/core/PaperS3): its schematic, `sch_papers3_V1.0`, and its pin map.

- **Used for**: Which pins and I2C addresses the PaperS3's parts are on: the I2C bus on GPIO 41 and 42, with the clock, the motion sensor, and the touch controller on it; the card's SPI bus; the battery's divider on GPIO3, USB_DET on GPIO5, and the pin map's level of 200 mV above which USB power counts as present; the charger's status on GPIO4; the panel's bus; and the panel's two power pins, GPIO45 and GPIO46.
- **License**: The documentation states no license.
  This project takes from it only how the board is wired.
- **How it is obtained**: Nothing is downloaded or copied.
  The pins and addresses are written into `hw/papers3`, which is our own code.
- **Shipped in firmware**: Yes (as those values).

### M5Unified, for switching the PaperS3 off

[M5Stack's M5Unified](https://github.com/m5stack/M5Unified/tree/fb20bf98cf73416bf15e004cd4b2237972900f7d), the power pin table in `src/M5Unified.inl` and the shutdown sequence in `src/utility/Power_Class.inl`.

- **Used for**: The PMS150G power-off signal on GPIO44, five pulses of 50 ms low and 50 ms high.
- **License**: MIT.
  Copyright (c) 2021 M5Stack.
- **How it is obtained**: The firmware uses only the pin number and signal timing.
  The code in `hw/papers3/power.cpp` is our own.
- **Shipped in firmware**: Yes, as those values.

### GSLX680 lab, for Eegoread touch

[Chromanaut's independent controller program v0.2.1](https://github.com/chromanaut/gslx680-lab/releases/tag/v0.2.1) (commit `69df48e`) uses the same [MIT license](LICENSE) and copyright as Biblionaut.
The Eegoread build verifies the pinned source archive and assembles `firmware/combined.s` with LLVM (`app/firmware/gslx680.cmake`).
Biblionaut packs the instructions into 22 pages and verifies their hash against the program tested in the lab.
Only the packed controller program ships in the Eegoread application.

### FreeInk, for the Eegoread A4's wiring and its panel

[FreeInk SDK](https://github.com/Free-Ink/freeink-sdk), its notes on the A4 (`docs/eego-a4-support.md`), its profile of the board (`libs/hardware/BoardConfig/include/BoardConfig.h`), and its driver for the A4's panel (`libs/display/FreeInkDisplay/src/driver/Uc8279cA4Driver.cpp` and `libs/display/FreeInkDisplay/src/lut/Uc8279cA4Luts.h`), as of commit `7216585` (17 December 2026).

- **Used for**: How the A4 and the A4 Lite are wired: the I2C bus on GPIO 1 and 2 and the addresses on it; the keys on GPIO 5, 7, and 8, and which level each has while it is down; the card's SPI bus; GPIO4, which keeps the board's power on; what GPIO6 does on each kind of unit; the charger's status on GPIO11; the light driver's enable on GPIO12; and, on units without a gauge, the battery's voltage on GPIO10 through a divider of 1.559.
  What the maker's own firmware (V1.1.7) logs as it starts on an A4 and on an A4 Lite agrees on every one of these that it names, and adds the touch controller's interrupt on GPIO9.
  How to drive the panel: its SPI bus and its 20 MHz clock; a reset held low for 10 ms, and the waits around it; the set-up sequence and the values it sends, which FreeInk took from the maker's firmware; the partial window's commands and its last byte; the "VCOM and data interval" byte for each kind of refresh; and switching the drive voltages off before a reset.
  The waveform tables of the half and the fast refresh, which FreeInk states it took from the maker's firmware V1.0.3.
  The maker's firmware V1.1.7, as read from an A4 Lite, holds each of them byte for byte.
  The project's owner decided to use the tables that came from the maker's firmware, as for the X3.
  The full refresh adds a group to the maker's half refresh.
  The fast refresh keeps the maker's drive directions and shortens both the drive and the rest.
  The gray pass's tables are this project's own, found by measuring.
  This entry and `hw/eegoreada4/waveforms.h` record where each came from.
- **License**: MIT.
  Copyright (c) 2026 FreeInk.
- **How it is obtained**: The build downloads or copies nothing.
  A script extracted the maker's tables from FreeInk's source into `hw/eegoreada4/waveforms.h`; nobody retyped them.
  The pins, addresses, values, and methods are written into `hw/eegoreada4`, which is otherwise our own code.
- **Shipped in firmware**: Yes (as those tables, values, and methods), in the Eegoread A4's firmware.

### Metalio's firmware for the E-Ink 4 Plus, for its wiring and its panel

[Metalio-E-INK4-Plus](https://github.com/CloudZao/Metalio-E-INK4-Plus), the maker's own firmware for the board, as of commit `6ef40d7c` (11 December 2026).

- **Used for**: How the E-Ink 4 Plus is wired, for the board's hardware version 1.4 (`main/boards/metalio-e-ink4-plus/config.h`): the I2C bus on GPIO 0 and 1 and the addresses on it; the TCA9555's lines (the TPS65185's VCOM_CTRL, PWRUP, WAKEUP, and PWR_GOOD, the keys, and the rest); the panel's pins; the BOOT key on GPIO61; the touch panel's drawn keys, reported at y 1600 and x 100, 200, and 300; and the card's pins.
  How it drives the panel (`main/boards/common/display/epdiy/`): the E0470A14-AF's size, its 20 MHz clock, ten clocks after each row's data, VCOM at 1200 mV, the order in which it raises and lowers the expander's lines, XOE, and MODE, and XOE low at least 12 us before the rails go down.
  How it reads the CX25601N charger's part and status registers (`main/boards/common/power/cx25601n/`).
  How it parks the board for standby (`main/boards/common/display/epdiy/panel/epd_board_adapter.c`, and `main/sysmgmt/power/policy/README.md`): the expander's lines made outputs at low, and the panel's pins held low, while the chip sleeps.
  The battery's voltage at each tenth of its charge, which the maker measured at about 1,000 mA after a charge to 4.3 V (`config.h`, as of commit `8c3359f4`): the estimated battery models of the E-Ink 4 Plus and the E-Ink 4 begin from it (`docs/battery-calibration.md`).
  How long it buzzes the vibration motor on the expander's P03 at a touch (`main/boards/common/haptics/vibration.cc`, and `BOARD_VIBRATION_FEEDBACK_PULSE_MS` in `config.h`): at its weakest, 35 ms of 50 Hz pulses at 70%.
  How it drives the front light (`main/boards/common/display/frontlight.cc`, and `FL_COOL_PIN`, `FL_WARM_PIN`, and `BOARD_FRONTLIGHT_MAX_OUTPUT_PERCENT` in `config.h`): the cool color's YX6016N driver enabled from GPIO 6 and the warm one's from GPIO 7, each dimmed by a PWM at 20 kHz whose duty it caps at 10%, and how it mixes the two colors by warmth.
- **License**: MIT.
  Copyright (c) 2025 Shenzhen Xinzhi Future Technology Co., Ltd. and the project's contributors.
- **How it is obtained**: Nothing is downloaded or copied.
  The pins, addresses, and values, and the method, are written into `hw/metalio4plus`, which is our own code.
- **Shipped in firmware**: Yes (as those values and that method), in the E-Ink 4 Plus's firmware; the battery's values also in the E-Ink 4's.

### Metalio's firmware for the E-Ink 4, for its wiring and its panel

[Metalio-E-INK4](https://github.com/CloudZao/Metalio-E-INK4), the maker's own firmware for the board, as of commit `d12f481f` (13 October 2026).

- **Used for**: How the E-Ink 4 is wired (`main/boards/metalio-e-ink-4/config.h`, `main/boards/common/bus/IOExpander.hpp`): the I2C bus on GPIO 41 and 42 and the addresses on it; the TCA9555's lines (the two rails, the amplifier, the USB socket's switch, the volume keys, the touch controller's reset, and the pulses that switch the board off); the power key on GPIO3 and BOOT on GPIO0; the vibration motor on GPIO44, and its pulse of 35 ms (`VIBRATION_MOTOR_PULSE_MS`); and the card's pins.
  How the touch panel reports (`config.h`, `main/boards/metalio-e-ink-4/display/metalio_touch.c`): in the page's reading orientation, 480 across and 800 down, with the three keys drawn below the page as the points (80, 900), (240, 900), and (400, 900), named Home, Next, and Previous; and that the controller's interrupt is on GPIO1 and that a 10 ms low on its reset line wakes it.
  How it switches the board off (`main/boards/common/power_policy/power_hw.cc`): both rails kept on, and P13 high for 100 ms and low for 100 ms until the power goes.
  Which registers of the CX25601N charger it reads (`main/boards/common/power/cx25601n.cc`).
  How to drive the panel (`main/boards/metalio-e-ink-4/display/esp_lcd_panel_ssd1677.c` and `esp_lcd_ssd1677_commands.h`): its SPI pins; the booster's soft-start values and the display options sent while setting it up; that the driver sends the waveform of every refresh, with its gate voltage, source voltages, and VCOM; and the border setting of a partial update.
  The waveform table of a full refresh, and the voltages that a full and a fast refresh run at (`main/display/LUT/epd_lut_fastupdate.h` and `epd_lut_partial.h`, the tables that the firmware builds).
  How long a fast refresh drives a pixel that changes, 13 frames at 50 frames a second (`epd_lut_partial.h`).
  The gray pass's voltages, which are also the X4's (`main/display/LUT/epd_lut_4gray.h`); its table is our own.
- **License**: MIT, as the repository's license file states.
  Copyright (c) 2026 CloudZao.
  The headers of the panel driver's files and of the two tables' files mark them Apache-2.0, and name no copyright holder.
- **How it is obtained**: Nothing is downloaded or copied.
  The pins, addresses, and values, and the method, are written into `hw/metalio4`, which is our own code.
  The table of a full refresh is in `hw/metalio4/display.cpp`, and a script compared it, byte for byte, with the maker's file.
  The table of a fast refresh there is our own.
- **Shipped in firmware**: Yes (as those values, those tables, and that method), in the E-Ink 4's firmware.

### FreeInk, for the Metalio E-Ink 4's wiring

[FreeInk SDK](https://github.com/Free-Ink/freeink-sdk), its notes on the E-Ink 4 (`docs/metalio-eink4-support.md`), as of commit `dae6a49a` (20 December 2026).

- **Used for**: What the notes add to the maker's firmware: that the expander is a TCA9555, that the touch controller answers only while it is awake, that a single pulse on P13 does not switch the board off, and that the panel's data-or-command and reset lines are as the maker's code has them, not as its list of pins does.
- **License**: MIT.
  Copyright (c) 2026 FreeInk.
- **How it is obtained**: Nothing is downloaded or copied.
- **Shipped in firmware**: Yes (as those facts), in the E-Ink 4's firmware.

### FreeInk, for the batteries

[FreeInk SDK](https://github.com/Free-Ink/freeink-sdk), its battery monitor (`libs/hardware/BatteryMonitor/src/BatteryMonitor.cpp`), as of commit `4aee76c9` (24 December 2026).

- **Used for**: The voltage of a battery at rest that is charged to 4.2 V, at each tenth of its charge (`LIION_NOTCH_MV`).
  The estimated battery models of the X4, the X3, the PaperS3, and the Eegoread A4 begin from it (`docs/battery-calibration.md`).
- **License**: MIT.
  Copyright (c) 2026 FreeInk.
- **How it is obtained**: Nothing is downloaded or copied.
  The values, changed as that document describes, are written into each port's `power.cpp`, which is our own code.
- **Shipped in firmware**: Yes (as those values), in the firmware of those four devices.

## Methods, standards, and values taken from elsewhere

### Granlund and Montgomery's division by multiplication

Granlund and Montgomery's division by multiplication (Torbjörn Granlund and Peter L. Montgomery, *Division by Invariant Integers using Multiplication*, PLDI 1994, figure 4.1).

- **Used for**: How `draw/divide.h` divides every pixel of a row by the same number: it computes a multiplier and two shifts once, and they produce the same quotient as division.
- **License**: A published method.
  No code was taken.
- **How it is obtained**: Nothing is downloaded or copied.
  `Divider` is our own code.
- **Shipped in firmware**: Yes (as that method).

### Crochemore and Perrin's two-way string matching

Crochemore and Perrin's two-way string matching (Maxime Crochemore and Dominique Perrin, *Two-way string-matching*, Journal of the ACM 38(3), 1991).

- **Used for**: How `core/text_search.h` finds one text in another: it cuts the text that it looks for in two at a place found once, and compares one piece forward and the other backward, so its time is proportional to the length of the text that it searches.
- **License**: A published method.
  No code was taken.
- **How it is obtained**: Nothing is downloaded or copied.
  `ContainsText()` is our own code.
- **Shipped in firmware**: Yes (as that method).

### The JPEG standard

The JPEG standard (ITU-T Recommendation T.81, *Digital compression and coding of continuous-tone still images*, 1992).

- **Used for**: How `draw/jpeg.h` reads a JPEG picture: its markers, Huffman codes, scans, and inverse transform.
  For the tests, `tests/support/jpeg_builder.h` and the encoder in `tests/e2e/jpeg_tool.py` write the tests' pictures with the tables of its Annex K (tables K.1 and K.2 of quantization, K.3 to K.6 of Huffman codes) and with the procedure in its section K.2 for making a table of codes for a picture.
- **License**: A published standard.
  No code was taken.
- **How it is obtained**: Nothing is downloaded or copied.
  The JPEG reader and the tests' encoders are our own code, and the Annex K tables are written into them from the standard.
- **Shipped in firmware**: Yes (as that method).

### The HTML Standard

The HTML Standard (WHATWG, *HTML: Living Standard*), its section on rendering.

- **Used for**: The styles that `epub/style_stack.h` assigns to each kind of element by default, when a book specifies nothing.
  These are which elements are blocks and which are not displayed, the sizes and margins of headings, the 40 pixels by which a `blockquote` is indented and a list is padded, which elements are bold, italic, underlined, struck through, raised, lowered, or monospace, the one-pixel line around an `hr` (`border-style: inset; border-width: 1px`), and the quotes around a `q` (`q::before { content: open-quote }`, `q::after { content: close-quote }`).
  The tests' independent implementation uses the same values (`tests/e2e/reference/styles.py`).
- **License**: A published standard.
  Copyright © WHATWG (Apple, Google, Mozilla, Microsoft), under the Creative Commons Attribution 4.0 International License, and under the BSD 3-Clause License for what is taken into source code, as its section on intellectual property rights says.
  Its style sheet was not copied.
- **How it is obtained**: Nothing is downloaded or copied.
  The values are written into a table of our own in `epub/src/style_stack.cpp`, and into the test.
- **Shipped in firmware**: Yes (as those values).

### CSS Backgrounds and Borders Module Level 3

[CSS Backgrounds and Borders Module Level 3](https://www.w3.org/TR/css-backgrounds-3/) (W3C, the Candidate Recommendation Draft of 11 March 2024), its properties for borders.

- **Used for**: The pixel widths of the border-width keywords (`epub/css.h`): `thin`, `medium`, and `thick` are 1, 3, and 5 pixels.
  A line style or width that a `border` shorthand leaves out takes CSS's initial value: no line, and a medium width.
  The tests' independent parser uses the same values (`tests/e2e/reference/css.py`).
- **License**: A published standard.
  Copyright © 2024 World Wide Web Consortium; "W3C® liability, trademark and permissive document license rules apply", the license being the W3C Software and Document License at https://www.w3.org/copyright/software-license/, as the page says.
- **How it is obtained**: Nothing is downloaded or copied.
  The values are written into `epub/src/css.cpp`, which is otherwise our own code, and into the test.
- **Shipped in firmware**: Yes (as those values).

### CSS Counter Styles Level 3

[CSS Counter Styles Level 3](https://www.w3.org/TR/css-counter-styles-3/) (W3C, the Candidate Recommendation Snapshot of 27 July 2021), its predefined counter styles.

- **Used for**: The text of the marker before a list item (`layout/list_marker.h`).
  This covers the symbols of `disc`, `circle`, and `square`, decimal digits, decimal digits padded to at least two digits, letters as the alphabetic system writes a number, and roman numerals as the additive system writes them, from 1 to 3999.
  It also covers decimal digits where a style has no way to write a number, and the period after a number.
  The tests' own independent implementations produce the same (`tests/e2e/pages_tool.py`, `tests/fuzz/list_marker_fuzz.cpp`).
- **License**: A published standard.
  Copyright © 2021 W3C® (MIT, ERCIM, Keio, Beihang); "W3C liability, trademark and permissive document license rules apply", the license being W3C's at https://www.w3.org/Consortium/Legal/2015/copyright-software-and-document, as the page says.
- **How it is obtained**: Nothing is downloaded or copied.
  The values are written into `layout/src/list_marker.cpp`, which is otherwise our own code, and into the tests.
- **Shipped in firmware**: Yes (as those values).

### The Adobe Glyph List

[The Adobe Glyph List](https://github.com/adobe-type-tools/agl-aglfn) (Adobe, `glyphlist.txt`, table version 2.0 of 20 September 2002), its names `Asmall` to `Zsmall`.

- **Used for**: The code points at which a fonts image stores a face's small capitals of a to z: U+F761 to U+F77A, where the list puts small capitals A to Z (`tools/font/small_capitals.h`).
  The tests' own check uses the same code points (`tests/e2e/font_small_capitals.py`).
- **License**: BSD-3-Clause, as the file's header states.
  Copyright 2002-2019 Adobe.
- **How it is obtained**: Nothing is downloaded or copied.
  The first of the code points is written into `tools/font/small_capitals.h`, which is otherwise our own code, and into the test.
- **Shipped in firmware**: Yes (as those code points, in a fonts image made with small capitals).

### Blink

[Blink](https://chromium.googlesource.com/chromium/src/+/main/third_party/blink/), Chromium's rendering engine: `InlineLayoutStateStack::ApplyBaselineShift()` in its `third_party/blink/renderer/core/layout/inline/inline_box_state.cc`.

- **Used for**: How far `layout/face_setting.h` shifts raised or lowered text from the baseline: a third of the size plus a pixel above it, and a fifth of the size plus a pixel below it, as Blink shifts `vertical-align: super` and `sub`.
- **License**: BSD-3-Clause, as Chromium's `LICENSE` states; the file's header names that `LICENSE`.
  Copyright 2015 The Chromium Authors.
- **How it is obtained**: Nothing is downloaded or copied.
  The values are written into `layout/src/face_setting.cpp`, which is otherwise our own code.
- **Shipped in firmware**: Yes (as those values).

### The HTML 4.01 Specification's character entities

The HTML 4.01 Specification (W3C Recommendation, 24 December 1999), its section 24, *Character entity references in HTML 4*.

- **Used for**: The names by which a document may write a character, and the character each one stands for: the 252 names of its three sets (Latin-1, symbols, and markup and internationalization), in `epub/src/html_entities.cpp`, together with `apos`, which XHTML 1.0 adds.
  The tests' independent implementation takes them from Python's own list, `html.entities` (`tests/e2e/reference/chapter.py`).
- **License**: A published standard.
  Copyright © 1997-1999 W3C (MIT, INRIA, Keio).
  Its entity sets carry the notice of ISO 8879, from which their names come, which gives leave to copy them for use with conforming SGML systems and applications.
  This project takes only the names and the numbers of the characters, which are facts, and none of its text.
- **How it is obtained**: Nothing is downloaded or copied.
  The names and numbers are written into a table of our own, generated once from Python's list of the same names.
- **Shipped in firmware**: Yes (as those names and numbers).

### ISO 639-2

ISO 639-2 (*Codes for the representation of names of languages, Part 2: Alpha-3 code*), as its registration authority, the Library of Congress, lists its codes with each one's ISO 639-1 code beside it (`https://www.loc.gov/standards/iso639-2/ISO-639-2_utf-8.txt`).

- **Used for**: Mapping a language's three-letter code, which some books use to name their language, to its two-letter code (`layout/src/chapter_hyphenators.cpp`): every code in the list that has a two-letter equivalent, in both the bibliographic and the terminological forms, 203 codes in all.
- **License**: A published standard, whose list the Library of Congress publishes for anyone to read.
  This project takes only the codes, which are facts, and none of its text.
- **How it is obtained**: Nothing is downloaded or copied by the build.
  The codes are written into a table of our own, generated once from the list.
- **Shipped in firmware**: Yes (as those codes).

### The Unicode Character Database

The Unicode Character Database, version 17.0.0: the property `Default_Ignorable_Code_Point` of its `DerivedCoreProperties.txt`.

- **Used for**: Which characters are never drawn (`FaceMeasure::Drawn()` in `layout/src/face_measure.cpp`): the 4,174 characters with that property, stored as 17 ranges of code points.
  The tests and the measure's fuzz target each hold their own copy of the same ranges.
- **License**: The Unicode License v3, which the file's header points to (`https://www.unicode.org/terms_of_use.html`). © 2025 Unicode, Inc.
  It lets the data be used and passed on with its notice kept with the data or in the documentation that goes with it.
  This project takes only the numbers of the characters, which are facts, and none of the file's text.
- **How it is obtained**: Nothing is downloaded or copied.
  The numbers are written into a table of our own.
- **Shipped in firmware**: Yes (as those numbers).

### Liang's hyphenation method

Liang's hyphenation method (Franklin Mark Liang, *Word Hy-phen-a-tion by Com-put-er*, Stanford University, 1983), as TeX uses it.

- **Used for**: How `layout/hyphenator.h` finds where a word may be hyphenated: it matches patterns against the word, and at each position the largest number decides.
- **License**: A published method.
  No code and no patterns were taken.
- **How it is obtained**: Nothing is downloaded or copied.
  The hyphenator, the form of its table, and `bn-hyphen` are our own code.
- **Shipped in firmware**: Yes (as that method).

### The Chicago Manual of Style

The Chicago Manual of Style (University of Chicago Press), its rule for breaking a URL or an e-mail address at the end of a line.

- **Used for**: Where `layout/paragraph_setter.h` lets a line end inside an address.
  A line may end after a colon (but not inside `://`) and after a double slash.
  It may end before a single slash, a dot, a hyphen-minus, an underscore, a tilde, a question mark, a number sign, a percent sign, a comma, or an at sign.
  It may end before or after an equals sign or an ampersand.
  The setter adds no hyphen at such a break.
  The tests' independent implementation follows the same rule (`tests/support/address_reading.h`).
- **License**: A published style guide.
  No text was taken.
- **How it is obtained**: Nothing is downloaded or copied.
  The rule is written into `layout/src/paragraph_setter.cpp`, which is our own code.
- **Shipped in firmware**: Yes (as that rule).


ESP-IDF bundles further components under their own licenses.
Each one that a firmware includes has its own entry here, and `tools/firmware-notices.py` fails the build of a firmware that links code by anyone else ([Notices](#notices-that-go-with-a-firmware)).

## Acknowledgements on the device

The book viewer's menu has an About list that credits the licensed projects above ([About](docs/book-menu.md#about)).
It has two parts:

- **Included in Biblionaut** lists each project whose code or tables ship in a firmware, with its license.
  The project's entry here says "linked" or "table" after "Shipped in firmware".
  The project's row opens its license text ([License texts](docs/book-menu.md#license-texts)).
- **With thanks to** lists each project that taught us only a method or a value.
  It names no license, because no code from these projects ships.

When you add a licensed project that ships in a firmware, add a row to `settings/src/about.cpp` too, with the names of its license texts; tests compare the rows with the entries here and with the table of `tools/firmware-notices.py`.
The list does not replace the notices, which go beside the firmware: it shows each project's license, without the copyright years of each file, and only the main terms of picolibc.

## Notices that go with a firmware

Most of the licenses above require that the copyright notice and the license's text go with every copy of the software, and a firmware is a copy.
So each build writes them in a text file for whoever distributes what it made:

- A firmware build writes `biblionaut-notices.txt` beside the firmware.
  `tools/firmware-notices.py` reads what the firmware and its bootloader link, and writes the notices of those projects only.
- The `fonts` target writes `fonts-notices.txt` beside the reader partition image with the licenses for Noto and Barlow.
  The `raster-fonts` target writes the licenses for the selected raster preset beside its image.

Give both files to whoever you give a firmware and its fonts to ([Give someone a firmware](docs/building.md#give-someone-a-firmware)).

When you add a project whose code or tables ship in a firmware, add it to the table in `tools/firmware-notices.py` as well.
A test compares the table with the entries here.
The license texts that no download brings with it are in `third_party/licenses`, each copied from its project's own license file, or from the header that states the license.

A device shows the license texts of the projects that it includes in its About list.
`third_party/licenses/about` keeps those texts in the form that a device shows, each paragraph on one line, because the desktop build has no ESP-IDF to read them from.
After you add a project, or update ESP-IDF or its toolchain, run `tools/firmware-notices.py --shown BUILD` on a firmware build, read what changed in that folder, and commit it.
A firmware build fails while a kept text is not what its files give ([The notices](docs/building.md#the-notices)).

## Fonts in a firmware

This repository contains no fonts, and making a fonts image on your own computer places no obligation on anyone.
Distributing a firmware with an image in it distributes the fonts in another form, and the SIL Open Font License 1.1, which covers every preset's fonts, sets terms for that.
As its text reads:

- The fonts may be bundled and distributed with any software, and are not to be sold by themselves.
- Each copy has to carry the fonts' copyright notices and the license.
  So a firmware that is distributed with an image made from a preset has to come with the license's text and with the copyright notices of that preset's typefaces, which `fonts-notices.txt` holds.
  Every preset of the build falls back to Noto, so the notices include Noto's as well.
- Anything made from the fonts stays under the Open Font License.
  An image is made from them: `bn-font` selects glyphs from the fonts and draws them at a few sizes.
  It is not under this project's license, though the firmware beside it is.
- A version of a font that has been changed may not go by a reserved font name.
  "Plex" and "Source" are reserved, and an image is a changed version.
  The `family` lines of the `plex` and `source` presets give an image those names, and the Text page shows them.
  So before you distribute an image made from either preset, change its `family` lines to names of your own.
  Noto and Courier Prime reserve no names, so an image made from the default preset can be distributed as it is.

A preset of your own may name fonts under any terms, and whoever builds an image from them has to find out what may be done with it.

This repository contains no hyphenation patterns.
Each language's patterns are someone's work, under their own terms, which differ from one language to the next.
Each set needs an entry here, with its terms read from its own file, before a firmware ships a table made from it or this repository keeps one.
The American English patterns have one, above.

## Test books

`corpus/` holds 28 EPUB files that the tests read.
They are not this project's work and are not under its license.
Each is kept unchanged, under the terms it came with.
None of them is in the firmware.

| From | Files | Terms |
|---|---|---|
| [Project Gutenberg](https://www.gutenberg.org) | 16 | The Project Gutenberg License, which is in each file. The works are in the public domain in the United States |
| [Standard Ebooks](https://standardebooks.org) | 7 | Texts and artwork in the public domain in the United States; Standard Ebooks' own work on each dedicated to the public domain (CC0 1.0) |
| [IDPF's EPUB 3 samples](https://github.com/IDPF/epub3-samples), release `20230704` | 5 | Three under CC BY-SA 3.0 (one with parts under CC BY 3.0), one under CC BY-SA 2.5, one under the GNU Free Documentation License 1.2, as each file states. Two carry fonts under the fonts' own free licenses (DejaVu Sans; STIX) |

`corpus/README.md` lists every file, with its authors, where it came from and its terms.
