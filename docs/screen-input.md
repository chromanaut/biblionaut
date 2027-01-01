# Screen input

The reader can press a button or touch the page while the panel is still refreshing.
`ui::ScreenInput` (`ui/screen_input.h`) recognizes the gestures of a finger, and queues presses, taps, and swipes in order until a screen can act on them.
The queue holds at most `kCapacity` entries.
A full queue rejects a new press and keeps the older entries.

The [book viewer](book-viewer.md), the [library](screens.md#the-library), and the [settings beside it](screens.md#the-settings-beside-the-library) each have a `ScreenInput`.
The screen decides when to take a press from the queue, and what the press does.
A queued tap keeps its position instead of an action.
Its meaning depends on what the panel shows when the screen takes it from the queue, such as a page of the book or the menu.
The book viewer logs touches with `ui::LogTouch()`, in lines that begin with `book` or `footnote`.

## From an event to a press

The book viewer passes each event through these steps, and stops at the first step that uses the event:

1. **`FollowEdge()`** follows a finger that landed on the top edge of a book's page, where a swipe down opens the menu.
   If the finger swipes, `FollowEdge()` returns a swipe with the position and the time of the landing, and ignores the finger until it lifts.
   If the finger lifts without a swipe, `FollowEdge()` returns a tap.
   If a second landing arrives first, the touch panel did not report the lift.
   `FollowEdge()` then returns the first landing as a tap, and the viewer still has to handle the second.
2. **`FollowMenu()`** recognizes taps and swipes in a menu ([Gestures in a menu](menus.md#gestures-in-a-menu)).
   This step comes before the next step, so that a swipe to go back does not also move a slider.
3. **A page of controls** takes the event directly if the panel has shown the page and the queue is empty.
   A slider can then follow the finger while the panel refreshes ([Controls](controls.md#a-page-of-controls-on-a-screen)).
4. **`Read()`** converts a button's press or a finger's landing into a `ScreenPress`, which the viewer adds to the queue.
   On a book's page, `Read()` instead keeps a landing on the top edge for `FollowEdge()`.

The library and its settings have no book page, so they omit the first step.
The library also has no page of controls.

Two events need an explanation:

- **`kTouchCancel`** means that the touch driver has lost the finger, for example because a second finger touched an [A4](eegoreada4.md#touch).
  `ScreenInput` then discards an incomplete tap, and a slider keeps its last value.
- **`kBezelTap`** comes from a key that opens the menu, such as the [T5's face button](t5.md#the-buttons-and-touch) or the Menu button of the [Metalio E-Ink 4 Plus](metalio4plus.md#the-keys-and-the-touch-panel).
  The key opens the menu from a book's page or from the end of the book, and does nothing in an open menu or in the library.
  If the reader holds the key, the event is `kBezelHold`, and the application switches the front light.

## Taps that came too early

The reader aims a tap at what the panel shows when the finger lands.
After a press that changes the menu, the screen therefore leaves the next tap in the queue until the panel shows the change.

A swipe needs one more rule, because the touch panel can report one swipe as two contacts if it loses the finger for a moment.
The second contact then looks like a tap on the new page or list.
The screen therefore calls `SwipedTo()` when a swipe opens the menu, changes the menu, or goes back.
`DiscardEarlyTap()` then discards taps that landed before the panel first showed the result, even if the finger lifted later.
Taps count again as soon as the panel shows the result in black and white, before it adds the grays.
`DiscardEarlyTap()` never discards a button's press or a swipe.

The book viewer applies the same rule at [the end of the book](book-viewer.md#the-end-of-the-book).
A reader who taps twice to turn two pages there means the second tap for a page, not for a row of the list that appears.

If a screen closes, the next screen receives the presses and taps that are still in the queue (`NextInput()`), but not the swipes.

## When the panel fails

The screen empties the queue with `ClearQueue()`, and the next press or tap restarts the panel.
`ClearQueue()` does not forget a finger on the top edge, so that finger can also restart the panel when it lifts.

## Tests

`tests/unit/ui/screen_input_test.cpp` tests the class without a screen.
The tests of the viewer, the library, and the screen switcher check what each screen does with the presses.
