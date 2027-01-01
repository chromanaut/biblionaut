# Screen input

`ui::ScreenInput` (`ui/screen_input.h`) tracks gestures on reading pages and menus and queues up to sixteen presses, taps, or swipes in arrival order.
The [book viewer](book-viewer.md) decides when to take them and which page a press requests.
The [menu](book-menu.md) interprets a touch using the controls it has shown.
A screen names itself as it logs a touch (`ui::LogTouch()`), so each line says which screen took it.
The [library](screens.md#the-library) has a `ScreenInput` of its own, in which its presses, taps, and swipes wait for the panel.
It has no page to turn, so it uses neither `FollowEdge()` nor the taps of a reading page.

## Following a finger

The viewer calls `FollowEdge()` before passing an event to live controls.
A finger that starts a swipe on a page still belongs to that gesture when the menu opens.
The swipe keeps the place and time of the first touch.
Later moves and the lift produce no further press.
If a second touch arrives before the first finger has swiped or lifted, the first landing becomes a tap and the second touch still needs handling.

A `kTouchCancel` event discards a pending edge tap and ends a drag at its last accepted value.
The [A4 and A4 Lite](eegoreada4.md#touch) use it when the controller can no longer follow one finger unambiguously.
A `kBezelTap` opens the menu from a book page on either model, the [T5](t5.md#the-buttons-and-touch) and the [Metalio](metalio4plus.md#the-keys-and-the-touch-panel).
The T5 face button and the Metalio Menu button share the same tap and hold logic (`hw/menu_light_key.h`).
The application handles their `kBezelHold` as a light shortcut.
A second bezel tap cannot select a menu item.

The viewer sends events directly to an active control page when the queue is empty and the panel is working.
Otherwise `Read()` turns a button press or a landing into a `ScreenPress`.
On a reading page, only a landing on the top edge waits for a possible swipe.
`FollowMenu()` checks for a [Back gesture](menus.md) before a touch can select an item or adjust a control.
Menu and library lists wait for lift before selecting a row, even when all rows fit on one page.
A drag of at least one tenth of the width or height cancels the tap, even if the finger moves back.
A live slider still follows the finger immediately outside the left edge.
On paged lists, `MenuFinger` also checks for vertical swipes anywhere on the list.
The viewer queues the direction so a swipe that arrives during a refresh can turn the next page of the list.
A queued swipe cannot select a book when the library opens.
A tap on a failed panel asks the viewer to restart it immediately.

## Waiting for the panel

A full queue keeps its oldest presses and rejects the new one.
A queued tap retains its coordinates until the viewer takes it for a page, passes it to the menu, or hands it to the library.
When a menu choice changes the items on the screen, the next tap waits for the new items to be shown.

A swipe can reach the application as two contacts if tracking briefly breaks.
When a swipe opens the menu, changes the list, or goes Back, `ScreenInput` ignores a tap that landed before the new picture appeared.
It compares the original landing time with `shownAtUs` from the first refresh, even if the finger lifted later.
A tap at that instant or during the gray pass counts.
Button presses and additional swipes still queue.
The same rule applies when a swipe turns a page of the library.
It also applies when a press finds [the end of the book](book-viewer.md#the-end-of-the-book), so that a second tap for the next page cannot choose a row there.

Clearing queued presses after a panel failure leaves a finger already on the edge free to request a restart when it lifts.

## Tests

`tests/unit/ui/screen_input_test.cpp` covers wraparound, overflow, a swipe that ends in the menu, a missing lift, and a finger still down during a panel failure.
The viewer, library, and screen switcher tests check the resulting page, menu, and library actions.
