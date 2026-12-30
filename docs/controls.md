# Controls

A page of controls has sliders and options, each in a row, which the reader changes directly on the page.
A screen shows the page in place of a [menu's](menus.md) list.
The book viewer's menu has two such pages: one for the text of a book ([The Text page](book-menu.md#the-text-page)), and one for the front light ([The light](book-menu.md#the-light)).

A page must work with the buttons of an X4, with the few keys of a device such as the Metalio E-Ink 4 Plus, and with a finger.
The finger is the difficult case: the value has to follow it immediately, but an e-ink panel is too slow to redraw the page for every move.
So a page of controls acts on each event immediately, and the screen draws the page again when the finger lifts.

These classes share the work:

| Class | Responsibility |
|---|---|
| `ui::ControlPage` (`ui/controls.h`) | Changes the values of the controls, and moves the mark |
| `ui::ControlSession` (`ui/control_session.h`) | Opens a page, draws it, and passes it the reader's presses and touches |
| `ui::ControlMenu` (`ui/control_menu.h`) | Combines a menu's lists with its pages of controls |
| `ui::MenuDrawer` (`ui/menu_drawer.h`) | Draws the page |

## Changing a control

A control has a value from 0 to its maximum (`Control::most`), and a step.
A slider shows the value along a track.
An option shows one of a few choices, which the screen names.

Each button produces an [action](menus.md#actions):

| Action | Button on an X4 | Effect |
|---|---|---|
| Previous, next | Up, Down | Mark the control above or below. On a page with one control, Up raises it and Down lowers it |
| Next chapter, previous chapter | Right, Left | Raise or lower the marked control by its step |
| Select | Confirm | Mark the next control |
| Back, menu | Back | Leave the page |

The mark wraps around the page.
A slider stops at its ends, and an option continues from its last choice to its first.

A device without a row of buttons below the page has only two navigation buttons, or none.
The [T5](t5.md) has Left and Right, and the [Metalio E-Ink 4 Plus](metalio4plus.md) has Up and Down.
On such a device, a finger marks a control, and every button changes the marked control (`ControlPage::MarkedBy::kFinger`).
Up raises the control and Down lowers it, like Right and Left.
Select also raises it, and sets it to 0 after its maximum.

On a touch screen:

- **The track.**
  A tap sets the slider to the value under the finger.
  A drag that starts on the track moves the slider until the finger lifts, even if the finger leaves the row.
- **− and +**, beside the track, change the slider by 1, and not by its step.
  A tap on one of them cannot become a drag.
- **An option's row.**
  A tap selects the next choice.
- **Back**, at the left of the title bar, leaves the page.
  A swipe to the right from the left edge does the same.
  A tap at the left edge therefore counts only when the finger lifts ([Gestures in a menu](menus.md#gestures-in-a-menu)).

## How the page is drawn

`MenuDrawer::DrawRows()` draws the page like a menu's list, with the same title bar and the same strip of hints over a row of buttons ([Drawing a menu](menus.md#drawing-a-menu)).
Each control has a row with its label, its value, and, for a slider, a track with a knob.
On a device without a row of buttons, the slider has − and + beside its track.
The area that a finger can tap for − or + is as high as the row, and reaches halfway to the track.

A page can have a sample paragraph below its rows, which shows the effect of the controls (`ui::TextSample`).
The drawer places as many of its lines as fit.
It omits a control's row that does not fit on the page.

`DrawRows()` returns the positions of the rows and the tracks (`PartSpots`, [Touch areas](page-parts.md#touch-areas)).
`ControlPage::Finger()` uses them to find the control under a finger, and its value.

## A page of controls on a screen

A screen shows a page with `ControlSession`, and identifies the page by a number that the screen assigns.
The screen decides what each control sets, when the panel is ready for a press, and when to draw.

The session has two functions for the reader's input:

- **`Take()`** acts on a press that waited in the screen's queue while the panel was busy ([Screen input](screen-input.md)).
  The finger of a queued touch has already lifted, so `Take()` treats the touch as a tap.
- **`TakeEvent()`** acts on an event immediately, even while the panel refreshes.
  The screen calls `TakeEvent()` once the panel has shown the page (`TakesEvents()`), because the reader cannot aim at a page that is not visible yet.

Both return which control changed, whether the reader has finished changing it (`settled`), and whether the screen must draw the page again (`redraw`).
For a drag, both flags stay false until the finger lifts.
A screen can use this to apply each value immediately but to save only the last one.

A button can change a slider while a finger holds it.
When the finger moves again, it sets the slider to the value under it.

On a device without a row of buttons, a page opens without a visible mark.
If the page has several controls, a button's press shows the mark, so that the reader sees which control the button changed.
A touch hides the mark again.

## A menu with pages of controls

`ControlMenu` is a menu in which an item can open a page of controls.
It has a [`MenuSession`](menus.md#a-menu-on-a-screen) for the lists and a `ControlSession` for the page, and passes each press to the list or the page, whichever is open.
The [book viewer's menu](book-menu.md) and the [settings beside the library](screens.md#the-settings-beside-the-library) each have one.

The screen implements `ui::ControlMenuSource`.
This interface adds to [`MenuSource`](menus.md#a-menu) the texts of each page, and `PageDid()`, in which the screen applies what the reader changed.
To open a page, the screen calls `Page().Open()` when the reader chooses an item.
Back on the page returns to the list.

`Draw()` draws the open list or page, and returns whether it is another one than before, so that the screen can ignore [taps that come too early](screen-input.md#early-presses).
A page of controls with new values is still the same page, so each of several quick taps on **+** counts.

`TakeEvent()` can change the menu while the panel still shows its previous state.
The menu therefore records the change (`Changed()`).
Once no finger holds a slider, it reports that the screen should draw the change (`RedrawDue()`).
If something else changes a text in the menu, such as a key that switches the front light, the screen calls `NoteChange()`.

## The controls viewer

The controls viewer (`trials/controls_viewer.h`) shows a page with two sliders that set nothing, in place of the test pattern.
Use it to try the controls on a panel without a book.

It draws its text from a [raster image](fonts.md) that has a serif or a sans face.
The `raster-fonts` target builds such an image.
The book viewer's fonts partition does not work here, because its raster image has only the interface face.

On the desktop, set `BN_CONTROLS` to the image.
With `BN_DEVICE=t5`, a click or a drag in the window is a finger ([Panel and buttons](panel-and-buttons.md)):

```
cmake --build --preset host-release --target raster-fonts
BN_DEVICE=t5 BN_CONTROLS=build/host-release/fonts/fonts.bnfn ./build/window/app/desktop/biblionaut-desktop --window
```

On a device, flash the image into the fonts partition, and then a firmware with the viewer:

```
tools/idf --device x4 -DBN_CONTROLS_VIEWER=ON -DBN_FONTS_IMAGE="$PWD/build/host-release/fonts/fonts.bnfn" fonts-flash
tools/idf --device x4 -DBN_CONTROLS_VIEWER=ON build flash        # back to normal: -DBN_CONTROLS_VIEWER=OFF
```

The image replaces the book viewer's fonts.
Flash `builtin/fonts.bin` again before you return to the book viewer ([Fonts on a device](fonts.md#fonts-on-a-device)).
A board whose panel has a separate build switch also needs that switch, such as `-DBN_T5_PANEL=ON`.
Flash such a firmware only while the device's owner watches the panel ([The T5's panel](t5.md#the-panel)).

The viewer draws the page after each change, with the refreshes of a page turn ([Showing a page](glyph-panel.md#showing-a-page)).
While a finger holds a slider, the viewer draws nothing, for three reasons:

- Each refresh would leave a trace of the previous knob.
- The panel shows every `GlyphPanel::kHalfEvery`-th page with a half refresh, which flashes the whole page.
- The panel would show each value too late for the reader to aim with it.

If the values change before the refresh of a page has begun, the viewer abandons that page and draws the newer values.

The viewer logs each value that a button or a tap on − or + sets, and the value of a drag when the finger lifts.
It also logs each page that it shows, and, after the first page, the positions of the sliders' rows.
This is a drag on the simulated T5, from the middle of Light's row past the end of its track:

```
[     0.145791] log  controls: page shown, Light 50, Warmth 5: full refresh 130 ms
[     0.145836] log  controls: on a page 540 by 960 px, the sliders' rows run down from 118 to 271, 271 to 424
[     1.308906] log  controls: Light set to 100 by a finger
[     1.369933] log  controls: page shown, Light 100, Warmth 5: fast refresh 57 ms
```

The viewer has no previous screen, so Back only logs `controls: back, to nothing`.

## Tests

```
./build/host/tests/ui_tests --gtest_filter='Control*'
```

`controls_test.cpp`, `control_session_test.cpp`, and `control_menu_test.cpp` in `tests/unit/ui/` test the classes with a simulated panel.
`tests/unit/reader/controls_viewer_test.cpp` tests the viewer, and `e2e.ControlsViewer` runs it in the desktop application as an X4 and as a T5.
