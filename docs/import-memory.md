# Sharing page memory with the importer

A device without PSRAM, such as the X4, has too little memory to lay out and draw pages and to import a chapter at the same time.
So on such a device the [book viewer](book-viewer.md) frees the memory of its pages before an import, and allocates it again afterward.
It does this for a [foreground import](foreground-import.md), for which the reader waits, and for an [import ahead](import-ahead.md), which runs while the reader reads a page.
A device with PSRAM has enough memory for both.

Three classes do the work:

- **`PageMemory`** (`reader/page_memory.h`) allocates and frees the viewer's memory for pages.
- **`ImportMemory`** (`reader/import_memory.h`) frees that memory, allocates the importer, and restores the memory, in the order that an import needs.
- **`ReaderWorkspace`** (`books/workspace.h`) holds the blocks of memory that the pages and the importer use alternately.

## Reader workspace

The pages and the importer need blocks of up to about 110 KB, which are large for the X4's heap.
So the viewer reserves the memory once, when it starts, in three blocks, and keeps it.
Other code therefore cannot split this memory between two imports.
The [screen switcher](screens.md#the-screen-switcher) owns the workspace, because the library uses it too.

| Block | For pages | For an import |
| --- | --- | --- |
| First | Decoding pictures | The importer, its XML parser, its working memory, the book's paths, and the reader of picture sizes |
| Second | Layout, drop caps, the rows of pictures, and the check of an EPUB | The inflate window, and the package or the style rules |
| Small | A file buffer for the EPUB of the pictures | The set of characters in the chapter |

Each block is as large as the larger of its two uses.
`WorkspaceSizesFor()` (`reader/workspace_sizes.h`) adds up what each borrower needs, for a given page width.
Its source file includes the headers of all the borrowers, so a borrower must not include its header.
`ReaderWorkspace` knows only the sizes, so that the importer, the shelf, and the library can use it without the classes that draw pages.

The heap of the X4 cannot supply the three blocks as one allocation.
The smallest block is separate because it fits in a gap that is too small for the page's bitmaps.

### Regions

The workspace divides its blocks into *regions* (`WorkspaceRegion`).
A borrower allocates its objects in a region, destroys them, and then releases its storage.
A region reuses its space only after every borrower has released it, and an allocation that does not fit fails.
`SwitchTo()` changes the workspace from pages to imports or back, and fails while any region is in use.

Three borrowers can use the first block while it is for pages:

- **The picture decoder** calls `PrepareDecoder()`, which splits off a part of the block as the scratch region.
  The decoder uses both parts.
- **[Section numbering](section-pages.md)** uses the scratch region between two pictures.
- **The [font worker](fonts.md#built-in-font-partition)** needs the whole block.
  It can use the block before the first picture, and again after `RejoinPrimary()`, which joins the two parts once both are free.

While the font worker uses the block, the panel can still read a page's pictures, because the buffers for their rows are in the second block.

The second block has three regions for pages.
The picture buffers have a separate region, because the viewer frees them while the layout keeps its memory.
The check of an EPUB has a separate region, because the shelf may repeat it while a page is open.

While the library is on the panel, it uses the workspace too.
Its [index](library-index.md) uses the region of the EPUB check, and it [reads titles](title-reader.md) and [makes covers](library-cover.md) in the first block.
So the viewer frees its picture buffers before it opens the library.

On the X4 and the X3, an import needs more of the first block than the decoder does.
`PageCache()` lends a part of the difference to the [measurement cache trial](render-check.md#reusing-measurements-on-x4), until the next import.

### Starting

On a device without PSRAM, `PageMemory::Allocate()` runs once the panel has started:

1. It allocates the memory for the page's [bitmaps](page-pictures.md#boxes-and-bitmaps) (`PageMemory::kBitmapBytes`), which stays outside the workspace.
   This comes before the workspace, whose small block could otherwise split the last gap that is large enough.
2. It reserves the workspace.
3. It starts the page finder, the page drawer, and the page's pictures, which allocate their memory in the workspace.

If a step fails, `PageMemory` frees what it has allocated, and tries once more with separate allocations on the heap.
It passes the memory for bitmaps to the panel only after everything has succeeded.

## Making room

`ImportMemory` makes room for the importer in at most two steps, because the viewer needs some of the memory to draw a note for the waiting reader:

1. **`AllocateBeside()`** frees the memory of the page finder, the page drawer, and the page's pictures, and then allocates the importer.
   It keeps the panel's memory and the memory for bitmaps, with which the viewer draws a note.
   It fails if the panel is busy, because the panel may still be reading the page's pictures.
   On a device with PSRAM, it frees nothing, and a busy panel does not matter.
2. **`RetryWithoutPanel()`** also frees the panel's memory and the memory for bitmaps, and tries once more.

An import ahead stops if the first step fails.
For a foreground import, the viewer then shows a note, waits until the panel no longer needs the memory, and calls `RetryWithoutPanel()`.

## Returning to the page

`ShelfImporter::EndAndRestore()` frees the importer and then calls `ImportMemory::Restore()`.
If the viewer has freed memory, `PageMemory::TakeBack()` allocates it again.
It starts with the memory for bitmaps and the panel's memory, and then allocates the memory of the page finder and the page drawer.
If an allocation fails, the viewer stops, because it can no longer show a page.
The page's pictures allocate their buffers when they next need them.

[Measuring page memory on the X4](memory-transitions.md) describes how the firmware reports the free memory at each of these steps.

## Tests

```
./build/host/tests/reader_tests --gtest_filter='ReaderWorkspace.*:BookViewer.*Import*'
```

`tests/unit/reader/workspace_test.cpp` tests how the workspace divides its blocks, the failures at the start, and books with pictures that the viewer opens again after imports.
`tests/unit/reader/book_viewer_import_test.cpp` tests both steps of making room in the viewer, cancellation, sleep, and a failure to restore the page drawer.
