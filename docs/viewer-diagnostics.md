# Book viewer diagnostics

`reader::ViewerDiagnostics` (`reader/viewer_diagnostics.h`) writes the log lines of the [book viewer](book-viewer.md) about each page: how long each step took, and what the page lacks.
The viewer measures the times, and passes them with the page.
The book viewer's document shows these lines and explains them ([The cost of a page](book-viewer.md#the-cost-of-a-page)).

## When the viewer logs

- **Pictures** (`Pictures()`): when the viewer has finished making the pictures of a page that the reader has requested.
  For a page that it has prepared ahead, the viewer waits until the reader requests the page, because the viewer may still discard that page.
  The viewer also logs the cover before it shows the [screen for sleep](viewer-sleep.md).
  The path of the EPUB appears once for each book.
- **The page** (`Shown()`): when the panel has shown a page, a note, or an empty page.
  The lines give the times of the page and of the panel, and count the parts that the page lacks.
  Times in parentheses are work that the viewer did before the press.
- **Typefaces** (`Faces()`): after a page, if the number of typefaces that the fonts image holds has changed.
- **Memory** (`SampleMemory()`): when the viewer allocates, frees, or restores its memory, opens a book, or goes to sleep, in a build with trace level 3 ([Memory transitions](memory-transitions.md)).

The [trace stream](diagnostics.md) can drop lines, so no other code depends on them.

## Tests

The `BookViewer` tests in `reader_tests` check the text and the order of the lines.
