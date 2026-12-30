# Actions and menus

The devices have different buttons, and some have a touch screen.
This document describes how a screen handles all of them in the same way.
The screen acts on *actions* in place of buttons, and its menus work with buttons and with a finger.

| Class | Responsibility |
|---|---|
| `ui::Action` (`ui/actions.h`) | Names what the reader requests, independent of the button |
| `ui::Menu` (`ui/menu.h`) | Keeps the open list and the marked item, and changes them for each action and tap |
| `ui::MenuDrawer` (`ui/menu_drawer.h`) | Draws a list, a page of controls, or a note |
| `ui::MenuSession` (`ui/menu_session.h`) | Connects a menu and the drawer with the reader's presses |
| `ui::ProseLines` (`ui/prose_lines.h`) | Keeps the lines of a long text that a list shows |

A screen that shows a menu normally uses only `MenuSession`.
The [book viewer's menu](book-menu.md) and the [settings beside the library](screens.md#the-settings-beside-the-library) use it through [`ControlMenu`](controls.md#a-menu-with-pages-of-controls).

## Actions

`ui::ActionOf()` maps a button's press to an action:

| Button on an X4 or X3 | Action |
|---|---|
| Down | next |
| Up | previous |
| Right | next chapter |
| Left | previous chapter |
| Confirm | select |
| Back | back |

Each device maps its keys to these buttons.
For example, the T5's two buttons act as Right and Left ([The T5](t5.md)).
Releasing a button produces no action.
Holding Right, Left, Down, or Up produces an action only in a list of several pages ([Skipping pages](#skipping-pages)).
The application handles the Power button.

No button produces the action *menu*.
It comes from a swipe or from a [menu key](screen-input.md#from-an-event-to-a-press).
On a page of a book, select also opens the menu.

On a touch screen, the position of a tap on a book's page decides the action (`ui::PageTouchAction()`), and a swipe down from the top edge opens the menu ([Touch controls](book-viewer.md#touch-controls)).

## A menu

A menu is a set of nested lists.
One item of the open list has the *mark*, an outline that shows the reader which item select acts on.
`Menu` stores no list.
It requests each part of a list from the screen (`ui::MenuSource`) when it needs that part: the title, the number of items, or the properties of an item (`MenuItemAt()`).
The drawer requests the texts of the rows (`MenuTextAt()`) in the same way.
A screen can therefore build a list from its current state, such as the books on the card.

An item opens another list, is one of the list's options, is an action, or is plain text.
Select and taps ignore plain text.
When the reader chooses an option or an action, the screen decides whether the menu stays on the list, goes up a list, or closes (`MenuAfter`).

| Action | Effect in a menu |
|---|---|
| next, previous | Mark the next or previous item, wrapping around the list |
| next chapter, previous chapter | Show the next or previous page of a long list, wrapping around the list, and mark its first item |
| skip ahead, skip back | Skip pages of a long list, and mark the first item of the page reached ([Skipping pages](#skipping-pages)) |
| select | Act on the marked item |
| back | Return to the list that opened this list. In the top list, close the menu |
| menu | Close the menu |

A list opens with the mark on its current option, or on its first item if it has none (`MenuMark()`).
If the open list becomes shorter than the mark's position, the mark moves to the last item.
Lists nest at most `Menu::kMostDepth` deep, and an item that would open a deeper list does nothing.

### Taps

`Menu::Tap()` acts on a tap on a part that the drawer placed:

| Part | Effect |
|---|---|
| An item | Marks the item and acts on it, as select does |
| Back, in the title bar | Goes up a list, as back does |
| Previous or Next, at the foot | Shows that page of the list, and marks its first item |
| The detail of the title bar | The screen decides (`MenuChooseDetail()`) |
| The switch of an item that also opens a list or a page | Marks the item and toggles its setting (`MenuSource::MenuToggle()`) |
| A tab, or the detail of a heading | Nothing in the menu. The screen acts on it |

Each tap names the list that the drawer drew.
If a press has opened another list that the screen has not drawn yet, `Menu` ignores the tap.
After the screen has drawn that list, [`ScreenInput` drops the taps](screen-input.md#early-presses) that land before the panel shows it.

### Gestures in a menu

`ui::MenuFinger` recognizes taps and swipes from the events of a finger:

- **A tap on a list** counts when the finger lifts, at the position where it landed.
  In the list at the end of a book, a tap outside the left edge counts when the finger lands.
- **A swipe up or down**, anywhere on a list with several pages, shows the next or the previous page.
  A swipe does not continue past either end of the list, but a button wraps around.
- **A swipe to the right** that begins at the left edge goes back.
  A page without rows, such as [prose](#prose), does not recognize this swipe, so the reader has to tap Back.

A finger must move by a tenth of the page's width or height to make a swipe, and the left edge is the leftmost tenth of the page.
If the finger moves that far in another direction, the menu ignores the touch, even if the finger returns to where it landed.

On a page of controls, a touch outside the left edge acts immediately, so that a slider can follow the finger ([Controls](controls.md)).

### The pages of a long list

If a list has more items than a page has room for, the menu divides it into pages, and shows the page that contains the mark (`Menu::ShownPage()`).
A page has as many items as fit, and at most `PartSpots::kMostRows`, so the division depends on the height of the rows.
The drawer measures the room and the height of each kind of row (`MenuRoom`), and the menu keeps the result.
The menu can therefore turn two pages for two presses of Right, even if the panel has not shown the first of the two yet.

The library can have many books, so it reads the titles only for the page that it shows.
It measures the room first (`MenuDrawer::ListRoom()`), finds the page (`Menu::PageIn()`), reads the titles for it, and then draws.
The menu does not need a row's text to divide the list, because an item states how many lines it has room for.
A row without text for one of its lines still has its full height.

To find a page, the menu normally has to visit every item.
It calculates the page directly if the screen states that every row has one line (`MenuSingleLine()`), or that every row has room for a second (`MenuAllSecond()`).
Such a list must not have headings, bars, or rows that only show a figure, because they change the height of a row.

### Skipping pages

In a list of more than `Menu::kSkipPages` pages, the reader can hold a button that turns a page to skip that many pages.
On the X4 and the X3, these buttons are Right and Left.
On a device without a row of buttons below the page, every navigation button turns a page ([The mark](#the-mark)).
On a device with a row of buttons below the page, the foot of the list tells the reader so.

The press turns one page immediately, because the menu does not wait to see whether the button stays down.
After `core::kHoldUs`, the hold produces the action skip ahead or skip back (`ui::HoldActionOf()`), and the menu turns the other pages.
The skip therefore ends `kSkipPages` pages from the page on which the reader pressed the button.

- **A skip stops at the first or the last page.**
  If the press wrapped around the list, the hold returns to the end of the list where the press began.
- **A hold skips once**, however long the button stays down.
- **A hold has an effect only if its own press turned a page.**
  Down on an X4 moves the mark, so a hold of Down does nothing there.
  Another press or a tap between the press and the hold cancels the hold.

For a skip, the menu finds each page on the way.
It therefore visits every item of the list once for each page, unless it can calculate the pages directly.

## A menu on a screen

`MenuSession` has the menu, and the positions of the parts that the drawer placed last.
It converts a press from the screen's queue ([Screen input](screen-input.md)) into an action or a tap on one of those parts.
Before the first `Draw()`, and after `ForgetDrawn()`, a tap has no effect.
The screen decides when to pass a press to the session and when to draw, and acts on each result.
`Draw()` returns whether it drew another list, or another page of it, than before.
If so, the screen calls `ScreenInput::DropTapsUntilShown()` ([Early presses](screen-input.md#early-presses)).

A screen without a previous screen, such as the library when it has no book to return to, turns off `MenuDrawer::Frame::back`.
Back and menu then have no effect.

`MenuSession` also supplies what a page of controls needs in place of the list ([A page of controls on a screen](controls.md#a-page-of-controls-on-a-screen)).

### The mark

A reader needs the mark to use the buttons, but not to tap a row.
Only the X4 and the X3 have a button that chooses the marked row: Confirm, in the row of buttons below the page.
On every other device, a list shows no mark (`UseButtonRow()`).
Next and previous then have the effect of next chapter and previous chapter, so every button turns the pages of a long list.
For example, Down on an Eegoread A4 shows the next page of a list, and also the next page of a book.

### Tabs over a list

A screen that is one of several, such as the library, passes their names to `UseTabs()`.
The drawer then draws tabs in place of the title bar over the top list.
A list or a page of controls that opens from the top list has a title bar with Back, and no tabs.

A tap on a tab requests the tab's screen.
The buttons must both turn the pages of the list and change the tab, so their effect depends on the list and on the mark:

| The top list has | Next chapter, previous chapter | Next, previous |
|---|---|---|
| One page | Request the next or previous tab | Mark the next or previous row |
| Several pages, with the mark on a row | Turn the page | Mark the next or previous row. The tabs come between the last row and the first |
| Several pages, with the mark on the tabs | Request the next or previous tab | Mark the first or the last row |

On a device without a row of buttons, next and previous also have the effect in the second column, and the mark is never on the tabs.

The tabs wrap around.
While the mark is on the tabs, select does nothing.
The screen calls `TakeTab()` after each press, and shows the screen of the tab that it returns.

## Drawing a menu

`MenuDrawer` draws a page in one call, into a [glyph panel](glyph-panel.md).
It stacks the [parts of a page](page-parts.md), such as a title bar and rows, and returns where a finger can act on them (`MenuDrawer::Spots`).
The page's width determines the sizes of the text and the gaps, so a menu looks the same at every reading size.
The text is in the [interface face](screen-text.md) of the fonts image, or in the sans face if the image has no interface face.

From the top of the page down, a list has these parts:

- **Tabs**, if the page is one of several screens.
  The tab of the screen shown is white on black.
  While the mark is on the tabs, this tab has an outline.
- **A title bar**, with the title, and a detail at its right, such as the number of books (`MenuDetail()`).
  A list can have a title of several lines (`MenuWrapsTitle()`).
  This title ends at the middle of the page or above it, so that the rows have room.
  Such a title bar has neither a detail nor Back, so one of the list's items must go back.
- **Rows**, one for each item.
  A row has a label, and can have a second and a third line, a value at its right, a picture, and a bar that shows a percentage.
  If the item opens a list or a page, the row ends with `›`.
  If the item toggles a setting, the row ends with a [switch](page-parts.md#rows) that shows whether the setting is on.
  The label of the current option is bold, and the marked row has an outline if the list shows [the mark](#the-mark).
  The drawer indents a nested item by at most `kMostIndent` levels, so that the item still has room for its text.
- **Headings**, each over the first row of a group (`MenuItem::heading`).
  A list can repeat a group's heading on each page that continues the group (`MenuRepeatsHeadings()`), if the page has room for the heading and a row.
  A list whose rows have bold labels can have headings in white on black (`MenuInvertsHeadings()`), because a plain heading would look like one more label.
- **A foot** with the number of the page, if the list has several pages.
  Above a row of buttons, the foot of a list in which a hold [skips pages](#skipping-pages) also says "Hold to skip 10 pages".
  The drawer omits this text if it does not fit beside the number, and while the mark is on the tabs, because the buttons then change the tab.
- **Hints**, on a device with a row of buttons below the page: a strip that shows the effect of each button directly above the button.

The drawer shortens a text that is too long for its room, and ends the text with an ellipsis.
A value can use more than half of the row only if the label leaves that room.

Every device without a row of buttons below the page has a touch screen.
On such a device, the drawer changes the page for a finger (`MenuDrawer::Frame::ForFinger()`):

- A row that the reader can choose is at least `PageLook::touchRow` high.
  A row that only shows a figure, such as a reading statistic (`MenuItem::figure`), stays lower, so that more rows fit on a page.
  A tap has the same effect on every such row, so the reader does not need to hit one exactly.
  A row can also be as high as two rows (`MenuItem::tall`), so that a second tap in the same place cannot reach the row below it.
- The title bar has Back at its left, and the title in the middle of the page.
  If the title does not fit there, it starts after Back, and the drawer shortens it to end before the detail.
- The detail can react to a tap (`MenuDetailActs()`), as Library does in the [book's menu](book-menu.md#its-lists).
- The foot is higher, and has Previous and Next, each only if the list has such a page.
- A line under Back, or under a detail, shows that the text reacts to a tap.

On a panel with [rounded corners](glyph-panel.md#rounded-corners), the drawer keeps the text and the controls clear of the corners.
The touch areas, and the lines between the parts, keep the page's full width.

### Notes and the other pages

The drawer also draws pages that are not lists:

- **A page of controls** (`DrawRows()`, [Controls](controls.md#how-the-page-is-drawn)).
- **A note** (`DrawNote()`), such as the book viewer's [notes](book-notes.md): a title and a text, each broken into lines at its spaces.
  The drawer omits the lines that do not fit on the page.
  A note in place of a list can have the list's tabs, and an action such as "Look again".
  The action is a hint over the select button, or a row to tap.
- **The sleep screen's texts** ([The sleep drawer](sleep-drawer.md)).
  `DrawCaption()` places a text at the foot of an empty page, and returns where the text begins, so that the screen can place a picture above it.
  `DrawBand()` places a text over the foot of the page that the panel holds.
  It removes the battery level from that page, because the page stays on the panel while the device sleeps, and the level would soon be wrong.
- **The page chrome**: the lines above and below a book's page ([The lines above and below a page](page-chrome.md)).
  `DrawPageChrome()` adds them to the page that the panel holds, in the smallest interface size or, without an interface face, in the smallest reading size.
  It centers the two titles on the page, and shortens a title that would come closer than a line's height to a text at the side.

To shorten a text, the drawer reads at most `kMostLineBytes` of it.
A caller that copies a text from a book into a buffer must therefore use a buffer of `kLinePartRoom` bytes, which is one byte more.
If the buffer cuts a text short, the text is still too long for the drawer.
The drawer then cuts it after a whole character and adds the ellipsis.

### Prose

A list of prose (`MenuProse()`) shows a long text, such as the [text of a license](about.md#license-texts).
Each item is one line of the text.
A page has as many lines as fit, because `PartSpots::kMostRows` does not limit prose.
The lines are close together, without separators, and a tap on a line does nothing.
The list has no mark, so next and previous also turn its pages.

Before the screen draws the list, `MenuDrawer::BreakProse()` breaks the text into lines and stores them in `ProseLines`.
`ProseLines` stores only the paragraph and the position of each line, so the screen must keep the text, which can be in flash.
If the heap has no memory for another line, the text ends there (`ProseLines::Cut()`).

To break a paragraph, `ScreenText::LineEnd()` would measure a line again for each of its words.
`ProseLines` instead starts at the length of the previous full line and moves by a word at a time, so it measures most lines twice.
It also limits how many bytes it measures at once, so that a text without spaces costs no more than other texts.

All pages have the same width for lines, so the drawer normally breaks the text only once.
On a panel with rounded corners, the width depends on how far down the lines reach.
On a page with a foot, the lines end above the lower corners.
If the text fits on one page only without a foot, its lines can reach the lower corners.
The drawer then breaks the text again for the narrower room.

## Tests

```
./build/host/tests/ui_tests --gtest_filter='Actions.*:Menu*:ProseLines.*'
```

The tests are in `tests/unit/ui/`: `actions_test.cpp`, `menu_test.cpp`, `menu_session_test.cpp`, `menu_drawer_test.cpp`, and `prose_lines_test.cpp`.
`prose_lines_test.cpp` compares the lines of random paragraphs with those of `ScreenText::LineEnd()`.

`e2e.DrawnPages` compares lists, notes, and the other pages with a baseline, on the panels of five devices ([Drawn pages and screens](drawn-pages.md)).
It draws the mark on the tabs only on the X4 (`menu-books-tabs`).
