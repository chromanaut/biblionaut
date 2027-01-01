# Actions and menus

The book viewer responds to actions rather than to buttons (`ui/actions.h`); the text, drawing, and pattern viewers read the buttons directly.
The actions are next and previous (the next thing and the one before it), next chapter and previous chapter, menu, select, and back.
A screen written in terms of actions works on any device whose buttons, or whose keys and touch, are mapped to them, and `ui::ActionOf()` maps each button to its action.
On an X4 or an X3:

| Button | Action |
|---|---|
| Down | next |
| Up | previous |
| Right | next chapter |
| Left | previous chapter |
| Confirm | select |
| Back | back |

The T5's two buttons act as Right and Left ([The T5](t5.md)).
The X4 and the X3 have Back, Confirm, Left, and Right in a row below the page, where a menu says what each does (`hw::HasButtonRow()`, passed to the reader as `Services::buttonRow`).
On the T5, PaperS3, Metalio E-Ink 4 Plus, Metalio E-Ink 4, and both Eegoread A4 models, a tap on a book page selects an action by position (`ui::PageTouchAction()`).
A downward swipe from the top opens the menu (`ui::SwipedDown()`).
Tap a menu item to choose it ([touch controls](book-viewer.md#touch-controls)).
The menu drawer also draws a page of controls, which the actions and a finger set ([Controls](controls.md)).
The Power button belongs to the application and produces no action for a screen.
An action is the press of its button: releasing or holding a button produces no action.
No button on an X4 produces the menu action; a screen opens its menu with select wherever select has nothing else to do, as the book viewer does on a page.

## A menu

A menu (`ui/menu.h`) is a set of nested lists of what a screen offers.
It is the same for every screen, and it knows nothing about drawing.
The menu and its drawer request a list's contents from the screen (`ui::MenuSource`) whenever they need them:

- the list's title, and how many items it has;
- whether the title takes as many lines as it needs (`MenuWrapsTitle()`), which it does not unless the screen says so;
- what each item is (`MenuItemAt()`): its kind, whether it is in force, whether its row has a second line, and whether it only shows a figure;
- the text of each item's row (`MenuTextAt()`): a label, a second line, a value at the right, whether the item opens something, and how many levels it is nested under other items;
- what select does to the list's items (`MenuVerb()`), such as "Open" or "Choose", and what Back does (`MenuLeave()`), which is "Back" unless the screen says where it leads.

An item opens another list, is one of its list's options (and reports whether it is the one in force), is an action, or is plain text.
Plain text ignores select and taps, and a tap on it does not move the mark.
A list can also be prose (`MenuProse()`): a long text, such as a license, whose items are its lines ([Prose](#prose)).
So the screen builds a list when the menu or its drawer requests it, from what the screen has at that moment (the sizes a fonts image has, the books on the card), and no list is a fixed table.

| Action | In a menu |
|---|---|
| next, previous | Moves the mark to the next or previous item, wrapping around the list; in prose, which has no mark, turns the page |
| next chapter, previous chapter | Turns to the next or previous page of a list too long for one page, wrapping around the list, with the mark on that page's first item |
| select | Acts on the marked item: opens a list, or chooses an option or an action; ignores plain text |
| back | Goes up to the list this one was opened from; from the top list, closes the menu |
| menu | Closes the menu, from any list |

`Menu::Tap()` acts on a tap on what the drawer drew for a touch screen (`MenuDrawer::Spots::At()`, below):

| A tap on | In a menu |
|---|---|
| An item | Marks the item and acts on it, as select does; ignores plain text |
| Back, at the right of the title bar | Goes up a list, as back does; from the top list, closes the menu |
| Previous or Next, at the foot of a long list | Moves the mark to the first item of the page before or after the one shown, and chooses nothing |
| A tab, or the detail of a heading | Nothing: the tap names it (`MenuTap`), and the screen acts on it |

A device with buttons and a touch screen has both, and a tap leaves the mark where a press can go on from it.
A tap names the list it was drawn for, and a tap on a list other than the one shown does nothing.
The screen may not yet have drawn the list that a press or an earlier tap opened, and the tap was on what the panel still showed.

On a list with more than one page, swipe up for **Next** or down for **Previous**.
The gesture can start anywhere on the list.
Each swipe turns one page and stops at either end, just like the buttons in the footer.

Where there is a list or a screen to go back to, swipe right from the left edge to go back one level.
Start in the leftmost tenth of the screen and move right by at least a tenth of its width.
At the top of the menu this closes it and returns to the book.

`MenuFinger` checks the first move or lift that crosses a tenth of the screen width or height.
A mostly horizontal movement to the right from the left edge activates Back.
A mostly vertical movement on a paged list turns one page.
A drag in another direction or a canceled touch selects nothing.
If the finger lifts after a shorter movement, the menu uses the original landing for a tap.
This applies even when the whole list fits on one page.
On control pages, touches outside the left edge still act on contact so sliders can follow the finger.

- **An opened list** puts its mark on the option in force, if it has one, and otherwise on its first item.
- **Choosing** an option or an action is up to the screen, which decides whether the menu stays on the list, goes up a list, or closes.
- **Lists nest at most six deep** (`Menu::kMostDepth`): an item that would open a deeper list opens nothing.
- **A list longer than a page has room for** appears one page of its items at a time, the page that holds the mark (`Menu::ShownPage()`).
  Each page holds as many of the items after the page before it as fit, so a page of rows with second lines holds fewer.
  The drawer measures the room for rows each time it draws the menu, and the menu keeps it (`Menu::UseRoom()`), so that two presses of Right before the panel shows the first turn two pages.
  A screen that reads the text of a list's items a page at a time, as the [library](screens.md#the-library) does, measures that room before it draws (`MenuDrawer::ListRoom()`), finds which page holds the mark (`Menu::PageIn()`), and reads that page's items first.
  `Menu::MarkAt()` moves the mark to an item, for a screen whose list changed under it.
  For lists whose rows all have one line (`MenuSingleLine()`), or all have room for a second (`MenuAllSecond()`), the menu calculates page boundaries directly from the row height and the number of items.
  Other lists need a height check for each item.
  Neither calculation reads the labels.
  A page of prose holds as many lines as fit in the room, less a space above and below them, and the limit of 24 rows to a page does not apply to it.
- **A list that gets shorter** while it is shown keeps its mark within it.

## A menu on a screen

`ui::MenuSession` (`ui/menu_session.h`) holds what a screen needs to show a menu and to act on what the reader does there.
The [library](screens.md#the-library), the [settings beside it](screens.md#the-settings-beside-the-library), and the [book viewer's menu](book-menu.md) each have one.
It owns the menu, how the menu's page is used (`MenuDrawer::Frame`, below), and where the drawer last drew the parts of the list.

- **`Draw()`** draws the page of the list that holds the mark, and keeps where its parts are and how much room its rows have.
- **`Take()`** acts on a press, a tap, or a swipe that waited for the panel ([Screen input](screen-input.md)).
  A tap or a swipe acts on what `Draw()` last drew, and on nothing before the first drawing or after `ForgetDrawn()`, which a screen calls when it shows something else in place of the list.
  A button's press acts as its action, and shows the mark from then on.
  Where the press does nothing else, `Take()` still reports that the mark moved, so that the screen draws the list again with it.
  On a list with no screen to go back to, Back only shows the mark.
- **`UseButtonRow()`** sets whether the device has a row of buttons below the page.
  Without one, the page is [drawn for a finger](#drawing-a-menu), and the mark does not show until a button is pressed.
- **`NoteTouch()`** hides the mark until a button is pressed.
  `Take()` does not call it, because the screens call it at different times: the book viewer when the finger lands, and the library when it acts on the touch.
- **`DrawNote()`** draws a note in place of a list that has no items, under the same tabs.
- **`PixelAt()`** converts a finger's place, which an event gives in thousandths of the page, to a pixel of the page.
  A page of controls in place of the list uses it too ([A page of controls on a screen](controls.md#a-page-of-controls-on-a-screen)).

The screen keeps the presses that wait, decides when the panel is ready for one, and decides what to do about each result.
A menu whose items open such pages is a `ui::ControlMenu`, which has a session of each kind ([A menu with pages of controls](controls.md#a-menu-with-pages-of-controls)).

### Tabs over a list

A screen that is one of several gives its session their names (`MenuSession::UseTabs()`).
The top list then has tabs in place of its title bar.
A list or a page of controls that opens from it has a title bar with Back, and no tabs.

A tap on a tab asks for its screen.
The buttons that turn a list's pages also go from tab to tab, wrapping around, in one of two ways:

| The top list has | Next chapter, previous chapter | Next, previous |
|---|---|---|
| One page | Go to the next or previous tab | Move the mark around the rows |
| Several pages, with the mark on a row | Turn the page | Move the mark, and from the last row down or the first row up, to the tabs |
| Several pages, with the mark on the tabs | Go to the next or previous tab | Move the mark to the first row, or up to the last |

Select does nothing while the mark is on the tabs, because the tab marked is the one shown.
`Take()` changes nothing in the menu for a tab: the screen asks which tab a press was for (`TakeTab()`), and shows that screen.

## Drawing a menu

A screen with nowhere to return to can turn off `MenuDrawer::Frame::back` for its list.
The drawer then omits both the Back button hint and the touch target in the title bar.

`ui::MenuDrawer` (`ui/menu_drawer.h`) draws the list that a menu shows as a separate page, in a [glyph panel](glyph-panel.md), for any screen with a menu; [The book viewer's menu](book-menu.md) describes the book viewer's.
The drawer stacks the parts of a page, such as its title bar and its rows, whose sizes and gaps are stated in one place ([The parts of a page](page-parts.md)).
The labels use the [interface face](screen-text.md) if installed, then the default sans or the reader's typeface.
The page width determines the requested sizes.
On an X4 the drawer asks for 22 px labels and a 26 px title, and on a T5 for 25 and 29 px.
The closest available size wins, with ties going to the smaller size.
So a menu looks the same at every size that the reader chooses to read in, and choosing one moves none of its rows.

On a panel with rounded corners, the drawer checks how much room each band has between the corners ([The glyph panel](glyph-panel.md#rounded-corners)).
It uses the larger of the usual margin and the corner clearance for the text and controls in that band.
Notes wrap each line to the width available at its height.
The Text preview uses one width for wrapping and justification, with enough clearance for the last complete line.
When the reader measures text from a font file, it requests the sample's letters together before breaking the lines.
The same clearance applies to the lines above and below a book page and to sleep captions.
Separators and touch targets keep their full width.

From the top of the page down, a list has:

- **Tabs**, on a page that is one of several screens (`MenuDrawer::Frame::tabs`): the screens' names, with the one shown in white on black.
  While the mark is on the tabs, that one has an outline inside it, and no row is marked.
- **The title bar**: the title in bold, with a line under it across the page, and at its right what the list gives there (`MenuSource::MenuDetail()`), such as how many books it has.
  A page with tabs may do without a title bar (`Frame::title`), and then has no Back in it either.
  A list whose title takes several lines (`MenuSource::MenuWrapsTitle()`) has them down to the middle of the page at most, so that its rows keep their room, and the rows begin below them.
  Such a title bar has nothing at its right, not even Back on a touch screen, so one of the list's items says how to go back.
- **The rows**, one for each item, each with a light line under it.
  A row has its label at the left, a second line under the label where the item has one, and a value at the right.
  The row of an item that opens a list or a page ends with the mark `›` (`MenuText::opens`), after its value if it has one.
  The second line is in italics where the item asks for that (`MenuText::secondItalic`), as the library does for a book's author.
  An item can also have a third line, in the style of the second (`MenuItem::third`), and a bar under its text that shows a percentage (`MenuItem::bar`, `MenuText::percent`), as the library's row for the open book does.
  A picture can come before an item's text (`MenuText::picture`), as a book's cover does in the library; it makes the row no higher.
  An item can have room for a line or a bar and nothing to show there: its row is as high as with them, and its text is in the middle of the room for text.
  So the menu can divide a list into pages by what each item has room for, before the screen has read what the rows show.
- **Headings**, each over the first row of a group (`MenuItem::heading`, `MenuSource::MenuHeadingAt()`): a text in bold, a detail at its right, and a line under them.
  A heading is always on the page of the row under it.
  A list can ask for each page that continues a group to repeat the group's heading over its first row (`MenuSource::MenuRepeatsHeadings()`), as About does.
  The page leaves the heading out if it has no room for both the heading and a row.
  A list can also ask for headings that are white on black (`MenuSource::MenuInvertsHeadings()`), as About does because its rows have bold labels, which a plain heading would look like.
  The menu visits each item of a list with headings to divide it into pages, so such a list returns false from `MenuSingleLine()` and `MenuAllSecond()`, as does a list with figures (below).
- **The foot**, on a list of several pages: which page it shows, such as "Page 2 of 5".
- **What each button does**, on a device with a row of buttons below the page: a strip over the four buttons with "Back", the list's verb, and, on a list of several pages, "‹ Page" and "Page ›".
  On a page with tabs the last two are "‹ Tab" and "Tab ›", unless the list has several pages and the mark is on a row.
  While the mark is on the tabs, select has no hint.

The marked row has an outline, and an option in force is in bold.
A row can also ask for a bold label (`MenuText::labelBold`), as a title over its other lines.
The drawer indents an item that is nested under others by half a line height for each level, up to 5 levels (`kMostIndent`), so that a deeper item still has room for its text.
It cuts a label, a second line, or a title that is too long for its room short at a character, and ends it with an ellipsis, as it does a part of a page's chrome (below).
A value stays whole if it fits in half of the row or beside the whole label, and is otherwise cut short in the same way.

Every device without a row of buttons below the page has a touch screen, and no button that chooses a row.
The drawer draws the page for a finger there (`MenuDrawer::Frame::ForFinger()`):

- Every row that a finger chooses is at least 2.4 times as high as a line of text (`PageLook::touchRow`), with its text in the middle.
  That is a third higher than a row of one line would otherwise be: about 9 mm and not 7 on a T5 or an Eegoread A4 with the fonts of the `noto` preset.
  A row that only shows a figure (`MenuItem::figure`), such as a reading statistic, stays as low as its text: a tap does the same on each of them, and more of them fit on a page.
- The title bar has Back at its right, underlined, in place of the list's own detail, and the title is cut short a line height before it.
- A heading's detail that a finger acts on (`MenuHeading::acts`) is underlined.
- The foot is higher, and has "‹ Previous" at its left where a page comes before the one shown, "Next ›" at its right where one comes after it, and which page it shows between them ("2 of 4"), where that fits.

A finger needs no mark, so the screen hides it until a button is pressed (`MenuDrawer::Frame::mark`).

The drawer returns where it drew the list's parts (`MenuDrawer::Spots`), from the areas that each part added ([Where a finger acts](page-parts.md#where-a-finger-acts)), and `Spots::At()` matches a tap to one of them:

- **Each row** runs across the whole page, and ends where the next begins.
- **The tabs** divide the top of the page between them.
- **The title bar** runs from there to the top of the first row; a tap on its right half is on Back.
- **A heading** has its detail in its right half, where a finger acts on it.
- **The foot** runs from its line to the bottom of the page; a tap on its left half is on Previous, and one on its right half on Next, where the foot has them.

A page has at most 24 rows (`PartSpots::kMostRows`), more than any device's page has room for.
A page of controls has the same title bar, rows, and hints, and may have a sample paragraph below its rows ([Controls](controls.md)).

The drawer draws a screen's own notes the same way, such as the book viewer's note that part of a book could not be imported ([The book viewer](book-viewer.md)).
A note has its title in bold at the top with a line under it, and its text a line below them.
The drawer breaks the title and the text into lines at their spaces, with as many words on a line as fit between the margins and as many lines as the page has room for.
It cuts a word that is too long for a line by itself at the margin.
A note in place of a screen's list (`MenuDrawer::Note`) can also have the list's tabs, and an action that the reader can take, such as "Look again": over select's button, and in a row under the text for a finger, or on a device without a row of buttons.

The drawer draws a list or a note in one call, with no steps: a list has only as many rows as a page has room for, and each row is one of the screen's labels.

For a screen that the device shows while it sleeps ([The sleep drawer](sleep-drawer.md)), the drawer also places a line of text at the foot of a page, broken into lines at its spaces and each line centered, the last line's bottom at the margin.
`DrawCaption()` clears the page first and returns the top of the text, under which the screen places a picture.
`DrawBand()` keeps the page that the panel holds, leaves out of it the battery's charge and whatever reaches the band, which begins half a line above the text, and places the text in bold.

For a book's page, the drawer also places a line above the page's text and a line below it, in the smallest interface size or, without an interface face, the smallest size of the reader's typeface ([The lines above and below a page](page-chrome.md)).
`DrawPageChrome()` keeps the text on the panel and places the battery level at the top right, the chapter page number at the bottom left, and the book percentage at the bottom right.
It centers both titles on the page and reserves a gap of one line height beside each corner label.
It cuts a part too long for its room short at a character, leaves out the spaces before the cut, and ends the part with an ellipsis; the longest part it reads is 160 bytes.
A caller reads a part out of a book into 161 bytes (`kLinePartRoom`), so that a part that this room cuts short is still longer than 160 bytes, and the drawer cuts it at a whole character and ends it with an ellipsis.
The centered title stays in the room around the panel's middle that comes no nearer than a line's height to the parts at either side.
`PageChromeRoom()` returns how far each line reaches into the page: the line's height and a third of it.

### Prose

A list of prose (`MenuSource::MenuProse()`) shows a long text under the list's title: each item is one line of the text, and its label is all that its row shows.
The lines are a line's height apart, with no line between two of them, no mark, and nothing for a finger to land on.
The title bar, the foot, and the strip over the buttons are those of any list, so the pages turn the same way, and Down and Up turn them too.
The book viewer shows a project's license text this way ([License texts](book-menu.md#license-texts)).

The screen keeps the lines, in `ui::ProseLines` (`ui/prose_lines.h`), and `MenuDrawer::BreakProse()` fills them in for the page before the screen draws the list.
The screen gives the text a paragraph at a time.
The drawer breaks each paragraph at its spaces, with as many words on a line as fit, and cuts a word that is wider than a line between two characters.
An empty paragraph is an empty line.
A line records its paragraph and where it begins and ends there, 6 bytes in all, and the screen keeps the paragraphs' text, which may be in flash.
If the heap has no room for another line, the text ends there (`ProseLines::Cut()`).

`ScreenText::LineEnd()` measures a line again for each of its words.
`ProseLines` looks for a line's end where the line before ended, and moves a word at a time from there, so it measures most lines twice.
It breaks every line where `LineEnd()` does.
It measures at most 512 bytes at once, several times what a line of a page holds, so a text without spaces, or one of characters that take no room, costs no more than any other.

Every line of a text has the same width, so a text has the same lines on each of its pages.
The lines of pages with a foot end above the foot, clear of a panel's lower corners, and have the room between the margins.
A text that fills one page past where its foot would be has no foot and reaches further down, so on a panel with rounded corners the drawer breaks it for the room that those corners leave.

## Tests

`tests/unit/ui/actions_test.cpp` checks that each of the X4's buttons produces its action, that a release, a hold, and a touch produce none, and which action a touch produces on each part of a page.
`tests/unit/ui/menu_test.cpp` walks a menu of the kind that a reading screen has: a font list containing lists of sizes and typefaces, an action, an empty list, and a list that opens itself.
It covers moving the mark around a list in either direction, opening a list at the option in force, choosing an option and going up a list, an action that keeps the menu open or closes it, going back up to the top and out, closing the menu from any list, an empty list, lists at the greatest depth, and a list that gets shorter.
It divides a list into pages, of rows with one line and with two, of rows with a third line and a bar, of rows under headings, and of figures, and turns the pages around the list in either direction.
It checks which pages repeat a group's heading, and that a page with too little room for it does not.
It also taps items, Back, and the foot, and taps on nothing, on items the list no longer has, on a list that is no longer shown, and on a list too deep to open, and checks that a tap on a tab or on a heading's detail leaves the menu as it was.
It divides prose into pages of the lines that fit, more than a page may have rows, and checks that every action that moves turns a page of it and that select and a tap on a line do nothing.
`tests/unit/ui/menu_session_test.cpp` draws a list on a simulated panel and checks that a tap chooses the row it lands on only while the panel shows the list, that a swipe turns a page of the list last drawn and chooses nothing, that a press shows the mark and a touch leaves it to the screen to hide it, and that Back leaves a list open that has no screen to go back to.
It goes from tab to tab over a list of one page and a list of several, with the buttons and with taps, and checks that a list opened from the first has no tabs.
`tests/unit/ui/menu_drawer_test.cpp` draws lists, and checks where each row and its text are, a row's second line and its value, the outline of the marked row, the option in force in bold, how far a nested item is indented, and that a label too long for its room is cut short before the row's value or edge.
It checks how high a row is for a finger, on a device with a row of buttons and for a figure, that the mark of a row that opens something comes after its value, and what a long value leaves its label.
It draws a list for a touch screen, and checks Back, where the title stops before it, and how a long list's foot moves from page to page; and for a row of buttons, the strip that says what each does, and the page's number above it.
It draws a title of several lines, and checks that the rows begin below it, in the lower half of the page where the title is long, and that the title bar then has no Back.
It checks where a tap lands across a row, in the title bar, on the foot, and below the last row.
It draws a list whose headings are white on black, and one that repeats a heading on its next page.
It draws lists under tabs, with a title bar and without, and lists with headings, and checks how a row draws its third line and its bar and keeps its height without them, how it draws a picture or an empty frame before its text, which tab is inverted, that a mark on the tabs takes the place of one on a row, that the tabs' names are on one baseline, where a tap lands on a tab and on a heading's detail, and that only a detail that a finger acts on is underlined.
It draws pages of controls, and checks where each slider's row and track are, where its knob stands, that an option has no track, that a row that would not fit on the page is left out, and that a sample has as many lines as fit below the rows.
It checks that a note has as many lines as fit on the page, where it says what the reader can do about it, and how far above its text a band cuts the page under it.
It draws prose, and checks that each line is a line's height below the one before, that the page has no rows, no lines between them, and nothing to tap, how many lines a page with a foot and a page without one hold, and that a text which reaches a rounded panel's lower corners is broken for the room they leave.
`tests/unit/ui/prose_lines_test.cpp` breaks paragraphs into lines: at spaces, with as many words as fit; inside a word wider than a line, between two characters and never inside one; and, for three hundred random paragraphs of narrow and wide characters, where `ScreenText::LineEnd()` breaks them.
It checks empty paragraphs, spaces around a line, a word longer than it measures at once, a text of hundreds of lines, and the most paragraphs that a line can name.
The book viewer's tests check how a menu and a note are drawn: they draw the viewer's lists and notes in the glyph panel and count their rows there ([The book viewer](book-viewer.md#tests)).
`e2e.DrawnPages` draws everything that the drawer draws, in every state, on five devices' panels, and the book viewer's lists on one, and compares the pixels, the place of each piece of text and rectangle, and the areas that a tap acts on with a baseline ([Drawn pages and screens](drawn-pages.md)).
