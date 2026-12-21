# Sharing page memory with the importer

The [foreground import](foreground-import.md) and [import ahead](import-ahead.md) share one importer.
`reader::ImportMemory` coordinates its allocations with the buffers that `PageMemory` owns or manages.
The viewer passes references for each operation.
It keeps no extra copy of the allocation state.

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
[Measuring page memory on the X4](memory-transitions.md) describes the reports for each step.
