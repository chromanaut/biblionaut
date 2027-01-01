# Sharing page memory with the importer

The [foreground import](foreground-import.md) and [import ahead](import-ahead.md) share one importer.
`reader::ImportMemory` coordinates its allocations with the buffers that `PageMemory` owns or manages.
The viewer passes references for each operation.
It keeps no extra copy of the allocation state.

## Reader workspace

On a device without PSRAM, the screen switcher owns a `ReaderWorkspace` that outlives the shelf and book viewer.
After the panel starts, `PageMemory` allocates 16 KiB for the page's [bitmaps](page-pictures.md#boxes-and-bitmaps) (`PageMemory::BitmapBytes()`), then tries to reserve three blocks for the smaller import budget.
On the X4 and X3 it requests about 110.6, 57.4, and 4.3 KB, including alignment padding, as calculated with the ESP32-C3 compiler.
ESP-IDF's heap rounds each request up to one of its size classes, so the blocks occupy 114,688, 59,392, and 4,352 bytes.
The memory for bitmaps fills a size class exactly.
The device cannot supply the three blocks as one.
Keeping the smallest block separate lets it fit in a gap that would be too small for the memory for bitmaps.
The page's picture records include a fixed buffer for the `scans.tmp` path so constructing them needs no further allocation.
If any allocation fails during startup with the workspace, the viewer stops any borrowers, releases the memory for bitmaps and any blocks it acquired, and retries once with individual allocations.
The panel receives its pointers only after startup succeeds.
A device with PSRAM keeps its separate page and import allocations.

| Use | First block | Second block | Small block |
| --- | --- | --- | --- |
| Reading | Picture decoding | Layout, painter, picture buffers, scaling sums, and a separate EPUB check | EPUB file block for pictures |
| Importing | Importer, XML, chapter work, paths, and picture sizes | Inflate window, package, and rules | Character set |

Until the first picture, the glyph source can borrow the first block when it is free.
For the first picture, `PrepareDecoder` splits off the ZIP window, entry reader, and picture or drawing maker as a scratch region.
[Section numbering](section-pages.md) borrows this space between decodes.
Neither the decoder nor the importer can take the space while a borrower is live.
Switching back from an import restores the original unsplit region.
Once the page's pictures are made, the [font worker](fonts.md#built-in-font-partition) can join the two parts of the first block again, because it works in the whole block.
`RejoinPrimary()` checks that both regions are free and that the workspace is in page use before it joins them.
The panel can still read cached rows from the second block.
The next decode splits the first block again.

Each block fits the larger of its two layouts, including alignment padding.
The page width determines how much space the decoder and scaler need.
`WorkspaceSizesFor()` (`reader/workspace_sizes.h`) adds up what every borrower needs, and `PageMemory` passes the sizes to `ReaderWorkspace::Reserve()`.
The workspace itself includes none of its borrowers, so the importer, the shelf, and the library's index can use it without depending on the pieces that draw pages.
A borrower must not include `workspace_sizes.h`, which includes all of them.
While importing, the paths and the picture-size reader share 18,975 bytes of the first block, which hold the largest table of paths ([Importing a book](book-importer.md)).
On the X4 and the X3 that makes the import layout of the first block about 8 KB larger than the picture decoder's, so the import layout sets the size of the block.
The [measurement cache trial](render-check.md#reusing-measurements-on-x4) can borrow 2 KiB of this difference or 3 KiB for the [larger snapshot](render-check.md#pages-with-many-distinct-glyphs).
`PageCache()` grants the request only while the first block is idle in page mode and the remaining space meets both the decoder and caller minimums.
It clears the bytes on the first grant.
The cache stays separate from the scratch and decoder regions even when `RejoinPrimary()` joins them again.
Each operation reacquires the same bytes.
Switching to import discards the grant and restores the full block to the importer.
The reservation size stays the same.

On the X4 the 3 KiB snapshot leaves 107,732 bytes in the joined first block.
A font request reserves a 28 KiB stack, a 96-byte task control block, and 11,776 bytes for layout and outlines, leaving at least 64 KiB for FreeType after alignment.
When the cache can supply measurements, the worker first uses 8 KiB of the same stack to try layout.
If the reader needs the SD snapshot, it releases the worker before reading the file and retries layout in the same space.
Only a remaining miss needs the full task, which reuses the stack and control block after the probe stops.
The 8 KiB used for kerning and layout scratch becomes the pixel buffer during drawing.
An SD glyph transfer uses the idle first block too, releasing its 5,632 bytes before a drawing task can start.
The reader keeps the page’s glyph handles and ink outside this block because the panel may still need them during a decode.

The panel's memory and the memory for bitmaps, which holds the small pictures already on the page, stay outside the workspace.
The workspace keeps the EPUB check separate so the shelf can repeat the check while the page buffers stay live.
While the library shows, no book opens, so its [index](library-index.md) borrows that space for the rows of a page.
The library also reads the titles of new books in the first block ([The title of a book that has not been opened](title-reader.md)), so the viewer frees its picture buffers as it leaves for the library.
The library then makes the [covers of the page](library-cover.md) with the same buffers.
In the second block, the picture buffers have a region of their own (`PictureBuffers()`), because the viewer frees them while the layout and the painter keep theirs, and a region reuses its space only once all of it is free.

Each owner destroys its objects before it returns their storage.
A region rewinds when its last owner releases it.
A change of use fails while any owner still holds storage.
An allocation that does not fit fails within the region.
The [importer](book-importer.md) keeps the book's paths while adding chapters.
If the picture-size reader cannot fit beside them, it uses the XML parser's memory after the document ends.

## Making room

When the importer fits beside the viewer, both keep their buffers.
On a device without enough memory, the viewer first checks that the panel has stopped reading the page.
It can then release the finder, drawer, and picture buffers, and keep the panel's memory and the memory for bitmaps so that it can draw a note.

If the first attempt fails or the panel still needs the page, an import ahead stops.
A foreground import can show a note, wait for the panel to finish reading it, release the remaining buffers, and retry once.
The viewer owns the note and decides when the panel has finished with it.

## Returning to the page

`ShelfImporter::EndAndRestore()` frees the importer before calling `ImportMemory::Restore()`.
If the viewer kept its buffers, the callback has nothing to do.
Otherwise `PageMemory` allocates the memory for bitmaps and the panel's memory again before it restarts the finder and the drawer.
The viewer stops if any of these allocations fail.
It loads picture buffers on demand.

The `BookViewer` tests exercise both allocation paths, cancellation, sleep, and a failure while restoring the drawer.
The `ReaderWorkspace` tests check how the workspace divides its blocks, and that it rejects sizes that do not fit in them.
They also force a startup failure before and after the reservation, reopen illustrated books, and decode a new picture after each of several imports.
[Measuring page memory on the X4](memory-transitions.md) describes the reports for each step.
