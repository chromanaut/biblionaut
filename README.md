# Biblionaut

Biblionaut is offline EPUB reader firmware for the Xteink X4, X3 and [other e-ink devices](#device-support).
It reads reflowable EPUB 2 and EPUB 3 books from an SD card.
You can also run the same C++ reader on your desktop with a simulated e-ink display.

[Try it on your desktop](#try-it-on-your-desktop) · [Install on an X4 or X3](docs/building.md#install-the-reader-on-an-x4-or-x3) · [Build and test](#build-and-test) · [Documentation](#documentation)

<p align="center">
  <img src="docs/images/alice.png" width="240" alt="Opening page of Down the Rabbit-Hole with an illustrated initial A">
  <img src="docs/images/text.png" width="240" alt="Text menu with typeface, size and alignment controls and a live sample paragraph">
</p>

[X4 previews](docs/drawn-pages.md#readme-previews) of *Alice’s Adventures in Wonderland* and the Text menu.

## What works today

- **Reading** — Open an EPUB from the library, jump to a chapter from the contents, and resume at the same passage after changing the typeface or size.
- **Footnotes** — [Read a note](docs/book-viewer.md#read-a-footnote) from the page menu and return to the same passage.
- **Typography** — The reader chooses line breaks across a paragraph, hyphenates American English and draws text and illustrations in four shades of gray.
- **On-device import** — Open a book without converting it first.
  The reader prepares chapters as you need them and works ahead while you read.

Biblionaut is in development.
It reads EPUB only and has no wireless features.
The default fonts lack several scripts, and the book viewer skips SVG illustrations that are written in a chapter itself, and the text in SVG files.
See [reading limits](docs/limits.md#the-limits-that-show-most) for details.

## Try it on your desktop

**On Windows**, follow the [native Windows walkthrough](docs/building.md#on-windows) to install the tools, build the reader and open *Alice* without WSL.

**On macOS or Linux**, install Git and the [host build tools](docs/building.md#host-build).
Linux also needs the [SDL build dependencies](docs/panel-and-buttons.md#a-window-on-the-desktop).
If you already have a checkout, start in its root and skip the first two commands.
The first build downloads dependencies and builds the simulator and fonts in `build/demo`.

```sh
git clone https://github.com/chromanaut/biblionaut.git
cd biblionaut
cmake --preset host-release -B build/demo -DBN_DESKTOP_WINDOW=ON -DBN_BUILD_TESTS=OFF
cmake --build build/demo --target biblionaut-desktop fonts
mkdir -p build/demo-card/books
cp corpus/gutenberg/pg28885-images-3.epub build/demo-card/books/Alice.epub
```

The folder `build/demo-card` acts as the SD card and now holds the [illustrated edition of *Alice*](corpus/README.md#from-project-gutenberg).
Run this command from the repository root each time you want to read.

```sh
BN_STORAGE=build/demo-card BN_BOOK=build/demo/fonts/fonts.bnfn \
  ./build/demo/app/desktop/biblionaut-desktop --window
```

The simulated X4 takes a few seconds to refresh.
Press **Return** to open *Alice* in the library.
From the cover, press **Right** twice to reach “Down the Rabbit-Hole”.
Use **Down / Up** for pages, **Right / Left** for chapters, **Return** for the menu and **Esc** to go back.

To try another book, copy its EPUB directly into `build/demo-card/books/` and restart the reader.
The reader remembers your place, so choose **Books** from the menu to return to the library.
Keep `build/demo-card` if you clean out the build directory and want to save your books and reading positions.
See [the book viewer](docs/book-viewer.md) for controls and troubleshooting.

## Device support

| Device | What to check before building |
|---|---|
| [Xteink X4](docs/devices.md#the-x4) | The original ESP32-C3 model only. The X4 Classic and Pro need different firmware. |
| [Xteink X3](docs/devices.md#the-x3) | Shares the X4 firmware. Supports the UC8253 panel controller, but lacks sleep support. |
| [LilyGo T5 S3 Pro Lite](docs/t5.md) | Enable the panel with `-DBN_T5_PANEL=ON`. |
| [M5Stack PaperS3](docs/papers3.md) | Enable the panel with `-DBN_PAPERS3_PANEL=ON`. |
| [Metalio E-Ink 4 Plus](docs/metalio4plus.md) | Enable the panel with `-DBN_METALIO4PLUS_PANEL=ON`. The fonts partition is untested. |
| [Eegoread A4 and A4 Lite](docs/eegoreada4.md) | Both support single-finger touch. The A4 also has brightness and warmth controls. |
| [Metalio E-Ink 4](docs/metalio4.md) | The firmware drives the panel, card, keys, touch and battery. Reading books on it is untested. |

**The default firmware shows a test pattern.**
Reading books requires a build with `-DBN_BOOK_VIEWER=ON`, a separate fonts image and EPUBs in `/books` on a FAT-formatted card.
Follow the [X4 and X3 installation guide](docs/building.md#install-the-reader-on-an-x4-or-x3) or check the [other board instructions](docs/building.md#other-boards) and [device comparison](docs/devices.md) first.

## Build and test

For development, the [host build](docs/building.md#host-build) includes the command-line tools and tests.
It runs without a display or a connected reader.
On Windows, use the [Native Tools Command Prompt](docs/building.md#on-windows) for your processor.

```sh
cmake --preset host
cmake --build --preset host
ctest --preset host
```

The X4 and X3 have only a few hundred kilobytes of RAM.
The parsers and layout engine work in small buffers supplied by the caller.
The reader splits long operations into short steps so the buttons stay responsive.
The desktop runs the same parsers, layout engine and screens.
Tests compare [rendered pages](docs/drawn-pages.md) and track [the work of importing and laying out real books](docs/costs.md).

Start with the [source tree](docs/architecture.md#source-tree), [how a book reaches the screen](docs/architecture.md#how-a-book-is-read) or [local checks](docs/checks.md#run-checks-locally).

## Documentation

<details>
<summary>Using the reader</summary>

- [Opening books, controls and troubleshooting](docs/book-viewer.md)
- [Library and screens](docs/screens.md)
- [Titles, authors and progress in the library](docs/library-index.md)
- [The title of a book that has not been opened](docs/title-reader.md)
- [Covers in the library](docs/library-cover.md)
- [Contents, text settings, lighting and sleep options](docs/book-menu.md)
- [The table of contents in the book's menu](docs/menu-contents.md)
- [Saved settings](docs/settings.md)
- [Reading positions](docs/place-file.md)
- [Reading limits and error messages](docs/limits.md)

</details>

<details>
<summary>Development, tools and testing</summary>

- [Building the simulator, host tools and firmware](docs/building.md)
- [Architecture and source tree](docs/architecture.md)
- [Command-line tools and scripts](docs/tools.md)
- [Local checks and CI](docs/checks.md)
- [Diagnostics, traces and crash reports](docs/diagnostics.md)
- [Measuring application turns](docs/turn-timing.md)
- [Measuring responsiveness on the X4](docs/x4-responsiveness.md)
- [Timing work in the book viewer](docs/viewer-work-timing.md)
- [Summarizing trace timings](docs/trace-summary.md)
- [Summarizing page memory](docs/trace-memory.md)
- [Finding slow application turns](docs/slow-turns.md)
- [Measuring page memory on the X4](docs/memory-transitions.md)
- [Book viewer diagnostics](docs/viewer-diagnostics.md)
- [Fuzz testing](docs/fuzzing.md)
- [Testing with real books](docs/real-books.md)
- [Measuring desktop reading workloads](docs/desktop-workloads.md)
- [Import and layout costs](docs/costs.md)
- [Rendered pages and screen comparisons](docs/drawn-pages.md)

</details>

<details>
<summary>Devices, hardware and simulation</summary>

- [Device comparison and unsupported models](docs/devices.md)
- [Display, buttons and desktop simulation](docs/panel-and-buttons.md)
- [SD card, file access and storage checks](docs/storage.md)
- [Battery, sleep and power checks](docs/power.md)
- [Calibrating the battery gauges](docs/battery-calibration.md)
- [The clock that keeps the date](docs/wall-clock.md)
- [LilyGo T5 S3 Pro Lite](docs/t5.md)
- [M5Stack PaperS3](docs/papers3.md)
- [Metalio E-Ink 4 Plus](docs/metalio4plus.md)
- [Eegoread A4 and A4 Lite](docs/eegoreada4.md)
- [Metalio E-Ink 4](docs/metalio4.md)

</details>

<details>
<summary>EPUB parsing and styles</summary>

- [ZIP files](docs/zip.md)
- [Decompression and checksums](docs/inflater.md)
- [XML](docs/xml.md)
- [Package metadata and reading order](docs/package.md)
- [Table of contents](docs/toc.md)
- [CSS parser](docs/css.md)
- [Font families](docs/css-families.md)
- [Style sheets for a document](docs/document-sheets.md)
- [Rules and the CSS cascade](docs/css-cascade.md)
- [Computed element styles](docs/element-styles.md)
- [Text blocks](docs/document-blocks.md)
- [Combining marks](docs/mark-composer.md)
- [Case conversion](docs/text-caser.md)

</details>

<details>
<summary>Book import and storage formats</summary>

- [Book importer](docs/book-importer.md)
- [Chapter import](docs/chapter-import.md)
- [Import memory budgets](docs/memory-budgets.md)
- [Bundle format and creation](docs/bundle.md)
- [Chapter segments](docs/segment.md)
- [Contents index](docs/contents-index.md)
- [Saved contents locations](docs/contents-places.md)
- [Book shelf and file lookup](docs/book-shelf.md)
- [Shelf importer](docs/shelf-importer.md)
- [Foreground imports](docs/foreground-import.md)
- [Sharing page memory with the importer](docs/import-memory.md)
- [Importing chapters ahead](docs/import-ahead.md)
- [Choosing the next chapter to import](docs/import-ahead-chooser.md)

</details>

<details>
<summary>Typography, layout and pagination</summary>

- [Fonts, presets and the fonts partition](docs/fonts.md)
- [Drawing glyphs from font files on a device](docs/render-check.md)
- [The glyph store, drawn glyphs kept in flash](docs/glyph-store.md)
- [Choosing a typeface for each run of text](docs/face-setting.md)
- [Hyphenation](docs/hyphenation.md)
- [Line breaking](docs/line-breaker.md)
- [Paragraph layout](docs/paragraph-setter.md)
- [Page breaks](docs/page-chooser.md)
- [Chapter pagination](docs/chapter-pager.md)
- [Glyph placement](docs/line-placer.md)
- [Inspecting and rendering pages with `bn-pages`](docs/pages.md)

</details>

<details>
<summary>Input, menus and page turns</summary>

- [Button mappings and menus](docs/menus.md)
- [Presses, taps and swipes](docs/screen-input.md)
- [Sliders and options](docs/controls.md)
- [Text on interface screens](docs/screen-text.md)
- [The parts of interface screens and their sizes](docs/page-parts.md)
- [Text viewer](docs/text-viewer.md)
- [Finding a page](docs/page-finder.md)
- [Preparing the next page](docs/page-preparation.md)
- [Numbering pages by section](docs/section-pages.md)
- [The lines above and below a page](docs/page-chrome.md)
- [When a chapter's page count still applies](docs/pagination-key.md)
- [Saving and recovering chapter counts](docs/page-index.md)
- [Pending destinations and reversing a turn](docs/page-route.md)
- [Page history](docs/page-history.md)
- [Tracking the displayed page](docs/displayed-page.md)
- [The words of the notes](docs/book-notes.md)
- [Saving reading progress](docs/reading-progress.md)
- [Reading statistics](docs/reading-stats.md)
- [Book progress](docs/book-progress.md)
- [Recovery from panel failures](docs/panel-recovery.md)
- [Putting the reader to sleep](docs/viewer-sleep.md)
- [The tour of the books](docs/book-tour.md)

</details>

<details>
<summary>Drawing pages, text and illustrations</summary>

- [Page drawing](docs/page-drawer.md)
- [Pictures on a page](docs/page-pictures.md)
- [Sleep screen drawing](docs/sleep-drawer.md)
- [PNG, JPEG and GIF decoding, scaling and dithering](docs/pictures.md)
- [Picture cache](docs/picture-cache.md)
- [SVG drawing](docs/svg.md)
- [Drawing spool](docs/drawing-spool.md)
- [Standalone drawing and picture viewer](docs/drawing-viewer.md)

</details>

<details>
<summary>Testing books and performance on a device</summary>

- [Finding books on a card](docs/book-walk.md)
- [Reading EPUB files](docs/book-check.md)
- [Importing books](docs/import-check.md)
- [Timing paragraph layout](docs/layout-check.md)
- [Timing page layout](docs/pages-check.md)

</details>

Example output in these guides comes from individual runs.
Timings, counts and checksums can change between builds.

## License and security

Biblionaut uses the [MIT license](LICENSE).
[Third-party components](THIRD_PARTY.md) and [books in the test corpus](corpus/README.md) have their own terms.

Please [report security vulnerabilities privately](SECURITY.md).
