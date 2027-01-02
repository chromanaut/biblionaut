# Third-party components

This file lists everything that Biblionaut builds against or ships and that this project did not write.
Before you merge a new dependency, add an entry for it here, and check its license against the component's own license file.

## Components

ESP-IDF bundles further components under their own licenses.
Each component that a firmware includes has its own entry here.
`tools/firmware-notices.py` fails the build of a firmware that links code from any other project ([Notices](#notices-that-go-with-a-firmware)).

### ESP-IDF

[ESP-IDF](https://github.com/espressif/esp-idf) 6.1.1 (`IDF_VERSION` in `tools/setup-idf.sh`, with the commit of that release in `IDF_COMMIT`).

- **Used for**: Device SDK: RTOS, drivers, boot, flashing tools.
- **License**: Apache-2.0.
- **How it is obtained**: Installed separately; not in this repository.
- **Shipped in firmware**: Yes (linked).

### FatFs

[FatFs](http://elm-chan.org/fsw/ff/) R0.16, as ESP-IDF includes it.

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
  The E-Ink 4 Plus's chip has the allocator in its ROM, so its firmware contains only what the headers define.
- **License**: BSD-3-Clause.
  Copyright (c) 2006-2016 Matthew Conte.
  ESP-IDF's copy names the license without its text, so `third_party/licenses/tlsf.txt` holds the text from the original's `tlsf.h`.
- **How it is obtained**: With ESP-IDF, in its `heap` component; not in this repository.
- **Shipped in firmware**: Yes (linked).

### Mbed TLS

[Mbed TLS](https://github.com/Mbed-TLS/mbedtls) 4.1.1 and the TF-PSA-Crypto 1.1.1 inside it, with Espressif's drivers for the chip's hashing hardware.

- **Used for**: The hashes with which ESP-IDF checks an app image.
- **License**: Apache-2.0, which this project chose of the two licenses that its `LICENSE` offers (the other is GPL-2.0-or-later).
  Copyright The Mbed TLS Contributors.
- **How it is obtained**: With ESP-IDF, in its `mbedtls` component; not in this repository.
- **Shipped in firmware**: Yes (linked).

### OpenBSD's SD card driver

[OpenBSD's SD/MMC driver](https://github.com/openbsd/src/tree/master/sys/dev/sdmmc), as ESP-IDF adapted it.

- **Used for**: Initializing the SD card, and reading and writing its blocks.
- **License**: ISC, as the sources' headers state it.
  Copyright (c) 2006 Uwe Stuehler.
- **How it is obtained**: With ESP-IDF, in its `sdmmc` component; not in this repository.
- **Shipped in firmware**: Yes (linked).

### UBSan runtime

The runtime of the undefined-behavior sanitizer from [HelenOS](https://www.helenos.org), as ESP-IDF adapted it (`esp_system/ubsan.c`).

- **Used for**: Nothing in Biblionaut: ESP-IDF links it into every firmware.
- **License**: BSD-2-Clause, as the source's header states it.
  Copyright (c) 2016 Linaro Limited; modified by Jiří Zárevúcky.
- **How it is obtained**: With ESP-IDF, in its `esp_system` component; not in this repository.
- **Shipped in firmware**: Yes (linked).

### RISC-V headers

The University of California's headers for RISC-V processors (`riscv/csr.h` and `riscv/encoding.h`), as ESP-IDF includes them.

- **Used for**: Reading and writing the registers of the X4's, the X3's, and the E-Ink 4 Plus's processors.
- **License**: BSD-3-Clause, as the headers state it.
  Copyright (c) 2010-2017 The Regents of the University of California; Copyright (c) 2018-2019 The libfemto authors.
- **How it is obtained**: With ESP-IDF, in its `riscv` component; not in this repository.
- **Shipped in firmware**: Yes (linked, as the code that the headers define), in the firmwares of those devices.

### Xtensa support code

Tensilica's and Cadence's code for Xtensa processors, as ESP-IDF includes it.
It consists of the processor's hardware layer (`libxt_hal.a`), its headers, the code that enters an interrupt and switches tasks, and the patch for `longjmp`, which FreeType calls.

- **Used for**: Running ESP-IDF on the ESP32-S3 of the T5, the PaperS3, the Eegoread A4, and the Metalio E-Ink 4.
- **License**: MIT, as the sources' headers state it.
  Copyright (c) 1998-2021 Tensilica Inc.; Copyright (c) 1999-2021 Cadence Design Systems, Inc.
- **How it is obtained**: With ESP-IDF, in its `xtensa`, `freertos`, and `esp_rom` components.
- **Shipped in firmware**: Yes (linked), in the firmwares of those devices.

### GCC's runtime libraries

libstdc++ and GCC's own headers, from [GCC](https://gcc.gnu.org) 15.2.0 as Espressif builds it.

- **Used for**: The C++ library.
- **License**: GPL-3.0-or-later with the GCC Runtime Library Exception 3.1, which allows a program that GCC compiled to contain these libraries and to be distributed under any terms.
  Copyright the Free Software Foundation, Inc.
  Parts of libstdc++ are also Copyright (c) 1994 Hewlett-Packard Company and Copyright (c) 1996 Silicon Graphics Computer Systems, Inc., and their notice must go with every copy.
- **How it is obtained**: With ESP-IDF's toolchains; not in this repository.
- **Shipped in firmware**: Yes (linked).

### picolibc

[picolibc](https://github.com/picolibc/picolibc) 1.8.10, a C library made from newlib and AVR Libc, from ESP-IDF's toolchains, and the string functions that ESP-IDF took from newlib (`esp_libc`).

- **Used for**: The C library.
- **License**: BSD licenses and similar ones, which differ from file to file: `COPYING.picolibc` lists the terms of each file, and `COPYING.NEWLIB` holds newlib's.
  Copyright Keith Packard, Red Hat, Inc., SiFive Inc. and others.
  Those lists also name files under the GPL and the AGPL.
  Those files are picolibc's own tests and scripts, and are not part of the library.
- **How it is obtained**: With ESP-IDF and its toolchains; not in this repository.
- **Shipped in firmware**: Yes (linked).

### Expat

[Expat](https://libexpat.github.io) 2.11.0.

- **Used for**: The XML parser (`epub/xml.h`), which reads the files that describe an EPUB, and the EPUB's chapters.
- **License**: MIT.
  Copyright (c) 1998-2000 Thai Open Source Software Center Ltd and Clark Cooper; Copyright (c) 2001-2025 Expat maintainers.
- **How it is obtained**: CMake downloads it from expat's releases on GitHub at configure time, and checks it against the SHA-256 in `third_party/expat/CMakeLists.txt`.
  The build compiles it unmodified, with Biblionaut's settings (`third_party/expat/expat_config.h`), and without the compiler's strict-aliasing assumptions, as expat's maintainers recommend.
  Not in this repository.
- **Shipped in firmware**: Yes (linked), in a firmware that reads XML.
  Its license requires the notice in every copy, so the notice must go with a firmware that is distributed.

### TeX's hyphenation patterns for American English

[TeX's hyphenation patterns for American English](https://github.com/hyphenation/tex-hyphen) (`hyph-en-us`, from the hyph-utf8 package at commit `29e003ea`, tagged CTAN-2024.12.31): Gerard D.C. Kuiken's patterns, which include Donald E. Knuth's from `hyphen.tex`.

- **Used for**: Finding where an English word may be hyphenated.
  During the build, `bn-hyphen` packs the patterns into the table that `layout/hyphenator.h` reads.
  The table names its language as `en-US`, and the build compiles it in as a built-in table (`hyphenation/built_in.h`).
- **License**: The file's own notice, read from the header of `hyph-en-us.tex` at that commit: "Copyright (C) 1990, 2004, 2005 Gerard D.C. Kuiken.
  Copying and distribution of this file, with or without modification, are permitted in any medium without royalty provided the copyright notice and this notice are preserved."
  Knuth's patterns are the first 4,447 of the file's 4,938 patterns, unchanged.
  They are under the notice of `hyphen.tex`, which has no copyright line.
  That notice allows changes, so long as the result is not called `hyphen.tex`.
- **How it is obtained**: At configure time, CMake downloads the package's plain-text files of the patterns (`hyph-en-us.pat.txt`) and the exceptions (`hyph-en-us.hyp.txt`).
  The exceptions are words written out with their hyphenation points.
  It checks each file against the SHA-256 in `third_party/hyph-en-us/CMakeLists.txt`.
  Not in this repository.
- **Shipped in firmware**: Yes (as the table), in a firmware that uses it: one built with the layout check, the pages check, or the book viewer.
  Every firmware for reading books includes the book viewer.
  The build compiles the copyright line and the notice into the same library as the table.

### The Unicode Character Database

[The Unicode Character Database](https://www.unicode.org/ucd/), version 17.0.0: each character's general category, canonical combining class, canonical decomposition, and case mappings, and the list of characters that are excluded from composition.

- **Used for**: Composing a letter with the combining marks that follow it, when the importer imports a book's text (`epub/mark_composer.h`).
  The line placer (`layout/line_placer.h`) also uses a mark's class, to position a mark that the composer did not combine with its letter.
  During the build, `third_party/unicode/composition.cmake` extracts from `UnicodeData.txt` each character's class, each combining mark, and each pair of characters that composes, except the pairs whose composite `CompositionExclusions.txt` names.
  `third_party/unicode/composition.cpp` then packs them into the tables that it compiles in.
  The tests check the composer against Unicode's own normalization test, `NormalizationTest.txt`.
  The importer also uses the combining marks, to keep a letter and its marks together in a drop cap and in a long paragraph (`epub/chapter_import.h`).
  It also uses the data to apply CSS `text-transform` to a book's text (`epub/text_caser.h`).
  During the build, `third_party/unicode/case.cmake` extracts from `UnicodeData.txt` each character's simple case mappings, and from `SpecialCasing.txt` the mappings to more than one character that apply in every language.
  `third_party/unicode/case.cpp` then packs them into the tables that it compiles in, and the tests check the tables against both files.
- **License**: The Unicode License v3, read from <https://www.unicode.org/license.txt>: Copyright © 1991-2026 Unicode, Inc.
  It lets the data files be used, copied, modified, and distributed, so long as the copyright and permission notice go with every copy or are in the documentation that goes with it.
- **How it is obtained**: At configure time, CMake downloads `UnicodeData.txt`, `CompositionExclusions.txt`, and `SpecialCasing.txt` from `https://www.unicode.org/Public/17.0.0/ucd/`.
  For a build with tests, it also downloads `NormalizationTest.txt`.
  It checks each file against the SHA-256 in `third_party/unicode/CMakeLists.txt`.
  Not in this repository.
- **Shipped in firmware**: Yes (as the tables), in a firmware that imports books or draws lines of text, such as one built with the book viewer or the import check.
  Its license requires the notice with every copy, or in the documentation that goes with it, so the notice must go with a firmware that is distributed.

### The Unicode Common Locale Data Repository

[The Unicode Common Locale Data Repository](https://cldr.unicode.org) (CLDR), release 49 (`cldr-common-49.zip`).
The quotation marks come from the `delimiters` in the file of each language, and of `zh_Hant`, `pt_PT`, `fr_CA`, and `fr_CH`, in `common/main`.
The regions that use the marks of `zh_Hant` come from `likelySubtags` in `common/supplemental`, and the regions that use the marks of `pt_PT` come from `parentLocales` there.

- **Used for**: The quotation marks that the importer writes for a quotation (`q`) in each language (`epub/quote_marks.h`).
  The table has the 103 languages whose marks differ from CLDR's default marks (its root locale), which English uses.
  It also has the separate marks of Chinese in the traditional script, and of Portuguese and French in certain regions.
  If CLDR gives a language no marks, the table has the marks of the parent that CLDR names for that language.
  The table uses only the values that CLDR has approved or that a contributor confirmed, as ICU reads them.
  The tests' independent implementation uses the same values (`tests/e2e/reference/styles.py`).
- **License**: The Unicode License v3, read from the `LICENSE` file of `cldr-common-49.zip`: Copyright © 2001–2026 Unicode, Inc.
  It lets the data files be used, copied, modified, and distributed, so long as the copyright and permission notice go with every copy or are in the documentation that goes with it.
  The same file reserves the text of the LDML specification (Unicode Technical Standard #35), which nothing here uses.
- **How it is obtained**: Nothing is downloaded.
  The marks are in this project's own table in `epub/src/quote_marks.cpp`, and in the test.
- **Shipped in firmware**: Yes (as the table), in a firmware that imports books: one built with the book viewer or the import check.
  Its license requires the notice with every copy, or in the documentation that goes with it, so the notice must go with a firmware that is distributed.

### GoogleTest

[GoogleTest](https://github.com/google/googletest) 1.18.0.

- **Used for**: Host unit tests.
- **License**: BSD-3-Clause.
- **How it is obtained**: CMake downloads it from GoogleTest's releases on GitHub when it configures the tests, and checks it against the SHA-256 in `tests/CMakeLists.txt`.
  Not in this repository.
- **Shipped in firmware**: No.

### HarfBuzz

[HarfBuzz](https://github.com/harfbuzz/harfbuzz) 13.0.1.

- **Used for**: OpenType glyph substitution and positioning in the book viewer and the multilingual shaping check.
- **License**: Old MIT License, in `COPYING`.
- **How it is obtained**: CMake downloads the release, and checks it against the SHA-256 in `third_party/shaping.cmake`.
- **Shipped in firmware**: Yes (linked in the ordinary book viewer and the standalone shaping check).

### SheenBidi

[SheenBidi](https://github.com/Tehreer/SheenBidi) 2.9.0.

- **Used for**: Unicode bidirectional ordering and script boundaries in the book viewer and the multilingual shaping check.
- **License**: Apache License 2.0, in `LICENSE`.
- **How it is obtained**: CMake downloads the release, and checks it against the SHA-256 in `third_party/shaping.cmake`.
- **Shipped in firmware**: Yes (linked in the ordinary book viewer and the standalone shaping check).

### FreeType

[FreeType](https://freetype.org) 2.15.0.

- **Used for**: Rendering the glyphs of font files for `bn-font` (`tools/font`), the program that makes the fonts image on the build computer.
  The book viewer and the [render checks](docs/render-check.md) draw with it on a device.
- **License**: The FreeType License (`docs/FTL.TXT`), which this project chose of the two licenses that FreeType's `LICENSE.TXT` offers: BSD-like, with a clause that a product's documentation credits the FreeType Project.
  Copyright 1996-2002, 2006 by David Turner, Robert Wilhelm, and Werner Lemberg.
- **How it is obtained**: CMake downloads it from FreeType's own releases when it configures a host build, and checks it against the SHA-256 in `third_party/freetype/version.cmake`.
  FreeType's own CMake files build it as a static library, without any of the other libraries that it can use.
  Not in this repository.
- **Shipped in firmware**: Yes (linked in the book viewer and render checks).
  A fonts image contains glyphs that FreeType rendered, and none of FreeType's code.
  `third_party/freetype/device.cmake` compiles FreeType for the device from the same download.
  Anyone who distributes firmware linked with FreeType must credit the FreeType Project in its documentation.
  If `bn-font` itself is ever distributed as a program, its documentation must say that it uses FreeType.

### Courier Prime

[Courier Prime](https://quoteunquoteapps.com/courierprime) 3.018, at commit `7fd585a2` of [quoteunquoteapps/CourierPrime](https://github.com/quoteunquoteapps/CourierPrime): the regular and the bold.

- **Used for**: The monospace face of the presets (`tools/font/presets/mono-courier-prime.preset`), unless the build requests the monospace face of a preset's own family.
  The host tests also use it as real input for the font builder (`tests/unit/tools/font_tool_test.cpp`, `tests/e2e/font_tool.py`, `tests/e2e/book_viewer.py`).
- **License**: SIL Open Font License 1.1, read from `OFL.txt` at that commit and from the font files themselves.
  Copyright 2015 The Courier Prime Project Authors.
  No reserved font name.
- **How it is obtained**: For the tests, CMake downloads it at configure time, and checks each file against the SHA-256 in `third_party/courier-prime/CMakeLists.txt`.
  For a fonts image, CMake downloads it from the typeface's repository on GitHub when you build the `raster-fonts` target with that preset, and checks each file against the SHA-256 in `third_party/fonts/CMakeLists.txt`.
  Not in this repository.
- **Shipped in firmware**: In a fonts image made with that preset, as images of its glyphs and their metrics, and so in any firmware distributed with that image: see Fonts in a firmware, below.

### Noto

[Noto Serif, Noto Sans](https://notofonts.github.io) 2.015, and Noto Sans Mono 2.014, at commit `d14cc173` of [notofonts/notofonts.github.io](https://github.com/notofonts/notofonts.github.io).
The build uses the unhinted TrueType files: four styles of the serif and the sans, and two of the monospace.
From the same commit, it uses the regular style of Noto Sans Math 3.000, Noto Sans Symbols 2.003, and Noto Sans Symbols 2 2.008.

- **Used for**: The default preset of a raster fonts image (`tools/font/presets/noto.preset`), and its own monospace face (`mono-noto.preset`).
  The reader's fonts partition also includes Noto Sans Hebrew 3.001, Noto Naskh Arabic 2.021, and thirteen further Noto Sans script fonts from the same commit, for shaped interface labels and as a fallback for reading.
  `tools/font/notices.cmake` and the generated `fonts-notices.txt` have the full list and the individual copyright notices.
  The optional font file on the SD card comes from [Noto Sans CJK JP 2.004](https://github.com/notofonts/noto-cjk/tree/Sans2.004/Sans), © 2014–2021 Adobe, under the [SIL Open Font License 1.1](https://github.com/notofonts/noto-cjk/blob/Sans2.004/Sans/LICENSE) with reserved font name “Source”.
  The script `tools/font/cjk.py`, which no firmware build runs, checks the hash of its input and makes static subsets for horizontal text.
  Noto Sans is the fallback face of the other presets, and Noto Sans Math, Noto Sans Symbols, and Noto Sans Symbols 2 are the fallback for symbols in every preset (`symbols.preset`).
  The host tests use Noto Serif Italic and Noto Sans Regular as real fonts, to check how the font builder reads kerning, ligatures, and small capitals (`tests/e2e/font_kerning.py`, `font_ligatures.py`, `font_small_capitals.py`).
  The unit tests also use Noto Sans Regular, with Courier Prime, to test a fallback drawn from two files (`tests/unit/tools/font_tool_test.cpp`).
- **License**: SIL Open Font License 1.1, read from `fonts/LICENSE` at that commit and from the font files themselves.
  Copyright 2022 The Noto Project Authors.
  Noto Sans Hebrew names the same authors with the year 2024, and Noto Sans Bengali with the year 2025.
  Noto Sans Math's file states Copyright 2022 Google LLC.
  No reserved font name.
- **How it is obtained**: CMake downloads the files from the typeface's repository on GitHub, and checks each file against the SHA-256 in `third_party/fonts/CMakeLists.txt`.
  The `fonts` target and the reader tests use the complete Noto set.
  Not in this repository.
- **Shipped in firmware**: In a fonts image made with that preset, or with another of the build's presets that falls back to it, as images of its glyphs and their metrics, and so in any firmware distributed with that image: see Fonts in a firmware, below.

By default, the reader's fonts partition also contains the original Noto Serif, Noto Sans, Noto Sans Mono, and symbol files with their measurement plans, and the original script font files.

### Barlow

[Barlow](https://github.com/google/fonts/tree/6d63f9ffb47704699f74fed2aa77f378bd908081/ofl/barlow) Regular, Bold, and Italic at commit `6d63f9ff` of Google Fonts.

- The `fonts` target rasterizes the three styles for the interface and includes the license in `builtin/fonts-notices.txt`.
  The host partition test uses Regular.
- **License** is the SIL Open Font License 1.1 from `ofl/barlow/OFL.txt` at that commit.
  Copyright 2017 The Barlow Project Authors (https://github.com/jpt/barlow).
- CMake downloads the files when a target needs them, and checks each against the SHA-256 in `third_party/fonts/CMakeLists.txt`.
  For this typeface, the partition contains only glyph bitmaps and metrics.

### IBM Plex

[IBM Plex](https://github.com/IBM/plex) Serif and Sans 3.006 and Mono 2.005, at commit `ba3013d7` of that repository: four styles of the serif and the sans and two of the monospace.

- **Used for**: The `plex` preset (`tools/font/presets/plex.preset`, `mono-plex.preset`).
- **License**: SIL Open Font License 1.1, read from `LICENSE.txt` at that commit and from the font files themselves.
  Copyright © 2017 IBM Corp. with Reserved Font Name "Plex".
- **How it is obtained**: CMake downloads the files from the typeface's repository on GitHub when you build the `raster-fonts` target with that preset, and checks each file against the SHA-256 in `third_party/fonts/CMakeLists.txt`.
  Not in this repository.
- **Shipped in firmware**: In a fonts image made with that preset, as images of its glyphs and their metrics, and so in any firmware distributed with that image: see Fonts in a firmware, below.

### Source Serif, Sans, and Code Pro

[Source Serif 4](https://github.com/adobe-fonts/source-serif) 4.005 (commit `80d3f889`), [Source Sans 3](https://github.com/adobe-fonts/source-sans) 3.052 (commit `87b37a2d`), and [Source Code Pro](https://github.com/adobe-fonts/source-code-pro) 2.042 (commit `803b7e23`), each from its repository's `release` branch: four styles of the serif and the sans and two of the monospace.

- **Used for**: The `source` preset (`tools/font/presets/source.preset`, `mono-source.preset`).
- **License**: SIL Open Font License 1.1, read from each repository's `LICENSE.md` at that commit and from the font files themselves.
  Copyright Adobe (http://www.adobe.com/): 2014 - 2023 for the serif, 2010-2024 for the sans, and 2023 for the monospace, each with Reserved Font Name 'Source'.
  Source is a trademark of Adobe.
- **How it is obtained**: CMake downloads the files from the typeface's repository on GitHub when you build the `raster-fonts` target with that preset, and checks each file against the SHA-256 in `third_party/fonts/CMakeLists.txt`.
  Not in this repository.
- **Shipped in firmware**: In a fonts image made with that preset, as images of its glyphs and their metrics, and so in any firmware distributed with that image: see Fonts in a firmware, below.

### SDL

[SDL](https://libsdl.org) 3.4.22.

- **Used for**: The desktop application's window (`hw/desktop/panel_window_sdl.cpp`), in a build configured with `BN_DESKTOP_WINDOW`.
- **License**: zlib license.
  Copyright (C) 1997-2026 Sam Lantinga.
- **How it is obtained**: CMake downloads it from SDL's releases on GitHub when it configures such a build, and checks it against the SHA-256 in `third_party/sdl/CMakeLists.txt`.
  SDL's own CMake files build it as a static library that contains only what a window needs.
  Not in this repository.
- **Shipped in firmware**: No.

### zlib

[zlib](https://zlib.net/).

- **Used for**: Only on the build computer.
  `bn-font sizes` (`tools/font`) uses it to report how much space the glyph bitmaps of a fonts image would occupy if they were compressed.
  The unit tests and the inflater's fuzz target compare the output of Biblionaut's own inflater with zlib's.
  The tests also make their ZIP files and the PNG reader's test pictures with it.
  The PNG reader's fuzz target uses it to decode each picture a second way.
- **License**: zlib license, read from `LICENSE` in the 1.4 release: Copyright (C) 1995-2026 Jean-loup Gailly and Mark Adler.
  It requires that the origin of zlib not be misrepresented, that changed copies be marked as such, and that the notice stay with the source.
  It requires nothing of a program built with it.
- **How it is obtained**: The build computer's own copy, of any version: macOS includes zlib (1.2.12 in the SDK of macOS 27), and Linux has it in the `zlib1g-dev` package (1.3.1 on Ubuntu 26.04).
  Windows does not include zlib, so a Windows build with the tests or `bn-font` downloads 1.4 from zlib's releases on GitHub at configure time.
  CMake checks it against the SHA-256 in `third_party/zlib/CMakeLists.txt`, and the build compiles it unmodified.
  Not in this repository.
- **Shipped in firmware**: No.

### ccache

[ccache](https://ccache.dev/) caches C and C++ compilations on the build computer.
CI installs 4.14.4 on Windows and checks the archive against the SHA-256 in `.github/workflows/ci.yml`.
Elsewhere, the build uses the installed copy if there is one.
The [license](https://github.com/ccache/ccache/blob/v4.14.4/LICENSE.adoc) is GPL-3.0-or-later.
The tool runs during the build and ships in neither the desktop application nor the firmware.

### libFuzzer

[libFuzzer](https://llvm.org/docs/LibFuzzer.html), part of LLVM.

- **Used for**: The fuzzing engine: `tools/fuzz.py` links the fuzz targets (`tests/fuzz`) with it to search for inputs that make the code under test misbehave.
  No other build links it.
- **License**: Apache-2.0 with LLVM Exceptions.
- **How it is obtained**: The computer's own LLVM, of the major version in `tools/llvm-version`, which the format and tidy checks also need.
  Not in this repository.
- **Shipped in firmware**: No.

### OpenX4 E-Paper Community SDK, for the X4

[OpenX4 E-Paper Community SDK](https://github.com/open-x4-epaper/community-sdk).

- **Used for**: The SDK's findings about the X4.
  For the panel: the initialization sequence and its values, the refresh commands that the panel accepts, and the waveform and drive voltages of the gray pass (the SDK's own gray table, not the tables that it says came from the maker's firmware).
  For the buttons: their pins, and the voltage that each button produces.
  For the battery: the pin of its voltage, and the fact that two resistors halve the voltage at that pin.
- **License**: MIT.
- **How it is obtained**: Nothing is downloaded or copied.
  The values are in `hw/x4/display.cpp`, `hw/parts/ssd1677.cpp` (the gray table), `hw/xteink/input.cpp`, and `hw/x4/power.cpp`, which are otherwise this project's own code.
- **Shipped in firmware**: Yes (as the gray table and those values).

### OpenX4 E-Paper Community SDK, for the X3

[OpenX4 E-Paper Community SDK](https://github.com/open-x4-epaper/community-sdk), as CrossPoint includes it (its `open-x4-sdk`, `libs/display/EInkDisplay/src/EInkDisplay.cpp`).
CrossPoint is other reader firmware for the X4 and the X3.

- **Used for**: The SDK's findings about the X3's panel: the initialization sequence and its values, and the waveform tables of the full, half, and fast refreshes and of the gray pass.
  The SDK states the source of each table.
  The tables of the full and half refreshes came from Xteink's own firmware for the X3 (V5.6.21).
  Those of the fast refresh came from [papyrix-reader](https://github.com/bigbag/papyrix-reader), and the SDK's community wrote those of the gray pass.
  Like CrossPoint, Biblionaut uses the tables that came from the maker's firmware.
  This entry and `hw/x3/waveforms.h` record their source.
- **License**: MIT.
  Copyright (c) 2025 Open X4 E-Paper Contributors.
  The fast refresh's tables came from papyrix-reader, which Pavel Liashkov built from CrossPoint.
  CrossPoint's copy of the SDK added them on 19 May 2026 (commit `4d93e09`), when papyrix-reader used the MIT License with CrossPoint's notice: Copyright (c) 2025 Dave Allie.
  The papyrix-reader project changed its license on 20 December 2026, so check the new terms before you use newer code from it.
- **How it is obtained**: Nothing is downloaded or copied.
  A script extracted the tables from the SDK's source into `hw/x3/waveforms.h`; nobody retyped them.
  The initialization sequence is in `hw/x3/display.cpp`, which is otherwise this project's own code.
- **Shipped in firmware**: Yes (as those tables and values).

### FreeInk SDK

[FreeInk SDK](https://github.com/Free-Ink/freeink-sdk).

- **Used for**: Two facts about driving the X3's panel.
  First, a driver can apply the gray pass's tables to different pixels than the SDK does, so that the planes are marked as `core/display.h` defines them.
  FreeInk's own gray pass does this.
  Second, a command to switch on the drive voltages produces no BUSY period if they are already on.
- **License**: MIT.
  Copyright (c) 2026 FreeInk.
- **How it is obtained**: Nothing is downloaded or copied.
  The method is in `hw/x3/display.cpp`, which is this project's own code.
- **Shipped in firmware**: Yes (as that method).

### CrossPoint, for telling an X3 from an X4

[CrossPoint](https://github.com/crosspoint-reader/crosspoint-reader).

- **Used for**: Distinguishing an X3 from an X4.
  CrossPoint shows that the X3 has a fuel gauge, a clock, and a motion sensor on I2C (GPIO 20 and 0), their addresses, the register to read from each, and the values that identify the chip.
  It also shows that two probes must each find two of the three chips.
- **License**: MIT.
  Copyright (c) 2025 Dave Allie; since September 2026, Copyright (c) 2025 CrossPoint Reader organization.
- **How it is obtained**: Nothing is downloaded or copied.
  The method is in `hw/xteink/board.cpp`, which is this project's own code.
- **Shipped in firmware**: Yes (as that method).

### CrossPoint, for the X4's power

[CrossPoint](https://github.com/crosspoint-reader/crosspoint-reader), reader firmware for the same devices.

- **Used for**: The X4's power pins: one reads high while USB power is present, and another keeps the battery connected while it is high.
  The source also shows how to switch the device off: pull the second pin low, hold it low, and enter deep sleep with the Power button set to wake the device.
- **License**: MIT.
  Copyright (c) 2025 Dave Allie; since September 2026, Copyright (c) 2025 CrossPoint Reader organization.
- **How it is obtained**: Nothing is downloaded or copied.
  The two pins and that sequence are in `hw/x4/power.cpp`, which is otherwise this project's own code.
- **Shipped in firmware**: Yes (as those values and that method).

### LilyGo's T5 S3 Pro repository, for the T5's wiring

[LilyGo's T5 S3 Pro repository](https://github.com/Xinyuan-LilyGO/T5S3-4.7-e-paper-PRO): its pin map (`docs/pinmap.md`) and the schematic of board H752-01.

- **Used for**: The pins and I2C addresses of the T5's parts: the card's SPI bus, BOOT, the I2C bus and the addresses on it, the PCA9535's lines (the panel's OE and MODE, the user key, the TPS65185's PWRUP, VCOM_CTRL, WAKEUP, PWR_GOOD, and INT, the radio's rail), the panel's bus, and the front light's enable on GPIO 11, dimmed by a PWM at or below about 1 kHz.
- **License**: The repository states no license.
  This project takes only the board's wiring from it.
- **How it is obtained**: Nothing is downloaded or copied.
  The pins and addresses are in `hw/t5`, which is this project's own code.
- **Shipped in firmware**: Yes (as those values).

### epdiy, for driving the T5's panel

[epdiy](https://github.com/vroland/epdiy), as LilyGo's repository above includes it for the T5 (`lib/epdiy`: the board `src/board/epd_board_v7.c`, the S3's output `src/output_lcd/lcd_driver.c`, and `src/waveforms/epdiy_ED047TC1.h`).

- **Used for**: Driving the T5's panel.
  To power the panel, epdiy raises the expander's lines in a fixed order to start the TPS65185, and then polls that chip's power-good register until every rail is good (0xFA).
  Its code for the board sets VCOM to 1600 mV.
  In each frame, a two-bit code drives a pixel: 01 toward black, 10 toward white, and 00 not at all.
  A byte holds four pixels.
  In epdiy's code, the first pixel is in the lowest bits, but on the T5 that order turns a line one pixel wide into dots.
  The signals of a frame have this order: STV low at a rising edge of CKV starts the gate driver, epdiy shifts in each row while the panel drives the previous row, and LE latches each row before that row's own clock.
  One more latch follows the last row, and STH is low while epdiy shifts in a row.
  For the ED047TC1, epdiy's two-level mode is five frames of 100 us per row.
  [First light](docs/t5.md#first-light), the T5's panel test, started from that mode to choose its own frame counts.
- **License**: LGPL-3.0.
- **How it is obtained**: Nothing is downloaded or copied.
  The method and those values are in `hw/parts/tps65185.cpp`, `hw/s3panel/panel_bus.cpp`, `hw/t5/first_light.cpp`, `hw/include/hw/drive_codes.h`, and `hw/panel/frame_clock.cpp`, which are this project's own code.
- **Shipped in firmware**: Yes (as that method and those values), in a firmware built for the T5's first light.

### M5GFX, for driving the T5's and the PaperS3's panels

[M5GFX](https://github.com/m5stack/M5GFX).

- **Used for**: Driving the ED047TC1 on an ESP32-S3, as M5GFX's `Bus_EPD` does.
  `Bus_EPD` uses the LCD unit's i80 bus, with the source driver's start line (STH) as the bus's select line.
  It orders LE and CKV around the bus's transfer for each row.
  It begins a frame with STV low over one rising edge of CKV, and three more rising edges before the first row.
  From ESP-IDF 5.4, it makes the data pins outputs before it creates the bus.
  It puts a byte's first pixel in the byte's top two bits, and [first light](docs/t5.md#first-light) showed that this order is correct on the T5.
  M5GFX's data for the PaperS3 (`src/board_detect/m5/generated/esp32s3_board_data.hpp`) and `Bus_EPD` also give the PaperS3's panel pins, and the order and timing of the panel's two power pins.
  M5GFX switches GPIO45 on 100 us before GPIO46, and switches GPIO46 off 10 us before GPIO45.
- **License**: MIT.
  Copyright (c) 2021 M5Stack.
- **How it is obtained**: Nothing is downloaded or copied.
  The method and those values are in `hw/s3panel/panel_bus.cpp`, `hw/panel/frame_clock.cpp`, `hw/include/hw/drive_codes.h`, `hw/t5/first_light.cpp`, and `hw/papers3/panel.cpp`, which are this project's own code.
- **Shipped in firmware**: Yes (as that method and those values), in the T5's and the PaperS3's firmwares that drive their panels.

### T5S3-Reader, for driving the T5's panel

[T5S3-Reader](https://github.com/ShallowGreen123/T5S3-Reader), a version of CrossPoint for the T5.

- **Used for**: Driving this board's panel, as T5S3-Reader does with M5GFX.
  It puts the bus's data-or-command line on GPIO 46, which is the radio socket's select line.
  It sends eight bytes that drive nothing after each row.
  It runs the source driver's clock at 16 MHz.
  It writes ENABLE `0x3F` after PWRUP.
- **License**: MIT.
  Its license file carries CrossPoint's notice: Copyright (c) 2025 Dave Allie.
  ShallowGreen123, who owns the repository, and its other contributors wrote the T5 code.
- **How it is obtained**: Nothing is downloaded or copied.
  The values are in `hw/t5/panel_bus.h`, `hw/s3panel/panel_bus.h`, `hw/parts/tps65185.cpp`, and `hw/t5/first_light.cpp`, which are this project's own code.
- **Shipped in firmware**: Yes (as those values), in a firmware built for the T5's first light.

### M5Stack's PaperS3 documentation, for the PaperS3's wiring

[M5Stack's page for the PaperS3](https://docs.m5stack.com/en/core/PaperS3): its schematic, `sch_papers3_V1.0`, and its pin map.

- **Used for**: The pins and I2C addresses of the PaperS3's parts: the I2C bus on GPIO 41 and 42, with the clock, the motion sensor, and the touch controller on it; the card's SPI bus; the battery's divider on GPIO3, USB_DET on GPIO5, and the pin map's level of 200 mV above which USB power counts as present; the charger's status on GPIO4; the panel's bus; and the panel's two power pins, GPIO45 and GPIO46.
- **License**: The documentation states no license.
  This project takes only the board's wiring from it.
- **How it is obtained**: Nothing is downloaded or copied.
  The pins and addresses are in `hw/papers3`, which is this project's own code.
- **Shipped in firmware**: Yes (as those values).

### M5Unified, for switching the PaperS3 off

[M5Stack's M5Unified](https://github.com/m5stack/M5Unified/tree/fb20bf98cf73416bf15e004cd4b2237972900f7d), the power pin table in `src/M5Unified.inl` and the shutdown sequence in `src/utility/Power_Class.inl`.

- **Used for**: The PMS150G power-off signal on GPIO44, five pulses of 50 ms low and 50 ms high.
- **License**: MIT.
  Copyright (c) 2021 M5Stack.
- **How it is obtained**: The firmware uses only the pin number and signal timing.
  The code in `hw/papers3/power.cpp` is this project's own.
- **Shipped in firmware**: Yes, as those values.

### GSLX680 lab, for Eegoread touch

[Chromanaut's independent controller program v0.2.1](https://github.com/chromanaut/gslx680-lab/releases/tag/v0.2.1) (commit `69df48e`) uses the same [MIT license](LICENSE) and copyright as Biblionaut.
The Eegoread build verifies the pinned source archive and assembles `firmware/combined.s` with LLVM (`app/firmware/gslx680.cmake`).
Biblionaut packs the instructions into 22 pages and verifies their hash against the program tested in the lab.
Only the packed controller program ships in the Eegoread application.

### FreeInk, for the Eegoread A4's wiring and its panel

[FreeInk SDK](https://github.com/Free-Ink/freeink-sdk), its notes on the A4 (`docs/eego-a4-support.md`), its profile of the board (`libs/hardware/BoardConfig/include/BoardConfig.h`), and its driver for the A4's panel (`libs/display/FreeInkDisplay/src/driver/Uc8279cA4Driver.cpp` and `libs/display/FreeInkDisplay/src/lut/Uc8279cA4Luts.h`), as of commit `7216585` (17 December 2026).

- **Used for**: The wiring of the A4 and the A4 Lite: the I2C bus on GPIO 1 and 2 and the addresses on it; the keys on GPIO 5, 7, and 8, and the level of each while it is pressed; the card's SPI bus; GPIO4, which keeps the board's power on; the function of GPIO6 on each kind of unit; the charger's status on GPIO11; the light driver's enable on GPIO12; and, on units without a gauge, the battery's voltage on GPIO10 through a divider of 1.559.
  The maker's own firmware (V1.1.7) logs some of these as it starts on an A4 and on an A4 Lite, and those logs agree with the notes on each of these points.
  The logs also show the touch controller's interrupt on GPIO9.
  Driving the panel: its SPI bus and its 20 MHz clock; a reset held low for 10 ms, and the waits around it; the initialization sequence and its values, which FreeInk took from the maker's firmware; the partial window's commands and its last byte; the "VCOM and data interval" byte for each kind of refresh; and switching the drive voltages off before a reset.
  The waveform tables of the half and the fast refresh.
  FreeInk states that it took these tables from the maker's firmware V1.0.3.
  The maker's firmware V1.1.7, as read from an A4 Lite, contains the same tables, byte for byte.
  For the A4, as for the X3, this project uses the tables that came from the maker's firmware.
  The full refresh adds a group to the maker's half refresh.
  The fast refresh keeps the maker's drive directions and shortens both the drive time and the rest time.
  The gray pass's tables are this project's own, from measurements.
  This entry and `hw/eegoreada4/waveforms.h` record the source of each table.
- **License**: MIT.
  Copyright (c) 2026 FreeInk.
- **How it is obtained**: The build downloads or copies nothing.
  A script extracted the maker's tables from FreeInk's source into `hw/eegoreada4/waveforms.h`; nobody retyped them.
  The pins, addresses, values, and methods are in `hw/eegoreada4`, which is otherwise this project's own code.
- **Shipped in firmware**: Yes (as those tables, values, and methods), in the Eegoread A4's firmware.

### Metalio's firmware for the E-Ink 4 Plus, for its wiring and its panel

[Metalio-E-INK4-Plus](https://github.com/CloudZao/Metalio-E-INK4-Plus), the maker's own firmware for the board, as of commit `6ef40d7c` (11 December 2026).

- **Used for**: The wiring of the E-Ink 4 Plus, for the board's hardware version 1.4 (`main/boards/metalio-e-ink4-plus/config.h`): the I2C bus on GPIO 0 and 1 and the addresses on it; the TCA9555's lines (the TPS65185's VCOM_CTRL, PWRUP, WAKEUP, and PWR_GOOD, the keys, and the rest); the panel's pins; the BOOT key on GPIO61; the touch panel's drawn keys, reported at y 1600 and x 100, 200, and 300; and the card's pins.
  Driving the panel (`main/boards/common/display/epdiy/`): the E0470A14-AF's size, its 20 MHz clock, ten clocks after each row's data, VCOM at 1200 mV, the order in which it raises and lowers the expander's lines, XOE, and MODE, and XOE low at least 12 us before the rails go down.
  Reading the CX25601N charger's part and status registers (`main/boards/common/power/cx25601n/`).
  Preparing the board for standby (`main/boards/common/display/epdiy/panel/epd_board_adapter.c`, and `main/sysmgmt/power/policy/README.md`): while the chip sleeps, the expander's lines are outputs at a low level, and the panel's pins are held low.
  The battery's voltage at each tenth of its charge, which the maker measured at about 1,000 mA after a charge to 4.3 V (`config.h`, as of commit `8c3359f4`): the estimated battery models of the E-Ink 4 Plus and the E-Ink 4 are based on these values (`docs/battery-calibration.md`).
  The vibration motor's pulse at a touch, on the expander's P03 (`main/boards/common/haptics/vibration.cc`, and `BOARD_VIBRATION_FEEDBACK_PULSE_MS` in `config.h`): at its weakest, 35 ms of 50 Hz pulses at 70%.
  Driving the front light (`main/boards/common/display/frontlight.cc`, and `FL_COOL_PIN`, `FL_WARM_PIN`, and `BOARD_FRONTLIGHT_MAX_OUTPUT_PERCENT` in `config.h`): the cool color's YX6016N driver enabled from GPIO 6 and the warm one's from GPIO 7, each dimmed by a PWM at 20 kHz with a duty cycle of at most 10%, and the mix of the two colors by warmth.
- **License**: MIT.
  Copyright (c) 2025 Shenzhen Xinzhi Future Technology Co., Ltd. and the project's contributors.
- **How it is obtained**: Nothing is downloaded or copied.
  The pins, addresses, and values, and the method, are in `hw/metalio4plus`, which is this project's own code.
- **Shipped in firmware**: Yes (as those values and that method), in the E-Ink 4 Plus's firmware; the battery's values also in the E-Ink 4's.

### Metalio's firmware for the E-Ink 4, for its wiring and its panel

[Metalio-E-INK4](https://github.com/CloudZao/Metalio-E-INK4), the maker's own firmware for the board, as of commit `d12f481f` (13 October 2026).

- **Used for**: The wiring of the E-Ink 4 (`main/boards/metalio-e-ink-4/config.h`, `main/boards/common/bus/IOExpander.hpp`): the I2C bus on GPIO 41 and 42 and the addresses on it; the TCA9555's lines (the two rails, the amplifier, the USB socket's switch, the volume keys, the touch controller's reset, and the pulses that switch the board off); the power key on GPIO3 and BOOT on GPIO0; the vibration motor on GPIO44, and its pulse of 35 ms (`VIBRATION_MOTOR_PULSE_MS`); and the card's pins.
  The touch panel's reports (`config.h`, `main/boards/metalio-e-ink-4/display/metalio_touch.c`): in the page's reading orientation, 480 across and 800 down, with the three keys drawn below the page as the points (80, 900), (240, 900), and (400, 900), named Home, Next, and Previous.
  The controller's interrupt is on GPIO1, and holding its reset line low for 10 ms wakes the controller.
  Switching the board off (`main/boards/common/power_policy/power_hw.cc`): both rails kept on, and P13 high for 100 ms and low for 100 ms until the power goes.
  The registers of the CX25601N charger that it reads (`main/boards/common/power/cx25601n.cc`).
  Driving the panel (`main/boards/metalio-e-ink-4/display/esp_lcd_panel_ssd1677.c` and `esp_lcd_ssd1677_commands.h`): its SPI pins; the booster's soft-start values and the display options that the driver sends during initialization; and the border setting of a partial update.
  For every refresh, the driver sends the waveform with its gate voltage, source voltages, and VCOM.
  The waveform table of a full refresh, and the voltages of a full and a fast refresh (`main/display/LUT/epd_lut_fastupdate.h` and `epd_lut_partial.h`, the tables that the firmware builds).
  The time for which a fast refresh drives a pixel that changes: 13 frames at 50 frames a second (`epd_lut_partial.h`).
  The gray pass's voltages, which are also the X4's (`main/display/LUT/epd_lut_4gray.h`); its table is this project's own.
- **License**: MIT, as the repository's license file states.
  Copyright (c) 2026 CloudZao.
  The headers of the panel driver's files and of the two tables' files mark them Apache-2.0, and name no copyright holder.
- **How it is obtained**: Nothing is downloaded or copied.
  The pins, addresses, and values, and the method, are in `hw/metalio4`, which is this project's own code.
  The table of a full refresh is in `hw/metalio4/display.cpp`, and a script compared it, byte for byte, with the maker's file.
  The table of a fast refresh there is this project's own.
- **Shipped in firmware**: Yes (as those values, those tables, and that method), in the E-Ink 4's firmware.

### FreeInk, for the Metalio E-Ink 4's wiring

[FreeInk SDK](https://github.com/Free-Ink/freeink-sdk), its notes on the E-Ink 4 (`docs/metalio-eink4-support.md`), as of commit `dae6a49a` (20 December 2026).

- **Used for**: These facts, which the maker's firmware does not show.
  The expander is a TCA9555.
  The touch controller answers only while it is awake.
  A single pulse on P13 does not switch the board off.
  The panel's data-or-command and reset lines match the maker's code, but not the maker's list of pins.
- **License**: MIT.
  Copyright (c) 2026 FreeInk.
- **How it is obtained**: Nothing is downloaded or copied.
- **Shipped in firmware**: Yes (as those facts), in the E-Ink 4's firmware.

### FreeInk, for the batteries

[FreeInk SDK](https://github.com/Free-Ink/freeink-sdk), its battery monitor (`libs/hardware/BatteryMonitor/src/BatteryMonitor.cpp`), as of commit `4aee76c9` (24 December 2026).

- **Used for**: The voltage at rest of a battery that is charged to 4.2 V, at each tenth of its charge (`LIION_NOTCH_MV`).
  The estimated battery models of the X4, the X3, the PaperS3, and the Eegoread A4 are based on these values (`docs/battery-calibration.md`).
- **License**: MIT.
  Copyright (c) 2026 FreeInk.
- **How it is obtained**: Nothing is downloaded or copied.
  The values, changed as that document describes, are in each port's `power.cpp`, which is this project's own code.
- **Shipped in firmware**: Yes (as those values), in the firmware of those four devices.

## Methods, standards, and values taken from elsewhere

### Granlund and Montgomery's division by multiplication

Granlund and Montgomery's division by multiplication (Torbjörn Granlund and Peter L. Montgomery, *Division by Invariant Integers using Multiplication*, PLDI 1994, figure 4.1).

- **Used for**: Dividing every pixel of a row by the same number (`draw/divide.h`).
  The code computes a multiplier and two shifts once, and they produce the same quotient as division.
- **License**: A published method.
  No code was taken.
- **How it is obtained**: Nothing is downloaded or copied.
  `Divider` is this project's own code.
- **Shipped in firmware**: Yes (as that method).

### Crochemore and Perrin's two-way string matching

Crochemore and Perrin's two-way string matching (Maxime Crochemore and Dominique Perrin, *Two-way string-matching*, Journal of the ACM 38(3), 1991).

- **Used for**: Finding one text in another (`core/text_search.h`).
  The search splits the text that it looks for at a position that it computes once, and compares one part forward and the other backward, so its time is proportional to the length of the text that it searches.
- **License**: A published method.
  No code was taken.
- **How it is obtained**: Nothing is downloaded or copied.
  `ContainsText()` is this project's own code.
- **Shipped in firmware**: Yes (as that method).

### The JPEG standard

The JPEG standard (ITU-T Recommendation T.81, *Digital compression and coding of continuous-tone still images*, 1992).

- **Used for**: Reading a JPEG picture (`draw/jpeg.h`): its markers, Huffman codes, scans, and inverse transform.
  For the tests, `tests/support/jpeg_builder.h` and the encoder in `tests/e2e/jpeg_tool.py` write the tests' pictures with the tables of its Annex K (tables K.1 and K.2 of quantization, K.3 to K.6 of Huffman codes) and with the procedure in its section K.2 for making a table of codes for a picture.
- **License**: A published standard.
  No code was taken.
- **How it is obtained**: Nothing is downloaded or copied.
  The JPEG reader and the tests' encoders are this project's own code.
  The encoders contain the Annex K tables from the standard.
- **Shipped in firmware**: Yes (as that method).

### The HTML Standard

The HTML Standard (WHATWG, *HTML: Living Standard*), its section on rendering.

- **Used for**: The styles that `epub/style_stack.h` gives each kind of element if a book specifies none.
  They cover which elements are blocks and which are not displayed, the sizes and margins of headings, the 40 pixels by which a `blockquote` is indented and a list is padded, which elements are bold, italic, underlined, struck through, raised, lowered, or monospace, the one-pixel line around an `hr` (`border-style: inset; border-width: 1px`), and the quotes around a `q` (`q::before { content: open-quote }`, `q::after { content: close-quote }`).
  The tests' independent implementation uses the same values (`tests/e2e/reference/styles.py`).
- **License**: A published standard.
  Copyright © WHATWG (Apple, Google, Mozilla, Microsoft), under the Creative Commons Attribution 4.0 International License, and under the BSD 3-Clause License for portions that are incorporated into source code, as its section on intellectual property rights says.
  This project did not copy its style sheet.
- **How it is obtained**: Nothing is downloaded or copied.
  The values are in this project's own table in `epub/src/style_stack.cpp`, and in the test.
- **Shipped in firmware**: Yes (as those values).

### CSS Backgrounds and Borders Module Level 3

[CSS Backgrounds and Borders Module Level 3](https://www.w3.org/TR/css-backgrounds-3/) (W3C, the Candidate Recommendation Draft of 11 March 2024), its properties for borders.

- **Used for**: The pixel widths of the border-width keywords (`epub/css.h`): `thin`, `medium`, and `thick` are 1, 3, and 5 pixels.
  A line style or width that a `border` shorthand leaves out takes CSS's initial value: no line, and a medium width.
  The tests' independent parser uses the same values (`tests/e2e/reference/css.py`).
- **License**: A published standard.
  Copyright © 2024 World Wide Web Consortium; "W3C® liability, trademark and permissive document license rules apply", the license being the W3C Software and Document License at https://www.w3.org/copyright/software-license/, as the page says.
- **How it is obtained**: Nothing is downloaded or copied.
  The values are in `epub/src/css_declarations.cpp`, which is otherwise this project's own code, and in the test.
- **Shipped in firmware**: Yes (as those values).

### CSS Counter Styles Level 3

[CSS Counter Styles Level 3](https://www.w3.org/TR/css-counter-styles-3/) (W3C, the Candidate Recommendation Snapshot of 27 July 2021), its predefined counter styles.

- **Used for**: The text of the marker before a list item (`layout/list_marker.h`).
  The marker is the symbol of `disc`, `circle`, or `square`, or a number followed by a period.
  A number is written in decimal digits, in decimal digits padded to at least two, in letters by the alphabetic system, or in roman numerals by the additive system, from 1 to 3999.
  If a style cannot write a number, the marker has decimal digits.
  The tests' own independent implementations produce the same text (`tests/e2e/pages_tool.py`, `tests/fuzz/list_marker_fuzz.cpp`).
- **License**: A published standard.
  Copyright © 2021 W3C® (MIT, ERCIM, Keio, Beihang); "W3C liability, trademark and permissive document license rules apply", the license being W3C's at https://www.w3.org/Consortium/Legal/2015/copyright-software-and-document, as the page says.
- **How it is obtained**: Nothing is downloaded or copied.
  The values are in `layout/src/list_marker.cpp`, which is otherwise this project's own code, and in the tests.
- **Shipped in firmware**: Yes (as those values).

### The Adobe Glyph List

[The Adobe Glyph List](https://github.com/adobe-type-tools/agl-aglfn) (Adobe, `glyphlist.txt`, table version 2.0 of 20 September 2002), its names `Asmall` to `Zsmall`.

- **Used for**: The code points at which a fonts image stores a face's small capitals of a to z: U+F761 to U+F77A, where the list has small capitals A to Z (`tools/font/small_capitals.h`).
  The tests' own check uses the same code points (`tests/e2e/font_small_capitals.py`).
- **License**: BSD-3-Clause, as the file's header states.
  Copyright 2002-2019 Adobe.
- **How it is obtained**: Nothing is downloaded or copied.
  The first of the code points is in `tools/font/small_capitals.h`, which is otherwise this project's own code, and in the test.
- **Shipped in firmware**: Yes (as those code points, in a fonts image made with small capitals).

### Blink

[Blink](https://chromium.googlesource.com/chromium/src/+/main/third_party/blink/), Chromium's rendering engine: `InlineLayoutStateStack::ApplyBaselineShift()` in its `third_party/blink/renderer/core/layout/inline/inline_box_state.cc`.

- **Used for**: The distance by which `layout/face_setting.h` shifts raised or lowered text from the baseline: a third of the size plus a pixel above it, and a fifth of the size plus a pixel below it, as Blink shifts `vertical-align: super` and `sub`.
- **License**: BSD-3-Clause, as Chromium's `LICENSE` states; the file's header names that `LICENSE`.
  Copyright 2015 The Chromium Authors.
- **How it is obtained**: Nothing is downloaded or copied.
  The values are in `layout/src/face_setting.cpp`, which is otherwise this project's own code.
- **Shipped in firmware**: Yes (as those values).

### stb_image

[stb_image](https://github.com/nothings/stb) (Sean Barrett and others, version 2.34), its function `stbi__paeth()`.

- **Used for**: Reversing the Paeth filter of a PNG picture (`draw/src/png.cpp`).
  The method compares the smaller and the larger of two neighboring bytes with one number, and gives the same result as the three distances that the PNG specification compares.
- **License**: MIT or public domain, as its user chooses; the end of its file states both.
  Copyright (c) 2017 Sean Barrett.
  No code was taken.
- **How it is obtained**: Nothing is downloaded or copied.
  `Paeth()` is this project's own code.
- **Shipped in firmware**: Yes (as that method).

### The HTML 4.01 Specification's character entities

The HTML 4.01 Specification (W3C Recommendation, 24 December 1999), its section 24, *Character entity references in HTML 4*.

- **Used for**: The names with which a document can write a character, and the character that each name represents (`epub/src/html_entities.cpp`).
  The table has the 252 names of the specification's three sets (Latin-1, symbols, and markup and internationalization), and `apos`, which XHTML 1.0 adds.
  The tests' independent implementation takes them from Python's own list, `html.entities` (`tests/e2e/reference/chapter.py`).
- **License**: A published standard.
  Copyright © 1997-1999 W3C (MIT, INRIA, Keio).
  Its entity sets carry the notice of ISO 8879, the source of their names, which gives permission to copy them for use with conforming SGML systems and applications.
  This project takes only the names and the numbers of the characters, which are facts, and none of its text.
- **How it is obtained**: Nothing is downloaded or copied.
  The names and numbers are in this project's own table, generated once from Python's list of the same names.
- **Shipped in firmware**: Yes (as those names and numbers).

### ISO 639-2

ISO 639-2 (*Codes for the representation of names of languages, Part 2: Alpha-3 code*).
The Library of Congress, its registration authority, publishes a list of the codes, with the ISO 639-1 code of each language that has one (`https://www.loc.gov/standards/iso639-2/ISO-639-2_utf-8.txt`).

- **Used for**: Mapping a language's three-letter code, which some books use to name their language, to its two-letter code (`layout/src/chapter_hyphenators.cpp`).
  The table has all 203 codes in the list that have a two-letter equivalent, in both the bibliographic and the terminological forms.
- **License**: A published standard, whose list the Library of Congress publishes for anyone to read.
  This project takes only the codes, which are facts, and none of its text.
- **How it is obtained**: Nothing is downloaded or copied by the build.
  The codes are in this project's own table, generated once from the list.
- **Shipped in firmware**: Yes (as those codes).

### The Unicode Character Database

The Unicode Character Database, version 17.0.0: the property `Default_Ignorable_Code_Point` of its `DerivedCoreProperties.txt`.

- **Used for**: The characters that are never drawn (`FaceMeasure::Drawn()` in `layout/src/face_measure.cpp`): the 4,174 characters with that property, stored as 17 ranges of code points.
  The tests and the measure's fuzz target each have their own copy of the ranges.
- **License**: The Unicode License v3, which the file's header points to (`https://www.unicode.org/terms_of_use.html`). © 2025 Unicode, Inc.
  It lets the data be used and distributed, so long as its notice stays with the data or is in the documentation that goes with it.
  This project takes only the numbers of the characters, which are facts, and none of the file's text.
- **How it is obtained**: Nothing is downloaded or copied.
  The numbers are in this project's own table.
- **Shipped in firmware**: Yes (as those numbers).

### Liang's hyphenation method

Liang's hyphenation method (Franklin Mark Liang, *Word Hy-phen-a-tion by Com-put-er*, Stanford University, 1983), as TeX uses it.

- **Used for**: Finding the places at which a word may be hyphenated (`layout/hyphenator.h`).
  The hyphenator matches patterns against the word, and the largest number at each position decides.
- **License**: A published method.
  No code and no patterns were taken.
- **How it is obtained**: Nothing is downloaded or copied.
  The hyphenator, the format of its table, and `bn-hyphen` are this project's own code.
- **Shipped in firmware**: Yes (as that method).

### The Chicago Manual of Style

The Chicago Manual of Style (University of Chicago Press), its rule for breaking a URL or an e-mail address at the end of a line.

- **Used for**: The places at which `layout::ParagraphSetter` lets a line end inside an address (`docs/paragraph-setter.md`, Addresses).
  A line may end after a colon (but not inside `://`) and after a double slash.
  It may end before a single slash, a dot, a hyphen-minus, an underscore, a tilde, a question mark, a number sign, a percent sign, a comma, or an at sign.
  It may end before or after an equals sign or an ampersand.
  The setter adds no hyphen at such a break.
  The tests' independent implementation follows the same rule (`tests/support/address_reading.h`).
- **License**: A published style guide.
  No text was taken.
- **How it is obtained**: Nothing is downloaded or copied.
  The rule is in `layout/src/paragraph_setter.cpp`, which is this project's own code.
- **Shipped in firmware**: Yes (as that rule).

## Acknowledgements on the device

The book viewer's menu has an About list that credits the licensed projects above ([About](docs/about.md)).
It has two parts:

- **Included in Biblionaut** lists each project whose code or tables ship in a firmware, with its license.
  The project's entry here says "linked" or "table" after "Shipped in firmware".
  The project's row opens its license text ([License texts](docs/about.md#license-texts)).
- **With thanks to** lists each project from which this project learned only a method or a value.
  It names no license, because no code from these projects ships.

When you add a licensed project that ships in a firmware, also add a row to `settings/src/about.cpp` that names the project's license texts.
Tests compare the rows with the entries here and with the table of `tools/firmware-notices.py`.
The list does not replace the notices, which go beside the firmware.
It shows each project's license without the copyright years of each file, and shows only the main terms of picolibc.

## Notices that go with a firmware

Most of the licenses above require that the copyright notice and the license's text go with every copy of the software, and a firmware is a copy.
Each build therefore writes them in a text file for the person who distributes the result:

- A firmware build writes `biblionaut-notices.txt` beside the firmware.
  `tools/firmware-notices.py` reads what the firmware and its bootloader link, and writes the notices of only those projects.
- The `fonts` target writes `fonts-notices.txt` beside the image of the reader's fonts partition, with the licenses for Noto and Barlow.
  The `raster-fonts` target writes the licenses for the typefaces of the build's own presets beside its image.

Give both files to anyone to whom you give a firmware and its fonts ([Give someone a firmware](docs/building.md#give-someone-a-firmware)).

When you add a project whose code or tables ship in a firmware, also add it to the table in `tools/firmware-notices.py`.
A test compares the table with the entries here.
`third_party/licenses` has the license texts that no download includes, each copied from the project's own license file, or from the header that states the license.

In its About list, a device shows the license texts of the projects that its firmware includes.
`third_party/licenses/about` has those texts in the form that a device shows, with each paragraph on one line.
The repository keeps them because the desktop build has no ESP-IDF to read them from.
After you add a project, or update ESP-IDF or its toolchain, run `tools/firmware-notices.py --shown BUILD` on a firmware build, read what changed in that folder, and commit it.
A firmware build fails if one of those texts differs from the text in the build's own files ([The notices](docs/building.md#the-notices)).

## Fonts in a firmware

This repository contains no fonts, and making a fonts image on your own computer places no obligation on anyone.
If you distribute a firmware with a fonts image, you distribute the fonts in another form.
The SIL Open Font License 1.1, which covers the fonts of every preset of the build, sets terms for that.
These are the terms that matter here:

- The fonts may be bundled and distributed with any software, and are not to be sold by themselves.
- Each copy must contain the fonts' copyright notices and the license.
  So a firmware that is distributed with an image made from a preset must come with the license's text and with the copyright notices of that preset's typefaces, which `fonts-notices.txt` contains.
  Every preset of the build falls back to Noto, so the notices include Noto's as well.
- Anything made from the fonts stays under the Open Font License.
  A fonts image is made from them: it contains glyphs that `bn-font` draws from the fonts at a few sizes, the font files themselves, or both.
  The image is not under this project's license, though the firmware beside it is.
- A changed version of a font may not use a reserved font name.
  "Plex" and "Source" are reserved, and an image is a changed version.
  The `family` lines of the `plex` and `source` presets give an image those names, and the Text page shows them.
  So before you distribute an image made from either preset, change its `family` lines to names of your own.
  Noto and Courier Prime reserve no names, so you can distribute an image made from the default preset without renaming its families.

Your own preset may name fonts under any terms.
If you build an image from them, you must find out what those terms allow.

This repository contains no hyphenation patterns.
Each language's patterns are someone's work, under their own terms, which differ from one language to the next.
Each set needs an entry here, with its terms read from its own file, before a firmware ships a table made from it or this repository keeps one.
The American English patterns have an entry, above.

## Test books

`corpus/` holds 28 EPUB files that the tests read.
They are not this project's work and are not under its license.
This project keeps each one unchanged, under the terms it came with.
No firmware contains any of them.

| From | Files | Terms |
|---|---|---|
| [Project Gutenberg](https://www.gutenberg.org) | 16 | The Project Gutenberg License, which is in each file. The works are in the public domain in the United States |
| [Standard Ebooks](https://standardebooks.org) | 7 | Texts and artwork in the public domain in the United States; Standard Ebooks' own work on each dedicated to the public domain (CC0 1.0) |
| [IDPF's EPUB 3 samples](https://github.com/IDPF/epub3-samples), release `20230704` | 5 | Three under CC BY-SA 3.0 (one with parts under CC BY 3.0), one under CC BY-SA 2.5, one under the GNU Free Documentation License 1.2, as each file states. Two contain fonts under the fonts' own free licenses (DejaVu Sans; STIX) |

`corpus/README.md` lists every file, with its authors, its source, and its terms.
