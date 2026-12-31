# Tools

The host build builds a program for each reader of a book's files, plus a few others.
Each program runs the firmware's own code on one file, on the desktop.
The programs are in `build/host/tools/`, and also in `build/host-release/tools/`: run them from the `host-release` build when you run them over many files.
The document of the piece that a program runs describes that program.

| Program | Source | What it does | Described in |
|---|---|---|---|
| `bn-trace` | `tools/trace` | Decodes the diagnostic stream, from a device or from a capture | [Diagnostics](diagnostics.md), [Timing summaries](trace-summary.md), [Page memory](trace-memory.md), [Slow turns](slow-turns.md) |
| `bn-zip` | `tools/zip` | Reads a ZIP file the way the firmware does | [ZIP files](zip.md) |
| `bn-xml` | `tools/xml` | Reads an XML file the way the firmware does | [XML](xml.md) |
| `bn-epub` | `tools/epub` | Prints what a book's package records about the book, and reads its table of contents | [The package](package.md), [The table of contents](toc.md) |
| `bn-bundle` | `tools/bundle` | Builds a book's bundle and imports its chapters; prints what one holds, as the import check does; writes and finds in a chapter; says where a bundle goes on a card | [The bundle](bundle.md#a-bundle-made-from-a-book), [Importing a chapter](chapter-import.md#the-tool), [Importing books on a device](import-check.md), [Segments](segment.md#the-tool) |
| `bn-css` | `tools/css` | Reads a style sheet; prints a `font-family`'s family class, a document's sheets, and what rules, elements, and blocks resolve to | [Style sheets](css.md), [Family classes](css-families.md), [Cascade](css-cascade.md), [A document's sheets](document-sheets.md), [Element styles](element-styles.md), [Blocks](document-blocks.md) |
| `bn-svg` | `tools/svg` | Draws an SVG file the way the firmware does | [Drawings](svg.md) |
| `bn-png` | `tools/png` | Reads a PNG picture the way the firmware does | [Pictures](pictures.md) |
| `bn-jpeg` | `tools/jpeg` | Reads a JPEG picture the way the firmware does | [Pictures](pictures.md#jpeg) |
| `bn-gif` | `tools/gif` | Reads a GIF picture the way the firmware does | [Pictures](pictures.md#gif) |
| `bn-hyphen` | `tools/hyphen` | Builds a language's hyphenation table, and hyphenates words with one | [Hyphenation](hyphenation.md) |
| `bn-lines` | `tools/lines` | Lays out text in lines the way the firmware does | [The paragraph setter](paragraph-setter.md) |
| `bn-pages` | `tools/pages` | Lays out a chapter of a bundle in pages with the bundle format's reader and the firmware's layout, in the made-up face or a fonts image's faces; prints the pages, or draws one or a screen of the reader as a device shows it | [A chapter in pages](pages.md), [The face setting](face-setting.md) |
| `bn-font` | `tools/font` | Builds the fonts image that the firmware draws text from | [Fonts](fonts.md) |

The programs share these headers in `tools/support/`:

- `one_file.h` holds the storage that stands in for a card: whatever path the code asks for, it opens one file on the computer.
- `open_zip.h` opens a ZIP file, such as an EPUB, as the firmware does, and reports why if it cannot.
- `read_file.h` reads a whole file into memory, for the programs that do not read their input in the small pieces in which the firmware reads a card.
- `text.h` escapes the text of a book or a name in a ZIP file, so that each line a program prints stays one line.
- `device_budget.h` holds the memory that a device gives to an import ([Memory budgets](memory-budgets.md)).
- `picture_tool.h` declares the commands that `bn-png`, `bn-jpeg`, and `bn-gif` have in common ([Pictures](pictures.md)).

The scripts:

| Script | What it does | Described in |
|---|---|---|
| `tools/bn-symbolize` | Translates the addresses in a crash report into functions and source lines | [Diagnostics](diagnostics.md#crash-reports) |
| `tools/check-books.py` | Runs the tools over a folder of real books, and compares each tool's output with Python's reading of the same book | [Real books](real-books.md) |
| `tools/check-costs.py` | Runs the import check and the pages check in the desktop application over the books in `corpus/`, and compares their counts with the baseline, or writes the baseline | [What the real books cost](costs.md) |
| `tools/check-drawn-pages.py` | Draws a handful of pages of the books in `corpus/`, and the reader's screens, with `bn-pages`, and compares them with the baseline, or writes the baseline | [Drawn pages and screens](drawn-pages.md) |
| `tools/check-deps.py` | Compares each pinned dependency with its project's newest release, and fails if one is behind | [Checks](checks.md#dependencies) |
| `tools/stop-conflicting-runs.py` | Cancels the unfinished runs of each open pull request that conflicts with `main` | [Checks](checks.md#pull-requests-that-conflict-with-main) |
| `tools/layout-text.py` | Writes books' paragraphs to a file for the layout check | [Timing layout on a device](layout-check.md) |
| `tools/fuzz.py` | Builds the fuzz targets with a fuzzing engine, and runs them, or reduces the inputs kept for them (`--merge`) | [Fuzzing](fuzzing.md) |
| `tools/queued` | Queues the heavy checks so that they take turns on a machine | [Checks](checks.md#the-queue-for-heavy-checks) |
| `tools/setup-ubuntu.sh` | Installs what the repository needs on Ubuntu 26.04, in WSL or not: the packages for the build and the window, what ESP-IDF needs before `tools/setup-idf.sh` installs it, and the pinned LLVM | [Building](building.md#in-wsl) |
| `tools/setup-idf.sh`, `tools/idf` | `tools/setup-idf.sh` installs the pinned ESP-IDF, and `tools/idf` runs `idf.py` with it | [Building](building.md#device-build) |
| `tools/device-port` | Finds a device's serial port by the device's name, from a list of names, MAC addresses, and boards kept outside the repository | [Building](building.md#which-device) |
| `tools/check-sdkconfig.py` | Stops a firmware build whose ESP-IDF settings differ from the defaults | [Building](building.md#device-build) |
| `tools/check-firmware-size.py` | Fails a firmware build that uses more flash or RAM than the limits recorded for it | [Checks](checks.md#the-firmwares-size) |
| `tools/firmware-notices.py` | Writes the notices of what a firmware links, fails a build that links something without one, and keeps the license texts that a device shows | [Building](building.md#the-notices) |
| `tools/battery-model.py` | Works out a battery's capacity, and its voltage at each tenth of its charge, from a power check's record | [Power](power.md#measuring-a-battery), [Calibrating the battery gauges](battery-calibration.md) |
| `tools/clock-check.py` | Reads and sets the clock of a device over USB, and compares it with the computer's | [The clock that keeps the date](wall-clock.md#the-clock-check) |
| `tools/measure-size.py` | Measures a class, or a source file's code, with the firmware's compiler | [Checks](checks.md#the-size-of-a-class-or-a-files-code) |
| `tools/check-format.sh`, `tools/check-banned.py`, `tools/check-hardware.py`, `tools/check-docs.py`, `tools/check-tidy.sh`, `tools/check-header-includes.py`, `tools/check-firmware-tidy.py`, `tools/check-firmware-symbols.sh`, `tools/linux-check.sh` | The checks that CI runs | [Checks](checks.md) |
