# Book viewer diagnostics

The [book viewer](book-viewer.md) measures each step of a page turn.
`reader::ViewerDiagnostics` formats those measurements for the trace stream.
It borrows the page and the drawing state only while writing the lines.

## When the viewer reports

- The viewer reports the pictures when it has made or abandoned them.
  For a page drawn ahead, it waits until the reader requests the page.
  This includes a page whose own pictures and their records stay in memory during an import, even after the viewer closes the EPUB.
  It also reports the cover before the sleep drawer places it.
  Only the first report that finds the EPUB gives its path, until the next book opens.
- Once a refresh finishes, the viewer reports the page, note, or empty screen, then the panel times and anything left out.
  A note uses no counts from the previous page's drawer.
  Time spent before a press stays separate from the time after it.
- The viewer reports the font faces only when their number changes.
- At trace level 3 it also records [heap samples](memory-transitions.md) when the viewer lends memory and takes it back.

The viewer still records the page reached and keeps the reading position.
The trace stream can drop a line without changing those decisions.

## Checks

The `BookViewer` tests check the text and order of reports for page turns, notes, work ahead, and pictures.
They also check that reversing a turn leaves the last page shown as the last page reported.
