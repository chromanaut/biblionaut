# The book viewer's menu

`reader::BookMenu` (`reader/book_menu.h`) is the menu of the [book viewer](book-viewer.md): its lists, what choosing an item does, its pages for the text and for the front light, and how they are drawn.
It is a [menu](menus.md) with the book viewer's lists in it, and it holds none of what the reader chose.
The viewer decides when the menu is on the panel, passes it each press that waits for it, and applies each choice.

## Its lists

- **Contents**, for a book that has a table of contents: its entries ([The contents](#the-contents)).
- **Text**: a page where the reader chooses the typeface, size, alignment and margins of a book ([The Text page](#the-text-page)).
- **Sleep screen**: the book's cover, a band over the page, or a plain page ([Going to sleep](book-viewer.md#going-to-sleep)).
- **Light**, on a device with a front light that the firmware drives: a page with a slider for its brightness, and one for its warmth where the light has two colors ([The light](#the-light)).
- **Turn light on** or **Turn light off** switches the front light and returns to the book.
  Like Light, this action appears only on devices whose front light the firmware drives.
- **Vibration**, on a device with a vibration motor that the firmware drives: On or Off ([The vibration](#the-vibration)).
- **Books** closes the menu and asks the shell to show the [library](screens.md#the-library).
  The list names each book as its EPUB is named, without the `.epub` ending.
- **Sleep** appears on the T5 and PaperS3 because the firmware cannot read their power keys.
  Choosing it closes the menu and asks the application to put the device to sleep.
  If the application cannot confirm battery power, it returns to the book.
  The reader can choose Sleep again after unplugging USB.

The top list shows what is in force on a second line under each name: "Serif, medium, left" under Text, "The book's cover" under Sleep screen, "55" under Light, and "On" under Vibration.
An item that opens a list or a page has `›` at the right of its row.
A list of options opens with its mark on the option in force.

## The Text page

Choosing Text opens four [controls](controls.md) with a sample paragraph below them.

| Row | What it chooses |
|---|---|
| Typeface | Serif or Sans |
| Size | A slider over the sizes that the fonts image has, by name ([Sizes](#sizes)) |
| Alignment | Left, As in the book, or Justified |
| Margins | A slider that sets the same margin on all four sides of a page, in pixels |

Up and Down mark a row, and Right and Left change it.
Drag a slider or tap **−** or **+** to move one size or one pixel at a time.
Tap Typeface or Alignment to advance to its next choice.
If the frame covers letters near the edges, increase Margins until the sample is easy to read.
The sample follows the new reading width while the controls stay in place.
The [reader saves the margin](settings.md) for all books.
On the X4 and the X3, the strip at the page's foot says so: "Done", "Next", "− Less" and "More +".
Back, or a touch on Back in the title bar, returns to the top list.
Where the image has faces of one typeface only, Typeface shows that one with "The only one on this device" under it, and nothing changes it.

The sample is the start of Herman Melville's *Moby-Dick*, which is in the public domain.
It is in the typeface, the size and the alignment chosen, and laid out as a page is, with the same line breaks and hyphens ([The text of a screen](screen-text.md)), so it shows how a page will read.
Where the alignment is the book's own, the sample is aligned left, as a paragraph is whose alignment its book does not state.

- **The page takes each press and each event of a finger as it comes** (`TakeEvent()`), once the panel has shown it, so that presses made while the panel refreshes count.
- **The menu passes the choices to the viewer only while the panel is at rest** (`Apply()`): when it draws the page again, before it acts on a press that waited, as the device goes to sleep, and as the viewer closes the menu because the panel failed.
  The viewer then releases the faces of the previous choice, which the panel may be drawing from until then.
  Several steps made between two drawings are one choice.
- **The viewer lays out the book's pages again only as the menu closes**, whatever was chosen on the page.

## Sizes

The menu names each size by where it stands among the sizes that the fonts image has, not by its height in pixels.
The same number of pixels makes a smaller letter on a denser panel, so a size in pixels says little about how large the text looks on a given device.
The names depend on how many sizes the image has:

| Sizes | Names, smallest first |
|---|---|
| 1 | Medium |
| 2 | Small, Large |
| 3 | Small, Medium, Large |
| 4 | Smallest, Small, Large, Largest |
| 5 | Smallest, Small, Medium, Large, Largest |
| 6 | Smallest, Smaller, Small, Large, Larger, Largest |
| 7 | Smallest, Smaller, Small, Medium, Large, Larger, Largest |

The images that `tools/font/presets/ladder.preset` makes have five sizes.
The menu numbers the sizes of an image with more than seven from 1, and shows the size in force as "3 of 8" on the Text page and "Serif, size 3 of 8, left" in the top list.
It names a size that the image lacks as the nearest size the image has.

## Choosing

The menu requests what the reader has chosen from the screen it belongs to (`BookMenu::Owner`, which the book viewer implements) each time it needs a label: the kind of face and its size, the sizes the image has, the alignment, the margin and its limit, the sleep screen and how many entries the contents have.
It passes each choice to that screen, which applies it.
So the menu decides which lists and pages there are, what each item says, and which option an item is; the screen decides what a choice changes.

| Chosen | The menu then |
|---|---|
| A typeface, size, alignment or margin | Stays on the Text page, which the screen draws again with its sample in that choice |
| A sleep screen, or On or Off for the vibration | Goes up a list |
| A book | Closes |
| An entry of the contents | Closes, or stays on the list if the entry leads to no page |
| Text, Light | Shows its page in place of the list |
| Turn light on, Turn light off | Switches the light and closes the menu |

The menu passes a choice to the screen even when it is the one in force.
Choosing a setting makes it the reader's own, so the viewer keeps it even if it could not read the previous settings ([The reader's settings](settings.md)).
Toggling the light leaves those settings unchanged.

## The contents

Contents lists the entries of the open book's table of contents in the book's order, each indented by how deep it is nested ([Drawing a menu](menus.md#drawing-a-menu)).
The menu draws a label too long for its line cut short with an ellipsis.

- **The mark** starts on the entry that the page shown is in, which is in bold.
  That is the entry that gives the page its title in the line below it ([The lines above and below a page](book-viewer.md#the-lines-above-and-below-a-page)).
  Where the page has no title, as when the viewer shows a note or draws no lines around its pages, it is the entry nearest to the start of the page's chapter ([The index of the contents](contents-index.md)).
- **Choosing an entry** closes the menu and shows the page where the entry begins.
  An entry that points to an id shows the page about that id, and one that points to a whole document shows the document's first page.
  Where the chapter does not have the id, the viewer shows the chapter's first page.
  If the chapter has not been imported yet, the viewer imports it first, as it does for any page.
- **An entry that leads to no document**, such as a heading over a part's chapters, shows the first page of the first entry under it that leads to one.
  The viewer looks at no more than 16 entries under it (`BookViewer::kMostUnderHeading`).
  Where none of them leads to a document, the menu stays on the list.

The viewer logs the entry chosen and where it leads: `book: entry 3 of the contents: chapter 2`, with `, at an id` after it where the entry points to one, or `book: entry 6 of the contents: it leads to no chapter`.
Where the card fails to read the entry, or an entry under a heading, the viewer logs that it could not read it, and why, and the menu stays on the list.

Each time the menu opens, the viewer builds the index of the entries again, in turns while the panel shows the menu.
The menu takes no press until the index is complete.
The menu requests only the labels of the rows that it draws, so drawing a list reads as much from the card however long the contents are.
If the card fails while the viewer builds the index, the list ends where the index does, and the viewer logs how many entries it has.
Whether the top list has Contents is decided when the menu opens, so the top list keeps its items while the menu is open.

Up and Down move the mark one entry for each press, and Right and Left a page of entries, around the list in either direction, so an entry far from the page shown can still take many presses.

## Presses and touches

`Take()` acts on one press that waited for the menu, and returns whether nothing changed, the menu changed and is to be drawn again, or the menu closed.
A button's press acts as its action does in any menu ([Actions and menus](menus.md)).
A tap acts on an item, Back in the title bar, or Previous or Next at the foot of a long list.
On a long list such as Contents, swipe up for Next or down for Previous.
Vertical swipes stop at the first and last pages.
Wherever Back appears, including on Text and Light, swipe right from the left edge to do the same thing as tapping Back.
A choice moves none of the rows of the Text page, so a second quick tap lands on the same row as the first.
A swipe that started on the reading page can only open the menu.
The menu logs the landing coordinates in thousandths of the page width and height and the action, for example `book: a touch at 990/20 in the menu: back` or `book: a swipe up from 500/600 in the menu: next items`.

Once the screen reports that a finger has touched the panel (`NoteTouch()`), the menu is drawn for a touch screen, with Back in the title bar, and with no mark.
A button's press shows the mark again, which is where a tap or the list's option in force left it, and acts as it does on any device; the next touch hides it.
On the X4 and the X3, a strip at the foot of each list says what Back, Confirm, Left and Right do there (`UseButtonRow()`): Confirm is "Open" on a list whose items open something, "Go" on the contents, and "Choose" on a list of options.

## The light

On a device with a front light, the top list has Light, with the light's position from 0 to 100, and choosing it opens a page of controls in place of the list ([Controls](controls.md)).
The application passes the viewer the device's light (`core/light.h`), and the viewer passes it to the menu.
The T5, Metalio E-Ink 4 Plus and Eegoread A4 support the light controls.
The desktop’s simulated T5 keeps the level it is set to.
Choose **Turn light on** or **Turn light off** just below Light to switch the light in one tap.
The [button shortcuts](panel-and-buttons.md#front-light-shortcuts) work with the menu open or closed.
Both methods restore the last nonzero level in this run, or 2% of full current if the light has stayed off since startup.
They leave warmth and saved settings alone.
When the device wakes, the viewer uses the brightness and warmth saved from the sliders.

The Brightness slider starts at the current light level.
When several positions map to the same level, the slider and the top list show the saved position if it still matches.
For example, positions 1, 2 and 3 all request one thousandth of full current, so the light can look the same at adjacent positions.
When a shortcut changes the light, `SyncLight()` updates the top list or the slider and requests a redraw.
The position maps to the light's current by its square, so position 10 gives 1% of the full current and position 50 gives 25%, and the dim end, where the eye tells more levels apart, takes up more of the slider.

The [E-Ink 4 Plus](metalio4plus.md#the-front-light) and [A4](eegoreada4.md#the-front-light) each mix two colors at a warmth from 0 (coolest) to 100 (warmest).
On such a device, a second slider below Brightness shows the current Warmth.
On the E-Ink 4 Plus, the volume keys move the mark between the two sliders.
Tap **−** or **+** beside either slider to adjust it by one, or tap or drag the track to set a value directly.
The slider follows the finger even if a volume key moves the mark.
The T5's light has one color, and its page has Brightness alone.

The menu sets the light immediately as the finger moves, on each tap of **−** or **+**, and on each physical adjustment button press.
Physical buttons still adjust the light in steps of five.
The page is due to be drawn again only once no finger holds a slider (`RedrawDue()`), and the viewer then shows it with a fast refresh, so a drag draws one page, when the finger lifts.
The light is what the reader watches while sliding, and a refresh during the drag would leave a trace of the old knob and show the position too late to steer by.
The viewer passes a finger's events on the page to the menu as they come (`TakeEvent()`), as on the Text page, not with the presses that wait for the panel, so the light follows the finger while the panel refreshes; a touch that waited for the panel, from before the page was shown, is a tap.
Back, or a touch on Back in the title bar, returns to the top list.

The menu logs each button adjustment immediately and each drag when the finger lifts, for example `book: light set to 55 by a button`, `book: light set to 25 by a finger`.
It logs the warmth the same way: `book: warmth set to 30 by a finger`.
It passes that position, or that warmth, to the screen, and the viewer's settings keep it ([The reader's settings](settings.md)); the viewer sets the light to them as it starts, the warmth first.
Until the reader uses a slider, the settings keep no value for it.

## The vibration

On a device with a vibration motor, the top list has Vibration, which offers On and Off.
The application passes the viewer the device's motor (`core/haptics.h`), and the viewer passes it to the menu; only the Metalio E-Ink 4 Plus's is driven so far ([The vibration motor](metalio4plus.md#the-vibration-motor)), and no device that the desktop simulates has one.
The device's own code decides when to buzz, as a finger lands on a control, and the menu only turns that on or off.
The menu turns it on or off at once, so the next touch shows what the reader chose, and passes the choice to the screen.
The viewer logs it (`book: vibration chosen: off`), and the viewer's settings keep it ([The reader's settings](settings.md)); the viewer turns the vibration on or off as the settings keep it as it starts.
Until the reader chooses, the settings keep none, and the motor buzzes as the device starts it, which is on.

## Drawing

`Draw()` draws the list that the menu shows, or its page of controls, into the viewer's panel with the viewer's menu drawer ([Drawing a menu](menus.md#drawing-a-menu)), and keeps where it drew each part, which a tap lands on, and how much room the rows have, by which Right and Left turn a long list's pages.
`LogShown()` logs what was drawn: a list's title, how many items it has and where its mark is (`book: menu: Menu, 4 items, the mark on 1`), what the Text page is set to (`book: menu: Text: Serif, Medium, Left, margin 8 px, the mark on 2`), or the light's position, and its warmth where it has one (`book: menu: Light, at 55, warmth 50`).

## Its limits

- **The lists are fixed**: the menu has the lists above and no way to add one from outside.
  A new list is a new entry in `BookMenu::List`, its labels, and a function of `BookMenu::Owner` that applies its choice.
- **Flash**: about 14 KB, as compiled for the device, of which the sample paragraph and the names of the sizes are about 600 bytes.
- **Memory**: the menu is part of the viewer's own block, and allocates nothing else except the text of a label while it builds one.

## Tests

`tests/unit/reader/book_menu_test.cpp` gives the menu a screen that keeps what the menu chooses and records each call.
It checks that:

- the top list shows what the reader chose, and has Light only on a device with a light;
- the toggle returns to the book, restores the exact level and leaves warmth and settings alone;
- the top list has Vibration only on a device with a vibration motor;
- choosing On or Off turns the vibration on or off at once and reaches the screen, even when it is the one in force, and the list opens with its mark on the one in force;
- the Text page opens with what the screen has, each row goes through its choices, and each choice reaches the screen;
- a choice made while the panel may be refreshing reaches the screen only when the page is drawn, or before the next press that waited;
- the select action marks the next row on a device with a row of buttons, and changes the marked one on a device without;
- the names of an image's sizes follow from how many it has, more than seven are numbered, and a size that the image lacks is named as the nearest it has;
- the Text page has a sample paragraph below its rows, in the size in force, and its rows stay where they are at every size;
- a choice reaches the screen even when it is the one in force;
- where the image has one typeface, its row says so and has nothing else to choose;
- choosing Books closes the menu and requests the library.
- the top list has Contents, as its first item, only for a book that has a table of contents, and keeps it while the menu is open;
- the Contents list opens with the mark on the entry of the page shown without reading a label, each entry has its depth, choosing one that leads to a page closes the menu, and choosing one that does not leaves the menu on the list;
- Back closes the menu from the top list, and the menu action closes it from any list;
- the menu ignores and logs a swipe that started on the reading page;
- a tap acts on what the menu last drew, and the menu has Back only once a finger has touched the panel;
- a touch hides the mark of a list and of the Text page, and a button's press shows it again, even one that does nothing else;
- a device with a row of buttons below the page has what each does at the foot of the list;
- a change that a press makes is the screen's to draw, so the menu does not report it as due to be drawn;
- the light's page opens at the light's position, each press steps the light and reaches the screen, and Back returns to the list;
- a finger on the slider sets the light at each move, and the page is due to be drawn again, and the position reaches the screen, only once the finger lifts;
- a touch that waited for the light's page is a tap;
- the light's page has Warmth under Brightness only where the light has two colors, and logs both;
- the buttons and a finger set the warmth from its slider and pass it to the screen, and leave the brightness alone.

The book viewer's tests show the menu on a panel, and check what each choice changes on the page ([The book viewer](book-viewer.md#tests)).
