# Controls

A page of controls is a page of sliders and options that a screen shows apart from its own pages, as it shows a menu's lists (`ui/controls.h`).
Each control holds a value from 0 to its most, and the screen reads the value after each change.
The page works the same way on every device: the actions set it on a device with buttons ([Actions and menus](menus.md)), and a finger sets it on a device with a touch panel.
The book viewer's menu has two such pages: one for the text of a book, with both kinds of control ([The Text page](book-menu.md#the-text-page)), and one for the front light, with a slider for its brightness and, where the light has two colors, one for its warmth ([The light](book-menu.md#the-light)).
The controls viewer shows such a page by itself, for trying the controls on a panel apart from the screens that use them (below).

## A page of sliders and options

`ui::ControlPage` acts on a page of at most eight controls, which belong to the screen.
It knows nothing about drawing.
A slider stands for a value along a track, and an option for one of a few choices, which the screen names.

| Action | Button on an X4 | What it does |
|---|---|---|
| Previous, next | Up, Down | Marks the control above or below, wrapping around the page |
| Next chapter, previous chapter | Right, Left | Raises or lowers the marked control by its step |
| Select | Confirm | Marks the next control, wrapping around |
| Back, menu | Back | Leaves the page |

On a page with one control, such as the light's, there is no other to mark, so Up raises it and Down lowers it as well.
A step past either end of a slider stops at that end, and a step past the last choice of an option goes on to the first.

A device may have no buttons for Left and Right, as the Metalio E-Ink 4 Plus has none ([The Metalio E-Ink 4 Plus](metalio4plus.md)).
For such a device, a screen has the select action change the marked control instead (`ControlPage::Select::kChange`): it raises the control, and from its most begins again at 0.

On a touch screen, tap **−** or **+** beside a slider to lower or raise its value by one.
The buttons stop at the ends, even when the physical buttons take larger steps.
Each tap changes the value once.
When Back is visible, taps in the leftmost tenth of the screen wait for the finger to lift.
Swiping right from that edge activates Back without pressing **−** or changing the slider.

A finger that lands on the track marks the slider and sets it to the value under the finger.
Each of the finger's moves sets the slider again, wherever on the page the finger has slid, and the finger's lift lets the slider go.
So a tap sets a slider where it lands, and a drag follows the finger.
A finger that lands on an option's row marks the option and goes on to its next choice, from the last to the first.
A finger that lands on Back in the title bar leaves the page.
A drag that starts on the track can reach either end by sliding over the adjacent button.

The touch panels of the T5, PaperS3, Metalio E-Ink 4 Plus, Metalio E-Ink 4, Eegoread A4, and A4 Lite report a finger's landing, its moves, and its lift ([The buttons and touch](t5.md#the-buttons-and-touch)).
The application passes these events to the active screen.

## How the page is drawn

The menu drawer draws a page of controls as it draws a list (`MenuDrawer::DrawRows()`, [Drawing a menu](menus.md#drawing-a-menu)): under a title bar, with Back at its right on a touch screen, and over a strip that says what each button does on a device with a row of them below the page.
Each control has a row, with its label at the left, its value at the right, and, for a slider, its track below them.
On a touch screen the row of an option is as high as that of a menu's item, so that a finger can hit it ([Drawing a menu](menus.md#drawing-a-menu)).
The track is a thin line, thick from its start to the knob, and the knob is a block of ink centered where the value lies along the track ([The parts of a page](page-parts.md)).
On touch screens, the drawer places a boxed minus to the left of the track and a boxed plus to its right.
Each button responds across the full height of its end of the row, up to halfway through the gap beside the track.
Devices with a physical button row keep the full-width track.
The marked control's row has an outline, as a list's marked row has.
Below the rows, a page may have a sample paragraph that shows what its controls choose (`ui::TextSample`), in as many lines as fit.
The drawer leaves out a row that would not fit on the page.
It returns where it drew each row and its track (`PartSpots`, [Where a finger acts](page-parts.md#where-a-finger-acts)), from which the page finds the control a finger is on and the value under it.

## A page of controls on a screen

`ui::ControlSession` (`ui/control_session.h`) holds what a screen needs to show a page of controls in place of its menu's list, and to act on what the reader does there.
It is to a page of controls what `MenuSession` is to a menu ([A menu on a screen](menus.md#a-menu-on-a-screen)), and it shares the menu session's page: a finger that touches either brings Back to both, and hides the mark until a button is pressed.
A menu with such pages has both sessions, and passes each press to the one that is open ([A menu with pages of controls](#a-menu-with-pages-of-controls)).

- **`Open()`** opens a page with its controls, at most four of them.
  The screen gives each page a number, as it does each list, and asks which one is open with `Shows()`.
- **`Take()`** acts on a press that waited for the panel ([Screen input](screen-input.md)).
  A touch is then a tap, because the finger has lifted since.
  A swipe to the right from the left edge leaves the page where Back is drawn.
- **`TakeEvent()`** acts on an event as it comes, once the panel has shown the page (`TakesEvents()`), so that a slider follows a finger while the panel refreshes.
- **`Draw()`** draws the page with the texts that the screen gives it, and keeps where its parts are.
  A page of one control has no mark, and the strip has no hint for moving it.

`Take()` and `TakeEvent()` return what happened (`ControlSession::Done`):

- which control changed or was let go of, which is the slider that a finger holds even where a button has marked another;
- whether the reader has left the control there (`settled`), which a slider under a finger is not until the finger lifts;
- whether the page is due to be drawn again (`redraw`), which waits for the same lift.

The screen decides what each control sets, when the panel is ready for a press, and when to draw.
A session takes 392 bytes of memory, most of them for where the page's parts are, and about 1.6 KB of flash, as compiled for the device.

## A menu with pages of controls

`ui::ControlMenu` (`ui/control_menu.h`) is a menu some of whose items open a page of controls in place of its list.
It has a `MenuSession` for the lists and a `ControlSession` for the page, and it decides which of the two a press goes to and which is drawn.
The [book viewer's menu](book-menu.md) has one, for its Text page and the light's.

The screen implements `ui::ControlMenuSource`: what the lists hold, as for any menu ([A menu](menus.md#a-menu)), and for each page its title, the text of each row, what Back does there (`PageLeave()`), and what a change sets (`PageDid()`).
To open a page, the screen calls `Page().Open()` when the reader chooses the item, and Back on the page returns to the list.

- **`Take()`** acts on a press that waited for the panel, on the page or the list that is open, and returns what the menu did.
  The screen draws the menu again where that is anything but nothing.
- **`TakeEvent()`** acts on an event as it comes, while the panel shows a page of controls (`TakesEvents()`).
  Such an event changes the menu while the panel may still refresh, so the menu keeps that it has changed (`Changed()`), and says when it is due to be drawn (`RedrawDue()`): once no finger holds a slider.
  A screen that changes what the menu says in another way, such as a key that sets the light, reports it with `NoteChange()`.
- **`Draw()`** draws the page or the list that is open, with the sample that the screen gives it below the rows of a page.
- **`Close()`** closes the menu and its page.

The screen logs what it draws and the touches it acts on, because what a line names depends on the screen.
A `ControlMenu` takes 884 bytes of memory, both sessions included, and its own code about 1.1 KB of flash, as compiled for the device.

## The controls viewer

The controls viewer shows a page of two sliders that set nothing, in place of the test pattern (`trials/controls_viewer.h`).
Light runs from 0 to 100 in steps of 5, and starts at 50; Warmth runs from 0 to 10 in steps of 1, and starts at 5.
On a device with a row of buttons below the page, Confirm marks the next slider.
A device without that row may have no Left or Right, so there Confirm changes the marked slider (`ControlPage::Select::kChange`, above).
The menu drawer draws the page, with Back in the title bar once a finger has touched the panel.
On the desktop, set `BN_CONTROLS` to an image that `bn-font` made, and `BN_DEVICE=t5` for a device with a touch panel, where a click or a drag in the window is a finger ([The desktop's window](panel-and-buttons.md)):

```
BN_DEVICE=t5 BN_CONTROLS=courier.bnfn ./build/window/app/desktop/biblionaut-desktop --window
```

On a device, a firmware built with the viewer draws the page in the faces of the image in its `fonts` partition ([Fonts on a device](fonts.md#fonts-on-a-device)).
It does not use the card.

```
tools/idf --board t5 -DBN_CONTROLS_VIEWER=ON build flash        # back to normal: -DBN_CONTROLS_VIEWER=OFF
```

The viewer draws the page again after each press that changes it, once the panel is free, with a fast refresh; every fifteenth is a half refresh, as for a page turned (`GlyphPanel::kHalfEvery`).
While a page's refresh has not begun, the viewer abandons it for one with the newer values.
While a finger holds a slider, the viewer draws nothing, and draws the page once when the finger lifts.
A refresh during a drag would leave a trace of the old knob, could fall on the fifteenth and flash the whole page, and on a real panel would show the value too late to steer by.
A screen whose slider sets something the person sees or feels at once sets it at each move instead, and draws the page when the finger lifts, as the book viewer's page for the front light does ([The light](book-menu.md#the-light)).

The viewer logs each change from a physical button or a tap on **−** or **+** immediately, and logs the final value of a drag when the finger lifts.
For each page shown, it logs the values drawn on it and the refresh that showed it; after the first page, it logs where the sliders' rows run down the page, for whoever aims a finger at them.
A drag on the simulated T5 from the middle of Light's row past the end of its track logs:

```
[     0.145791] log  controls: page shown, Light 50, Warmth 5: full refresh 130 ms
[     0.145836] log  controls: on a page 540 by 960 px, the sliders' rows run down from 118 to 271, 271 to 424
[     1.308906] log  controls: Light set to 100 by a finger
[     1.369933] log  controls: page shown, Light 100, Warmth 5: fast refresh 57 ms
```

A touch on Back logs `controls: back, to nothing`: the viewer has nothing to go back to, and the page stays.

`e2e.ControlsViewer` runs the viewer on the desktop as an X4, whose buttons step the sliders, and as a T5, whose finger drags and taps them, and checks the values that each logs and that its last page shows.
`tests/unit/ui/control_session_test.cpp` draws a page of two sliders and an option on a simulated panel, and passes it presses and a finger's events.
It checks that the page takes events only once the panel has shown it, that a drag is due to be drawn only once the finger lifts, and that the slider under a finger is the one that changes where a button marks another.
It checks that a touch that waited lifts where it landed, that Back leaves the page, that a swipe does so only where Back is drawn, and that a page of one control has no mark and no hint to move it.
`tests/unit/ui/control_menu_test.cpp` gives a menu of three items two pages of controls, and passes it presses, taps, and a finger's events.
It checks that each goes to the page or the list that is open, that the screen learns what a press did and on which page even where the press closed it, that a change is due to be drawn only once no finger holds a slider, and that the menu draws a page as `ControlSession` draws the same words.
`tests/unit/reader/controls_viewer_test.cpp` checks that the viewer logs a button's change at once while a finger holds a slider and draws it only once the finger lifts, that Confirm changes the marked slider on a device without a row of buttons and marks the next one on a device with them, that it abandons a page whose refresh has not begun for one with the newer values, that once asleep it ignores presses and fingers, and that it draws with an image that has no serif.
