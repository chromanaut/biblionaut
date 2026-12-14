# Controls

A page of controls is a page of sliders that a screen shows apart from its own pages, as it shows a menu's lists (`reader/controls.h`).
Each slider holds a value from 0 to its most, and the screen reads the value after each change.
The page works the same way on every device: the actions set it on a device with buttons ([Actions and menus](menus.md)), and a finger sets it on a device with a touch panel.
The controls viewer shows such a page by itself, for trying the controls on a panel apart from the screens that use them (below).

## A page of sliders

`reader::ControlPage` acts on a page of at most four sliders, which belong to the screen.
It knows nothing about drawing.

| Action | Button on an X4 | What it does |
|---|---|---|
| Previous, next chapter | Up, Right | Raises the marked slider by its step |
| Next, previous chapter | Down, Left | Lowers it by its step |
| Select | Confirm | Marks the next slider, wrapping around |
| Back, menu | Back | Leaves the page |

A step past either end of a slider stops at that end.

A finger that lands on a slider's row grabs that slider, marks it, and sets it to the value under the finger along its track.
Each of the finger's moves sets the slider again, wherever on the page the finger has slid, and the finger's lift lets the slider go.
So a tap sets a slider where it lands, and a drag follows the finger.
A finger that lands on Back in the title bar leaves the page.
Before a track's start the value is 0, and past its end it is the slider's most, so a finger need not stop exactly at either end.

The touch panels of the T5 and the PaperS3 report a finger's landing, its moves and its lift ([The buttons and touch](t5.md#the-buttons-and-touch)).
A screen receives them only if it takes touches (`Screen::TakesTouches()`); a screen that reads buttons receives a touch as a button and nothing of the moves or the lift.

## How the page is drawn

The menu drawer draws a page of controls as it draws a list (`MenuDrawer::DrawControls()`, `reader/menu_drawer.h`).
The title bar is a list's, with Back at its right on a touch screen.
Below it, each slider has a row three rows of a list tall: its label and its value on a line, and its track a row below them.
The label stands one line height in from the margin, the value ends at the right margin, and the label is cut off before the value.
The track runs from below the label's start to the knob's half width before the right margin.
The track is a thin line, thick from its start to the knob, and the knob is a block of ink a line tall and twice as wide as the thick part is thick, centered where the value lies along the track.
Where the page has more than one slider, a square of ink stands before the marked slider's label, as before a list's marked item.
The drawer leaves out a row whose track would not fit on the page.
It returns where it drew each row and its track (`ControlSpots`), from which the page finds the slider a finger is on and the value under it.

## The controls viewer

The controls viewer shows a page of two sliders that set nothing, in place of the test pattern (`reader/controls_viewer.h`).
Light runs from 0 to 100 in steps of 5, and starts at 50; Warmth runs from 0 to 10 in steps of 1, and starts at 5.
It draws the page in the regular serif of the fonts image at 30 pixels, the nearest size the image has, or in its regular sans where it has no serif, with Back in the title bar once a finger has touched the panel.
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
A screen whose slider sets something the person sees or feels at once sets it at each move instead, and draws the page when the finger lifts, as the book viewer's page for the front light does ([The book viewer](book-viewer.md#the-light)).

The viewer logs each value that a button sets, and the value a slider has when the finger that holds it lifts.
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
`tests/unit/reader/controls_viewer_test.cpp` checks that the viewer logs a button's change at once while a finger holds a slider and draws it only once the finger lifts, that it abandons a page whose refresh has not begun for one with the newer values, that once asleep it ignores presses and fingers, and that it draws in the sans where the image has no serif.
