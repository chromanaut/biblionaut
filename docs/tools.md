# Tools

The host build makes a program for each reader of a book's files, and a few more, each running the firmware's own code on one file on the desktop.
They are in `build/host/tools/` (and in `build/host-release/tools/`, which is the build to run them from over many files).
Each is described with the piece it runs.

| Program | Source | What it does | Described in |
|---|---|---|---|
| `bn-trace` | `tools/trace` | Decodes the diagnostic stream, from a device or from a capture | [Diagnostics](diagnostics.md) |
| `bn-zip` | `tools/zip` | Reads a ZIP file as the firmware does | [ZIP files](zip.md) |
| `bn-xml` | `tools/xml` | Does the same for XML | [XML](xml.md) |
| `bn-epub` | `tools/epub` | Says what a book says of itself, and reads its table of contents | [What a book says of itself](package.md), [The table of contents](toc.md) |
| `bn-bundle` | `tools/bundle` | Makes a book's bundle and imports its chapters; says what one holds, as the import check does; writes a chapter as text and back, and finds a place in it | [The file a book is imported into](bundle.md#a-bundle-made-from-a-book), [Importing a chapter](chapter-import.md#the-tool), [Importing books on a device](import-check.md), [A chapter's bytes](segment.md#the-tool) |
| `bn-css` | `tools/css` | Reads a style sheet; says what face a `font-family` asks for, which sheets a document has, and what rules, elements and blocks come to | [Style sheets](css.md), [Kinds of face](css-families.md), [A book's rules](css-cascade.md), [What a document asks for](document-sheets.md), [What each element comes to](element-styles.md), [A document's blocks](document-blocks.md) |
| `bn-svg` | `tools/svg` | Draws an SVG file as the firmware does | [Drawings](svg.md) |
| `bn-png` | `tools/png` | Reads a PNG picture as the firmware does | [Pictures](pictures.md) |
| `bn-jpeg` | `tools/jpeg` | Does the same for a JPEG picture | [Pictures](pictures.md#jpeg) |
| `bn-gif` | `tools/gif` | Does the same for a GIF picture | [Pictures](pictures.md#gif) |
| `bn-hyphen` | `tools/hyphen` | Makes a language's hyphenation table, and breaks words with one | [Where a word may be broken](hyphenation.md) |
| `bn-lines` | `tools/lines` | Sets text in lines as the firmware does | [Setting a paragraph's text in lines](paragraph-setter.md) |
| `bn-pages` | `tools/pages` | Sets a chapter of a bundle in pages, with the format's reader and the firmware's layout, in a made-up face or in a fonts image's, and prints them as text, or draws one as a device would show it | [A chapter in pages](pages.md), [A book's blocks in an image's faces](face-setting.md) |
| `bn-font` | `tools/font` | Makes the fonts image the firmware draws text from | [Fonts](fonts.md) |

And the scripts:

| Script | What it does | Described in |
|---|---|---|
| `tools/bn-symbolize` | Turns the addresses in a crash report into functions and lines | [Diagnostics](diagnostics.md#crash-reports) |
| `tools/check-books.py` | Runs the tools over a folder of real books, and compares what each says with a reading by Python | [Real books](real-books.md) |
| `tools/check-costs.py` | Has the desktop application run the import check and the pages check over the books in `corpus/`, and sets what they count beside the baseline, or writes it | [What the real books cost](costs.md) |
| `tools/check-drawn-pages.py` | Draws a handful of pages of the books in `corpus/` with `bn-pages --image`, and sets them beside the baseline, or writes it | [Pages as a device draws them](drawn-pages.md) |
| `tools/check-deps.py` | Sets each pinned dependency beside its project's newest release, and fails if one is behind | [Checks](checks.md#dependencies) |
| `tools/layout-text.py` | Writes books' paragraphs to a file, for the layout check | [Timing layout on a device](layout-check.md) |
| `tools/fuzz.py` | Builds the fuzz targets with a fuzzing engine, and runs them | [Fuzzing](fuzzing.md) |
| `tools/queued` | Has the heavy checks take turns on a machine | [Checks](checks.md) |
| `tools/setup-ubuntu.sh` | Installs what the repository needs on Ubuntu 24.04, in WSL or not: the build's packages, the window's, ESP-IDF's, and the pinned LLVM | [Building](building.md#in-wsl) |
| `tools/setup-idf.sh`, `tools/idf` | Installs the pinned ESP-IDF, and runs `idf.py` with it | [Building](building.md#device-build) |
| `tools/check-sdkconfig.py` | Stops a firmware build whose ESP-IDF settings are not what the defaults say | [Building](building.md#device-build) |
| `tools/check-firmware-size.py` | Fails a firmware build that takes more flash or RAM than the limits kept for it | [Checks](checks.md#the-firmwares-size) |
| `tools/check-format.sh`, `tools/check-banned.py`, `tools/check-docs.py`, `tools/check-tidy.sh`, `tools/check-firmware-tidy.py`, `tools/check-firmware-symbols.sh`, `tools/linux-check.sh` | The checks CI runs | [Checks](checks.md) |
