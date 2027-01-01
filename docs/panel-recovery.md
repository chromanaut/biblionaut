# Panel recovery in the book viewer

When the panel fails, the reader cannot see what a press does.
So the [book viewer](book-viewer.md) waits for a press, restarts the panel, and then shows a page again.
`reader::PanelRecovery` (`reader/panel_recovery.h`) remembers which page to show, and whether a press has requested the restart.

The viewer restarts the panel only after a press, because each attempt can leave the panel's drive voltages on until the driver stops waiting for the controller.

## When the panel fails

`BookViewer::PanelFailed()` applies the choices that the reader has made in the menu, and closes the menu.
It drops the queued input, and discards the page that the viewer has drawn ahead.
An import of a chapter continues.

If the reader pressed a button before the failure and the viewer has not handled the press, that press also requests the restart.
`PressWaiting()` checks for such a press before the menu closes, because closing the menu can also set a request.
A request from the [tour](book-tour.md) does not count as a press.

After the restart, the viewer shows the page that the panel failed to show, or the page that the menu covered.
If the reader has just chosen a book or an entry of the table of contents, or has changed the layout, the viewer shows the result of that choice instead.
The panel can fail twice before a restart: while it shows the note about an import, and again when the viewer shows the page after the import.
`PanelRecovery` then keeps the choice from the first failure, unless the reader has made a new one.

## Restarting

The next press of any button, or the next touch, calls `Request()`, and the viewer tries to restart the panel once.
If the attempt fails, the viewer waits for another press.
If the attempt succeeds, `Tried()` returns the page to show and the press.
The viewer measures the time from the press until the panel shows the page, but not for a press that came before the failure.

If the device goes to sleep while the panel is down, the viewer saves the reading position and does not restart the panel.

## Tests

```
./build/host/tests/reader_tests --gtest_filter='PanelRecovery.*:BookViewer.*Panel*'
```

The tests of the book viewer simulate a controller that does not start, and a refresh that does not begin or does not end.
Some of them do so during an import, in the menu, or before sleep.
