# Biblionaut documentation

New to Biblionaut?
[Try Biblionaut on your desktop](../README.md#try-it-on-your-desktop), [install it on an X4 or X3](building.md#install-the-reader-on-an-x4-or-x3), or learn [its controls](book-viewer.md#controls).
To change the code, start with the [architecture](architecture.md) and the [local checks](checks.md#run-checks-locally).

Each guide explains the purpose, the design, and the limits of one part of Biblionaut, and how to run its tool or check.
The example output in a guide comes from one run, so your timings, counts, and checksums can differ.

## Reading

<img src="images/brand/reader.svg" width="112" align="right" alt="An astronaut reading on a stack of books">

How to read books with Biblionaut, and how it lays out, draws, and turns pages.

### Using the book viewer

- [Opening books, controls, and troubleshooting](book-viewer.md)
- [Contents, text settings, lighting, and sleep options](book-menu.md)
- [The table of contents in the book's menu](menu-contents.md)
- [Saved settings](settings.md)
- [Saved places](place-file.md)
- [Reading limits and error messages](limits.md)

### Typography, layout, and pagination

- [Fonts, presets, and the fonts partition](fonts.md)
- [Drawing glyphs from font files on a device](render-check.md)
- [The glyph store, which keeps drawn glyphs in flash](glyph-store.md)
- [Choosing a typeface for each run of text](face-setting.md)
- [The size, margin, and typeface that the reader chose](text-choices.md)
- [Hyphenation](hyphenation.md)
- [Line breaking](line-breaker.md)
- [Paragraph layout](paragraph-setter.md)
- [Page breaks](page-chooser.md)
- [Chapter pagination](chapter-pager.md)
- [Glyph placement](line-placer.md)
- [Inspecting and rendering pages with `bn-pages`](pages.md)

### Input, menus, and page turns

- [Button mappings and menus](menus.md)
- [Presses, taps, and swipes](screen-input.md)
- [Sliders and options](controls.md)
- [Text on interface screens](screen-text.md)
- [The parts of interface screens and their sizes](page-parts.md)
- [Showing a page's glyphs on the panel](glyph-panel.md)
- [Finding a page](page-finder.md)
- [Preparing the next page](page-preparation.md)
- [Numbering pages by section](section-pages.md)
- [The lines above and below a page](page-chrome.md)
- [When a chapter's page count still applies](pagination-key.md)
- [Saving and recovering chapter counts](page-index.md)
- [Pending destinations and reversing a turn](page-route.md)
- [Footnotes over a page](footnotes.md)
- [Page history](page-history.md)
- [Tracking the displayed page](displayed-page.md)
- [The text of the book viewer's notes](book-notes.md)
- [Saving reading progress](reading-progress.md)
- [Book progress](book-progress.md)
- [Recovery from panel failures](panel-recovery.md)
- [Putting the device to sleep](viewer-sleep.md)
- [The book tour, which turns pages by itself](book-tour.md)

### Drawing pages, text, and illustrations

- [Page drawing](page-drawer.md)
- [Pictures on a page](page-pictures.md)
- [Sleep screen drawing](sleep-drawer.md)
- [PNG, JPEG, and GIF decoding, scaling, and dithering](pictures.md)
- [Picture cache](picture-cache.md)
- [SVG drawing](svg.md)
- [Drawing spool](drawing-spool.md)
- [Standalone drawing and picture viewer](drawing-viewer.md)

## The library

<img src="images/brand/among-the-books.svg" width="112" align="right" alt="An astronaut standing among books on a shelf">

How the library lists the books on the card, and how Biblionaut prepares an EPUB for reading.

### The library screen

- [Library and screens](screens.md)
- [About and the license texts](about.md)
- [Titles, authors, and progress in the library](library-index.md)
- [The title of a book that has not been opened](title-reader.md)
- [Covers in the library](library-cover.md)
- [Book shelf and file lookup](book-shelf.md)
- [Reading statistics](reading-stats.md)

### EPUB parsing and styles

- [ZIP files](zip.md)
- [Decompression and checksums](inflater.md)
- [XML](xml.md)
- [Package metadata and reading order](package.md)
- [Table of contents](toc.md)
- [CSS parser](css.md)
- [Font families](css-families.md)
- [Style sheets for a document](document-sheets.md)
- [Rules and the CSS cascade](css-cascade.md)
- [Computed element styles](element-styles.md)
- [Text blocks](document-blocks.md)
- [Combining marks](mark-composer.md)
- [Case conversion](text-caser.md)

### Book import and storage formats

- [Book importer](book-importer.md)
- [Chapter import](chapter-import.md)
- [Import memory budgets](memory-budgets.md)
- [Bundle format and creation](bundle.md)
- [Chapter segments](segment.md)
- [Contents index](contents-index.md)
- [Saved contents locations](contents-places.md)
- [Shelf importer](shelf-importer.md)
- [Foreground imports](foreground-import.md)
- [Sharing page memory with the importer](import-memory.md)
- [Importing chapters ahead](import-ahead.md)
- [Choosing the next chapter to import](import-ahead-chooser.md)

## Devices and development

<img src="images/brand/lift-off.svg" width="112" align="right" alt="A rocket lifting off from an open book">

How to build and install Biblionaut, what works on each device, and how to test a change.

### Development, tools, and testing

- [Building the simulator, host tools, and firmware](building.md)
- [Architecture and source tree](architecture.md)
- [Command-line tools and scripts](tools.md)
- [Local checks and CI](checks.md)
- [Diagnostics, traces, and crash reports](diagnostics.md)
- [Measuring application turns](turn-timing.md)
- [Measuring responsiveness on the X4](x4-responsiveness.md)
- [Timing work in the book viewer](viewer-work-timing.md)
- [Summarizing trace timings](trace-summary.md)
- [Summarizing page memory](trace-memory.md)
- [Finding slow application turns](slow-turns.md)
- [Measuring page memory on the X4](memory-transitions.md)
- [Book viewer diagnostics](viewer-diagnostics.md)
- [Fuzz testing](fuzzing.md)
- [Testing with real books](real-books.md)
- [Measuring desktop reading workloads](desktop-workloads.md)
- [Import and layout costs](costs.md)
- [Rendered pages and screen comparisons](drawn-pages.md)

### Devices, hardware, and simulation

- [Device comparison and unsupported models](devices.md)
- [Display, buttons, and desktop simulation](panel-and-buttons.md)
- [SD card, file access, and storage checks](storage.md)
- [Battery, sleep, and power checks](power.md)
- [Calibrating the battery gauges](battery-calibration.md)
- [The clock that keeps the date](wall-clock.md)
- [LilyGo T5 S3 Pro Lite](t5.md)
- [M5Stack PaperS3](papers3.md)
- [Metalio E-Ink 4 Plus](metalio4plus.md)
- [Eegoread A4 and A4 Lite](eegoreada4.md)
- [Metalio E-Ink 4](metalio4.md)

### Testing books and performance on a device

- [Finding books on a card](book-walk.md)
- [Reading EPUB files](book-check.md)
- [Importing books](import-check.md)
- [Timing paragraph layout](layout-check.md)
- [Timing page layout](pages-check.md)

## Name and logos

- [Name, logos, and colors](brand.md)
