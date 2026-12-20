# Biblionaut

Biblionaut is EPUB reader firmware for Xteink's X4 and X3 (ESP32-C3, e-ink, SD card).
Separate firmwares drive most of LilyGo's T5 S3 Pro Lite (ESP32-S3), part of M5Stack's PaperS3, which has the same panel, part of Metalio's E-Ink 4 Plus (ESP32-S31), and part of Eegoread's A4 and A4 Lite (ESP32-S3).
It is written so that everything except the hardware layer also builds and runs on a desktop.

## What it is for

Biblionaut is an e-book reader written from scratch for a small device like the X4 and the X3: a processor with a few hundred kilobytes of RAM and no floating-point unit, an e-ink panel that shows four grays, seven buttons and an SD card.
Its aim is to read reflowable EPUB 2 and EPUB 3 books, and to read them well:

- To lay out type the way a printed book is typeset: to choose the lines of a paragraph together, hyphenate words by their language's own patterns, and draw text in the panel's grays.
- To turn a page as fast as the panel allows, and to move to another chapter as fast as to another page.
- To keep a place in a book that stays exact when the face, its size or the margins change.
- To measure and report what everything costs in time and memory, on the device and on the desktop.

It reads only EPUB, and it has no wireless connection.

## How it is built

- **Everything but the hardware layer builds and runs on a desktop**, where nearly all testing happens.
  A desktop application stands in for the device, with a simulated panel and scripted buttons ([The panel and the buttons](docs/panel-and-buttons.md)).
- **Memory comes from the caller.**
  The portable parts allocate nothing from the general heap, and a piece that needs more memory than it was given reports that ([Architecture](docs/architecture.md)).
- **The code reads a book through small buffers**, a piece at a time, and never holds a whole file of the book in memory.
- **One loop, in slices.**
  Long work runs for about 20 ms a turn, and each piece states the most work that one call to it may do, so the buttons stay responsive throughout.
- **Nothing in a book is trusted.**
  Whatever bytes a reader receives, reading ends in a status.
  Each reader has a fuzz target ([Fuzzing](docs/fuzzing.md)).
  End-to-end tests compare the output of the desktop tools that run the readers with the output of code that shares none of the tools' code, on files that the tests generate and on the real books in `corpus/` ([Real books](docs/real-books.md)).
- **A firmware can be built to check one thing** on a device.
  It reports its results in the terms the desktop's tools use, so that results from a device and from a desktop can be compared side by side ([Building](docs/building.md#firmwares-that-check-one-thing), [Diagnostics](docs/diagnostics.md)).

## What it has

These pieces exist:

- the readers of a book's own files: ZIP, XML, its package, its table of contents, its style sheets, and what their rules resolve to;
- the importer, which writes a book into one file on the card, with its chapters as blocks of text and how to lay out each block;
- the layout pieces: hyphenation, the lines of a paragraph, the pages of a chapter, and the fonts;
- the drawing pieces: SVG drawings, PNG, JPEG and GIF pictures scaled and dithered to the panel's grays, and a cache on the card of what was drawn.

The firmware drives the X4's panel, buttons and card, and the X3's.
One firmware runs on both: it detects which device it is running on and drives that device's panel.
The T5 has its own firmware (`tools/idf --board t5`), which drives most of that board.
The PaperS3 has its own firmware too (`tools/idf --board papers3`), which drives its card, touch and battery, and drives its panel in a firmware built with `-DBN_PAPERS3_PANEL=ON`.
Metalio's E-Ink 4 Plus, an ESP32-S31, has its own firmware as well (`tools/idf --board metalio4plus`), which drives its keys, touch and battery, and drives its panel in a firmware built with `-DBN_METALIO4PLUS_PANEL=ON`.
Eegoread's A4 and A4 Lite share a firmware of their own (`tools/idf --board eegoreada4`), which drives their panel, card, keys, battery and [single-finger touch](docs/eegoreada4.md#touch).
The A4's front light remains unsupported.
[The T5](docs/t5.md), [The PaperS3](docs/papers3.md), [The Metalio E-Ink 4 Plus](docs/metalio4plus.md) and [The Eegoread A4 and A4 Lite](docs/eegoreada4.md) describe which parts of each board the firmware drives, and [Devices](docs/devices.md) describes what the firmware drives on each device and which similar devices it does not run on.

By default the application shows a test pattern.
It can instead be built to show one of these:

- the drawings and pictures on a card;
- the card's text, laid out in the faces of a fonts image, which a device keeps in a partition of its flash;
- books, a page at a time, which it lays out in those faces and opens at the place where reading last stopped in each one.

The book viewer imports the books it shows: it builds a book's bundle the first time the book is opened, and imports each chapter when it is reached.
`bn-bundle` can also build a book's bundle beforehand on a computer, with every chapter imported, and the import check can build one on a device.

## Layout

| Directory | Contents |
|---|---|
| `core/` | Shared foundation: arenas, a heap inside a fixed block of memory, the timing trace, counters and gauges, the framed diagnostic stream, checksums, the inflater, the heap-failure hook, and the interfaces the portable parts use to reach the outside world |
| `hw/` | Hardware layer: the interface (`hw/include`), the desktop (`hw/desktop`), every ESP32 (`hw/esp32`), shared parts (`hw/parts`), the X4 and the X3 (`hw/xteink`, `hw/x4`, `hw/x3`), a folder for each other board (`hw/t5`), panels with no controller (`hw/s3panel`), every panel (`hw/panel`) |
| `epub/` | Book parsing: zip, XML, OPF / TOC, CSS, the importer and the intermediate format |
| `draw/` | Fonts and drawing: the fonts image's faces, glyphs, metrics, kerning, ligatures and outlines; SVG drawings, and PNG, JPEG and GIF pictures, scaled and dithered |
| `layout/` | Book layout: hyphenation, line breaking, the lines of a paragraph, the pages of a chapter, and the position of each glyph in a line. It produces lines and glyphs, never pixels |
| `reader/` | The application: its screens (the test pattern, and the viewers of drawings, text and books), and the code that shows a page from its list of glyphs and pictures. It uses `core`, `epub`, `draw` and `layout`, and reaches the hardware only through `core`'s interfaces |
| `checks/` | The device checks, each of which a build switch makes a firmware run on its device (storage, book, layout, pages, import and power), and the functions that set each one up in the application. It uses `reader` |
| `app/` | Entry points, which join the application to a hardware layer: `app/desktop` for the host, and `app/firmware`, the ESP-IDF project that builds one firmware for the X4 and the X3 and one for each other board; `app/include` holds what both share |
| `cmake/` | The CMake code both builds share: the portable parts, defined once (`BnParts.cmake`), the compiler's rules and warnings, the version, every download (`BnDownload.cmake`), and what a Windows build needs |
| `tools/` | Host programs that run the firmware's code on one file (`bn-zip`, `bn-xml`, `bn-epub`, `bn-css`, `bn-svg` and others), and developer scripts ([Tools](docs/tools.md)) |
| `third_party/` | How third-party code is fetched and built: a CMake file and its settings for each dependency, and for some the project's own code that uses it. The build downloads the code and fonts, mostly at configure time, and none of it is in this repository (`THIRD_PARTY.md` lists it) |
| `tests/` | Host tests, and the fuzz targets (`tests/fuzz`) |
| `corpus/` | Real books for the tests to read: 28 EPUB files, in the public domain or openly licensed. Each is under its own terms, not this project's license (`corpus/README.md`) |
| `docs/` | How each piece works, how to run its tool or its check, and what they print |

## Getting started

```
cmake --preset host
cmake --build --preset host
ctest --preset host
./build/host/app/desktop/biblionaut-desktop
```

[Building](docs/building.md) describes what the host build needs and downloads, its presets, and the firmware build.
[Checks](docs/checks.md) describes what CI runs, and how to run it locally.

## Documentation

Tool and check output shown in a document is real output from one run.
Its timings, counts and checksums come from that run, and nobody captures them again each time a change moves them.

Working on Biblionaut:

- [Building](docs/building.md): the host build and its presets, the firmware, and the firmwares that check one thing.
- [Checks](docs/checks.md): what CI runs, and how to run it locally.
- [Architecture](docs/architecture.md): the parts and what each may use, the rules the portable parts follow, and the main loop.
- [Diagnostics](docs/diagnostics.md): the stream a device sends, `bn-trace`, crash reports and the watchdog.
- [Limits](docs/limits.md): the limits that a card, a book or a page can reach, what the reader sees past each, and what raising one costs.
- [Tools](docs/tools.md): the host programs and scripts, and where each is documented.
- [Fuzzing](docs/fuzzing.md): the fuzz targets, what each checks its reader against, and `tools/fuzz.py`.
- [Real books](docs/real-books.md): the books in `corpus/`, and `tools/check-books.py`.
- [What the real books cost](docs/costs.md): what it costs a device to import the books in `corpus/` and lay them out in pages, recorded in a baseline that the tests check every change against, and `tools/check-costs.py`.
- [Drawn pages and screens](docs/drawn-pages.md): a handful of pages of the books in `corpus/`, and the reader's own screens, drawn by the reader's own code, recorded in a baseline that the tests check every change against, and `tools/check-drawn-pages.py`.

The device:

- [Devices](docs/devices.md): the devices the firmware runs on and how much of each it drives, and similar devices it does not run on.
- [The panel and the buttons](docs/panel-and-buttons.md): the panel's planes, windows and grays, the buttons, the desktop's simulation and window, and sleep.
- [Storage](docs/storage.md): files on the card, and the storage check.
- [Power](docs/power.md): the battery, how the firmware spends idle time, and the power check.
- [The T5](docs/t5.md): LilyGo's T5 S3 Pro Lite, its components, and which of them the firmware drives.
- [The PaperS3](docs/papers3.md): M5Stack's PaperS3, its components, and which of them the firmware drives.
- [The Metalio E-Ink 4 Plus](docs/metalio4plus.md): Metalio's E-Ink 4 Plus, its components, and which of them the firmware drives.
- [The Eegoread A4 and A4 Lite](docs/eegoreada4.md): Eegoread's A4 and A4 Lite, their components, and which of them the firmware drives.

Reading a book:

- [Decompression](docs/inflater.md): the inflater, and the checksum.
- [ZIP files](docs/zip.md)
- [XML](docs/xml.md)
- [The package](docs/package.md): a book's title, author, documents in reading order, cover and tables of contents, as its package file lists them.
- [The table of contents](docs/toc.md)
- [Style sheets](docs/css.md): the CSS reader.
- [Font family classes](docs/css-families.md): how a `font-family` value resolves to a family class.
- [The rules table and the cascade](docs/css-cascade.md): the table of a book's rules, and the cascade.
- [A document's style sheets](docs/document-sheets.md): which style sheets apply to a document.
- [Computed element styles](docs/element-styles.md): what an element inherits from its parent, and the styles that its element type has by default.
- [A document's blocks](docs/document-blocks.md): where a block of text begins and ends, its kind, and its record.
- [The bundle](docs/bundle.md): the bundle as a container that loses no chapter when the power fails, and how `BookBundler` builds a book's bundle from its EPUB.
- [Segments](docs/segment.md): how a bundle stores a chapter, and the code that writes and reads one.
- [The index of the contents](docs/contents-index.md): how the menu reads any entry of a book's table of contents from its bundle, in the same memory for a table of any length.
- [Where a book was left](docs/place-file.md): a place in a book, saved on the card in a format that stays correct when the book is imported again.
- [The reader's settings](docs/settings.md): the book open, and the size, typeface and alignment it is shown in, kept on the card so that the viewer starts as it was left.
- [Importing a chapter](docs/chapter-import.md): how the importer turns a document into a chapter of the bundle, and what happens to its text.
- [Composing combining marks](docs/mark-composer.md): how the importer combines a letter and the marks written after it into the single character that Unicode composes them to.
- [Casing text](docs/text-caser.md): how the importer writes text in the case that a book's `text-transform` asks for, and the tables of Unicode's case mappings it uses.
- [Importing a book](docs/book-importer.md): the book importer, which builds a book's bundle and imports its chapters a step at a time, in any order.
- [The walk over the books on a card](docs/book-walk.md): how the book check and the import check find the books.
- [Reading the books on a card](docs/book-check.md): the book check.
- [Importing books on a device](docs/import-check.md): the import check.
- [Import memory budgets](docs/memory-budgets.md): how much memory an import provides to each reader that a book can outgrow, on a device with PSRAM and on one without it.

Laying out text:

- [Hyphenation](docs/hyphenation.md): the hyphenator, its tables (one for each language), and which text of a chapter each table hyphenates.
- [The line breaker](docs/line-breaker.md): the line breaker.
- [The paragraph setter](docs/paragraph-setter.md): the paragraph setter, and `bn-lines`.
- [The page chooser](docs/page-chooser.md): the page chooser.
- [The chapter pager](docs/chapter-pager.md): the pager, which reads a chapter's blocks, has them laid out in lines, and chooses pages from those lines.
- [The face setting](docs/face-setting.md): what each block of a chapter becomes on a page, and which face each run of its text uses.
- [A chapter in pages](docs/pages.md): `bn-pages`, which reads a chapter of a bundle, lays it out in pages on the desktop, and draws a page, or one of the reader's own screens, as a device would show it.
- [The line placer](docs/line-placer.md): `layout::LinePlacer`, which computes where each glyph of a laid-out line is drawn.
- [Timing layout on a device](docs/layout-check.md): the layout check.
- [Timing pages on a device](docs/pages-check.md): the pages check.
- [Fonts](docs/fonts.md): the fonts image, its presets and its reader, and the partition for it.
- [Actions and menus](docs/menus.md): the actions that a screen responds to, how each device's buttons map to them, and menus of nested lists.
- [Screens](docs/screens.md): `reader::Shell`, the screen that the application runs for reading books, and `reader::Desk`, which holds the panel and the fonts that the shell's screens draw with.
- [The text of a screen](docs/screen-text.md): `reader::ScreenText`, which measures and places the text of the reader's own screens: aligned, cut short or broken into lines.
- [The text viewer](docs/text-viewer.md): the text viewer.
- [Controls](docs/controls.md): pages of sliders and options that buttons and a finger set, and the controls viewer that shows one.
- [The book viewer](docs/book-viewer.md): the book viewer, which shows the chapters of a bundle a page at a time in an image's faces, and builds a book's bundle from its EPUB and imports a chapter when they are needed.
- [Book input](docs/book-input.md) explains how the viewer queues presses and recognizes a swipe from the top of the page.
- [The book viewer's menu](docs/book-menu.md): `reader::BookMenu`, which for the book viewer holds the menu's lists and its pages for the text and the front light, and passes each choice to the viewer.
- [The book shelf](docs/book-shelf.md): `reader::BookShelf`, which for the book viewer lists the EPUBs in `/books`, opens the one requested from its bundle in the reader's hidden folder, and reads and saves where each book was left.
- [The page drawer](docs/page-drawer.md): `reader::PageDrawer`, which for the book viewer reads a page's lines again from its chapter, and places their glyphs, capitals, markers, rules, underlines and pictures for the panel.
- [The sleep drawer](docs/sleep-drawer.md): `reader::SleepDrawer`, which for the book viewer draws the screen that the device shows while it sleeps: the book's cover, a band over the page, or a plain page.
- [The page finder](docs/page-finder.md): `reader::PageFinder`, which for the book viewer opens the chapter of the requested page, has the pager lay out the page, finds the notes of chapters that are not fully imported, and lays out the next page ahead of time.
- [Page preparation](docs/page-preparation.md) describes how the viewer prepares a drawing for the next turn and counts the chapter's pages.
- [Page history](docs/page-history.md) explains how `reader::PageHistory` helps the book viewer show the same lines when the reader turns back a page.
- [Foreground imports](docs/foreground-import.md) explains how the viewer handles a requested chapter or a missing bundle.
- [The page route](docs/page-route.md) describes pending destinations and reversing a turn.
- [Sleep in the book viewer](docs/viewer-sleep.md) explains how the viewer shows the last screen and puts the panel to sleep.
- [Book viewer diagnostics](docs/viewer-diagnostics.md) describes when the viewer reports a page, its pictures and the faces in use.
- [The displayed page](docs/displayed-page.md) explains which page a reversal or a save can use.
- [Panel recovery in the book viewer](docs/panel-recovery.md) explains how the viewer retries a failure and remembers which page to show.
- [The shelf importer](docs/shelf-importer.md): `reader::ShelfImporter`, which for the book viewer imports a chapter into the open book's bundle, or makes the bundle of a book that has none, from the book's EPUB, a step at a time.
- [Importing chapters ahead](docs/import-ahead.md) explains how the reader pauses, continues or ends a run of imports and shares one importer with page turns.
- [The chooser of chapters to import ahead](docs/import-ahead-chooser.md): `reader::ImportAheadChooser`, which chooses the chapter that the book viewer imports next while the reader reads, and records those it could not import.
- [Page pictures](docs/page-pictures.md): `reader::PagePictures`, which for the book viewer makes a page's pictures from the book's EPUB, caches them, and passes them to the panel.

Drawing:

- [Drawings](docs/svg.md): SVG, from path data to a whole file.
- [The drawing spool](docs/drawing-spool.md): how the drawing viewer reads a drawing once, records for each band the lines and fillings that the renderer produced there, and draws one band at a time from that recording.
- [Pictures](docs/pictures.md): PNG, JPEG and GIF, scaling and dithering, and making a picture from them.
- [The picture cache](docs/picture-cache.md): the cache of pictures on the card.
- [Drawings and pictures on the panel](docs/drawing-viewer.md): the drawing viewer.

## License

MIT; see `LICENSE`.
`THIRD_PARTY.md` lists the third-party components.
The books in `corpus/` are not covered by that license: each is under the terms it came with, which `corpus/README.md` lists.

Report a security vulnerability privately, as `SECURITY.md` describes.
