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

Three events need an explanation:

- **`kTouchCancel`** means that the touch driver has lost the finger, for example because a second finger touched an [A4](eegoreada4.md#touch).
  `ScreenInput` then discards an incomplete tap, and a slider keeps its last value.
- **`kBezelTap`** comes from a key that opens the menu, such as the [T5's face button](t5.md#the-buttons-and-touch) or the Menu button of the [Metalio E-Ink 4 Plus](metalio4plus.md#the-keys-and-the-touch-panel).
  The key opens the menu from a book's page or from the end of the book, and does nothing in an open menu or in the library.
  If the reader holds the key, the event is `kBezelHold`, and the application switches the front light.
- **`kHold`** comes after the press of a button that stays down.
  Only a list of several pages uses it, to [skip pages](menus.md#skipping-pages), and `FollowMenu()` drops it elsewhere.
  `Read()` converts it into a `ScreenPress` of its own, which waits in the queue behind the button's press, so the reader can also skip pages while the panel refreshes.
  If a touch or another button's press came in between, `Read()` drops the hold.
  If a book's page takes the button's press from the queue, `PopForPage()` also removes the hold.

## Early presses

The reader aims a tap at what the panel shows when the finger lands.
A refresh takes long enough for a second tap, and that tap must not choose an item from a list that the reader has not seen.
The touch panel can also report one swipe as two contacts if it loses the finger for a moment, and the second contact then looks like a tap.
`ScreenInput` therefore drops a tap that landed before the panel first showed the list or the page that the tap would act on.

If the reader has chosen a page, such as an entry of the contents, the buttons that turn pages are also too early until the panel shows that page.
They would leave the page before the reader has seen it.
The [note that a chapter is being prepared](book-notes.md) does not count as the page.

| Next list or page | Presses dropped until the panel shows it |
|---|---|
| The menu, another list, another page of a long list, or a page of controls | Taps |
| [The end of the book](book-viewer.md#the-end-of-the-book) | Taps |
| The library, Settings, or Stats | Taps |
| The same page of the book again, after the menu, a footnote, or the library closes | Taps |
| The page of a contents entry, or a footnote | Taps, and the buttons that turn pages |
| The first page of a book, also when the device starts or wakes | Taps, and the buttons that turn pages |

The same applies to the page that a screen shows after a failed panel has started again.

All other presses count, however soon they follow the previous one:

- **A tap or a button that turns a page of the book**, even into the next chapter.
- **Another tap on the same page of controls**, such as on a slider's **+**, because only the value changes.
- **A button in a menu.**
  Down twice and Confirm choose the second item below the mark, even if the panel has not shown the mark there yet.
- **Confirm and the menu key** while a chosen page is pending.
- **A swipe**, because the reader does not aim it at an item.

**Back** has its own rule on a book's page, where it opens the library.
The viewer ignores it while the panel still shows the menu or the library that the reader has left (`BookViewer::TakeWaiting()`), because the press was for that screen.

The screen and its `ScreenInput` divide the work:

- **`DropTapsUntilShown()`** and **`DropTapsAndTurnsUntilShown()`** begin to drop presses.
  The screen calls one of them when it is about to show another list or page.
  `MenuSession::Draw()`, `ControlMenu::Draw()`, and `BookMenu::Draw()` return whether they drew another list or page than before.
- **`Shown()`** takes the time at which the panel showed the page (`GlyphPanel::ShownAtUs()`).
  The panel then shows the page in black and white, so a tap during the gray pass counts.
  If the screen draws the same page again, for example to add the covers in the library, the first time stays.
- **`Ready()`** drops the early presses at the head of the queue, each with its hold, and returns whether a press is left.
  The screen calls it before each press that it takes, because one press can decide whether the next is early.
  For example, Confirm can open the menu while a chosen page is pending, and Down then moves the mark instead of turning the page.

The time of a tap is the time of its landing, even if the screen acts when the finger lifts.
The log does not show a dropped press, and the panel still shows the grays as if the press had not come.

If a screen closes, the next screen receives the button presses that are still in the queue (`NextInput()`), but not the taps, the swipes, and the holds, because the reader made those on the previous screen.

## When the panel fails

The screen empties the queue with `ClearQueue()`, and the next press or tap restarts the panel.
`ClearQueue()` does not forget a finger on the top edge, so that finger can also restart the panel when it lifts.

## Tests

`tests/unit/ui/screen_input_test.cpp` tests the class without a screen.
`tests/unit/reader/early_presses_test.cpp` tests early presses on the real screens.
It taps twice on everything that opens a list, a screen, or a page, and presses the buttons before each page that the reader can choose.
It also makes random presses, and then checks that a tap and a button still turn the page.
The tests of the viewer, the library, and the screen switcher check what each screen does with the presses.
