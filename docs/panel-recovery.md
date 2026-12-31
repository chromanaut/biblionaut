# Panel recovery in the book viewer

When the panel fails, the [book viewer](book-viewer.md) applies pending menu choices and closes the menu.
It drops queued input and discards work ahead that depended on the panel.
An import already under way can continue.

## The next press

`reader::PanelRecovery` decides whether a press was waiting before the menu closed.
A queued press or a reader's request waiting for the current page counts.
A request from the tour does not.
A waiting press asks for a restart without starting a new timing measurement.
A fresh press supplies its own time.

Closing the menu can change the destination.
Recovery keeps a book selection, a contents entry, or a request to lay out the page again.
Otherwise it asks to return to the page.
A second failure, such as a page failing after an import notice failed, keeps an earlier selection.

## Trying again

Each attempt uses up one press.
If the controller fails to start, the viewer waits for another press.
A successful restart returns the destination and the press to the viewer and clears the recovery state.
Sleep takes precedence over restarting the failed panel.

The `PanelRecovery` tests check overlapping failures and the effect of a queued press.
The `BookViewer` tests exercise the controller, a refresh that never begins, one that never ends, imports, the menu, and sleep.
