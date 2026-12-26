# Sharing page memory with the importer

The [foreground import](foreground-import.md) and [import ahead](import-ahead.md) share one importer.
`reader::ImportMemory` coordinates its allocations with the buffers that `PageMemory` owns or manages.
The viewer passes references for each operation.
It keeps no extra copy of the allocation state.

## Reader workspace

On a device without PSRAM, the shell owns a `ReaderWorkspace` that outlives the shelf and book viewer.
After the panel starts, `PageMemory` tries to reserve two blocks for the smaller import budget.
On the X4 and X3 the two blocks take 110,492 and 61,701 bytes of heap, including alignment padding, as calculated with the ESP32-C3 compiler.
The device cannot supply their combined size in one block.
If either reservation fails, the viewer releases any block it acquired and uses individual heap allocations.
Even if both fit, there must still be room for the letters and the page's picture records.
The picture records include a fixed buffer for the `scans.tmp` path so constructing them needs no further allocation.
If startup fails with the workspace, the viewer stops the drawer and finder, returns the letters and both blocks, and retries once with individual allocations.
The panel receives its pointers only after startup succeeds.
A device with PSRAM keeps its separate page and import allocations.

| Use | First block | Second block |
| --- | --- | --- |
| Reading | Picture decoding | Layout, painter, picture buffers, scaling sums and a separate EPUB check |
| Importing | Importer, XML, chapter work, paths and picture sizes | Inflate window, package and rules, character set |

Until the first picture, the glyph source can borrow the entire first block when it is free.
For the first picture, `PrepareDecoder` splits off the ZIP window, entry reader and picture or drawing maker as a scratch region.
[Section numbering](section-pages.md) borrows this space between decodes.
Neither the decoder nor the importer can take the space while a borrower is live.
Switching back from an import restores the original unsplit region.

Each block fits the larger of its two layouts, including alignment padding.
The page width determines how much space the decoder and scaler need.
While importing, the paths and the picture-size reader share 18,975 bytes of the first block, which hold the largest table of paths ([Importing a book](book-importer.md)).
On the X4 and the X3 that makes the import layout of the first block about 8 KB larger than the picture decoder's, so the import layout sets the size of the block.
The panel, letters and small pictures already on the page stay outside both blocks.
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
It can then release the finder, drawer and picture buffers while keeping the panel and letters for a note.

If the first attempt fails or the panel still needs the page, an import ahead stops.
A foreground import can show a note, wait for the panel to finish reading it, release the remaining buffers and retry once.
The viewer owns the note and decides when the panel has finished with it.

## Returning to the page

`ShelfImporter::EndAndRestore()` frees the importer before calling `ImportMemory::Restore()`.
If the viewer kept its buffers, the callback has nothing to do.
Otherwise `PageMemory` restores the letters and panel before restarting the finder and drawer.
The viewer stops if any of these allocations fail.
It loads picture buffers on demand.

The `BookViewer` tests exercise both allocation paths, cancellation, sleep and a failure while restoring the drawer.
The `ReaderWorkspace` tests also force a startup failure after reservation, reopen illustrated books and decode a new picture after each of several imports.
[Measuring page memory on the X4](memory-transitions.md) describes the reports for each step.
