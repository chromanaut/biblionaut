# Tools

The [host build](building.md#host-build) makes desktop programs that run the firmware's own code, most of them on one file.
They are in `build/host/tools/` and `build/host-release/tools/`.
To process many files, use the optimized programs of the `host-release` build.

| Program | Source | Purpose | Described in |
|---|---|---|---|
| `bn-trace` | `tools/trace` | Decodes the diagnostic stream, from a device or from a capture | [Diagnostics](diagnostics.md), [Timing summaries](trace-summary.md), [Page memory](trace-memory.md), [Slow turns](slow-turns.md) |
| `bn-zip` | `tools/zip` | Reads a ZIP file | [ZIP files](zip.md) |
| `bn-xml` | `tools/xml` | Reads an XML file | [XML](xml.md) |
| `bn-epub` | `tools/epub` | Prints a book's package and its table of contents | [The package](package.md), [The table of contents](toc.md) |
| `bn-bundle` | `tools/bundle` | Imports a book into a bundle, prints a bundle's contents and the import check's figures, writes and searches a chapter, and prints a bundle's path on a card | [The bundle](bundle.md#the-tool), [Importing a chapter](chapter-import.md#the-tool), [Importing books on a device](import-check.md), [Segments](segment.md#the-tool) |
| `bn-css` | `tools/css` | Reads a style sheet, and prints the family class of a `font-family`, a document's sheets, and the styles of its elements and blocks | [Style sheets](css.md), [Family classes](css-families.md), [Cascade](css-cascade.md), [A document's sheets](document-sheets.md), [Element styles](element-styles.md), [Blocks](document-blocks.md) |
| `bn-svg` | `tools/svg` | Draws an SVG file | [Drawings](svg.md) |
| `bn-png` | `tools/png` | Reads a PNG picture | [Pictures](pictures.md) |
| `bn-jpeg` | `tools/jpeg` | Reads a JPEG picture | [Pictures](pictures.md#jpeg) |
| `bn-gif` | `tools/gif` | Reads a GIF picture | [Pictures](pictures.md#gif) |
| `bn-hyphen` | `tools/hyphen` | Builds a language's hyphenation table, and hyphenates words with a table | [Hyphenation](hyphenation.md) |
| `bn-lines` | `tools/lines` | Lays out text in lines | [The paragraph setter](paragraph-setter.md) |
| `bn-pages` | `tools/pages` | Lays out a chapter of a bundle in pages, with the faces of a fonts image or with made-up character widths. Prints the pages, or draws them and the reader's screens as a device does | [A chapter in pages](pages.md), [The face setting](face-setting.md) |
| `bn-font` | `tools/font` | Builds the fonts image that the firmware draws text from | [Fonts](fonts.md) |

The programs share these headers in `tools/support/`:

- `one_file.h` provides two kinds of `core::Storage` that open the same file for every path: one reads the file, and one creates or changes it.
- `open_zip.h` opens a ZIP file, such as an EPUB, as the firmware does.
- `read_file.h` reads a whole file into memory.
- `text.h` escapes text from a book or a ZIP file, so that it stays on one line of output.
- `device_budget.h` gives the memory that a device provides for an import ([Memory budgets](memory-budgets.md)).
- `picture_tool.h` declares the commands that `bn-png`, `bn-jpeg`, and `bn-gif` share ([Pictures](pictures.md)).

These scripts are in `tools/`, and `tests/e2e/` has tests of most of them:

| Script | Purpose | Described in |
|---|---|---|
| `tools/bn-symbolize` | Translates the addresses in a crash report from an X4 or an X3 into functions and source lines | [Diagnostics](diagnostics.md#crash-reports) |
| `tools/check-books.py` | Runs the programs over a folder of books, and compares their output with Python's reading of the same books | [Real books](real-books.md) |
| `tools/check-costs.py` | Counts the work of importing and paging the books in `corpus/`, and compares the counts with the baseline | [Import and layout costs](costs.md) |
| `tools/check-drawn-pages.py` | Draws some pages of the books in `corpus/`, and the reader's screens, and compares them with the baseline | [Drawn pages and screens](drawn-pages.md) |
| `tools/check-deps.py` | Compares most of the pinned dependencies with their projects' newest releases, and fails if one is behind | [Checks](checks.md#dependencies) |
| `tools/retire-ccache.py` | Removes older compiler caches after a build on `main` saves a replacement | [Checks](checks.md#cis-compiler-cache) |
| `tools/stop-conflicting-runs.py` | Cancels the unfinished runs of each open pull request that conflicts with `main` | [Checks](checks.md#pull-requests-that-conflict-with-main) |
| `tools/layout-text.py` | Writes the paragraphs of books to a file for the layout check | [Timing layout on a device](layout-check.md) |
| `tools/fuzz.py` | Builds the fuzz targets with a fuzzing engine, and runs them | [Fuzzing](fuzzing.md) |
| `tools/queued` | Makes the heavy checks on a machine take turns | [Checks](checks.md#the-queue-for-heavy-checks) |
| `tools/setup-ubuntu.sh` | Installs the packages that the builds and the checks need on Ubuntu 26.04, and the pinned LLVM | [Building](building.md#in-wsl) |
| `tools/setup-idf.sh`, `tools/idf` | Installs the pinned ESP-IDF, and runs its `idf.py` | [Building](building.md#device-build) |
| `tools/device-port` | Finds a device's serial port by the device's name | [Building](building.md#selecting-a-device) |
| `tools/check-sdkconfig.py` | Stops a firmware build whose ESP-IDF settings differ from the defaults | [Building](building.md#settings) |
| `tools/check-firmware-size.py` | Fails a firmware build that uses more flash or RAM than its limits | [Checks](checks.md#the-firmwares-size) |
| `tools/firmware-notices.py` | Writes the license notices of a firmware, and fails a build that links code without a known license | [Building](building.md#the-notices) |
| `tools/battery-model.py` | Calculates a battery's capacity, and its voltage at each tenth of its charge, from a power check's record | [Power](power.md#measuring-a-battery), [Calibrating the battery gauges](battery-calibration.md) |
| `tools/clock-check.py` | Reads and sets a device's clock over USB, and compares it with the computer's | [The clock that keeps the date](wall-clock.md#the-clock-check) |
| `tools/measure-size.py` | Measures a class, or a source file's code, with the firmware's compiler | [Checks](checks.md#the-size-of-a-class-or-a-files-code) |
| `tools/reader-workloads.py` | Runs scripted reading sessions in the desktop application, and reports their times | [Desktop workloads](desktop-workloads.md) |
| `tools/clear-tour-cache.py` | Clears a device's prepared files over USB before a tour | [The book viewer](book-viewer.md) |
| `tools/x4-responsiveness.py` | Runs scripted presses on a device with a test card, and analyzes the response times | [Measuring reader responsiveness](x4-responsiveness.md) |
| `tools/check-fatfs.py` | Runs a firmware build's FatFS and card driver over a simulated card | [Storage](storage.md#writes-that-the-card-rejects) |
| `tools/check-firmware-image.sh` | Builds and checks a board's firmware inside the trial Docker image | [Checks](checks.md#firmware-image-trial) |
| `tools/check-format.sh`, `tools/check-banned.py`, `tools/check-hardware.py`, `tools/check-docs.py`, `tools/check-tidy.sh`, `tools/check-header-includes.py`, `tools/check-firmware-tidy.py`, `tools/check-firmware-symbols.sh` | The checks that CI runs | [Checks](checks.md) |
| `tools/linux-check.sh` | Makes CI's Linux host builds in Docker | [Checks](checks.md#the-linux-check) |

`tools/check-header-includes.py` and `tools/check-firmware-tidy.py` share `tools/clang_tidy.py`.
This module finds the pinned version of clang-tidy, waits for a turn among the heavy checks, and runs clang-tidy on each file.
