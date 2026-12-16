# Actions and menus

The book viewer responds to actions rather than to buttons (`reader/actions.h`); the text, drawing and pattern viewers read the buttons directly.
The actions are next and previous (the next thing and the one before it), next chapter and previous chapter, menu, select, and back.
A screen written in terms of actions works on any device whose buttons, or whose keys and touch, are mapped to them, and `reader::ActionOf()` maps each button to its action.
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
On the T5 and the PaperS3, whose touch panels report where a finger lands, a touch on a page of a book produces an action by where it lands (`reader::PageTouchAction()`, [The book viewer](book-viewer.md)), a finger that slides down from the top of the page opens the menu (`reader::SwipedDown()`), and a touch in a menu acts on what it lands on (below).
The menu drawer also draws a page of sliders, which the actions and a finger set ([Controls](controls.md)).
The Power button belongs to the application and produces no action for a screen.
An action is the press of its button: releasing or holding a button produces no action.
No button on an X4 produces the menu action; a screen opens its menu with select wherever select has nothing else to do, as the book viewer does on a page.

## A menu

A menu (`reader/menu.h`) is a set of nested lists of what a screen offers.
It is the same for every screen, and it knows nothing about drawing.
The menu and its drawer request a list's contents from the screen (`reader::MenuSource`) whenever they need them: the list's title, how many items it has, each item's text, kind and how many levels it is nested under other items, and a sample paragraph to show below the items, which most lists do not have.
An item opens another list, is one of its list's options (and reports whether it is the one in force), or is an action.
So the screen builds a list when the menu or its drawer requests it, from what the screen has at that moment (the sizes a fonts image has, the books on the card), and no list is a fixed table.

| Action | In a menu |
|---|---|
| next, previous | Moves the mark to the next or previous item, wrapping around the list |
| select, next chapter | Acts on the marked item: opens a list, or chooses an option or an action |
| back, previous chapter | Goes up to the list this one was opened from; from the top list, closes the menu |
| menu | Closes the menu, from any list |

`Menu::Tap()` acts on a tap on what the drawer drew for a touch screen (`MenuDrawer::Spots::At()`, below):

| A tap on | In a menu |
|---|---|
| An item | Marks the item and acts on it, as select does |
| Back, at the right of the title bar | Goes up a list, as back does; from the top list, closes the menu |
| Previous or Next, at the foot of a long list | Moves the mark to the first item of the window before or after the one shown, and chooses nothing |

A device with buttons and a touch screen has both, and a tap leaves the mark where a press can go on from it.
A tap names the list it was drawn for, and a tap on a list other than the one shown does nothing.
The screen may not yet have drawn the list that a press or an earlier tap opened, and the tap was on what the panel still showed.
On the T5 and the PaperS3, the book viewer's menu passes each touch on it to `Tap()` ([The book viewer's menu](book-menu.md)).

- **An opened list** puts its mark on the option in force, if it has one, and otherwise on its first item.
- **Choosing** an option or an action is up to the screen, which decides whether the menu stays on the list, goes up a list, or closes.
- **Lists nest at most six deep** (`Menu::kMostDepth`): an item that would open a deeper list opens nothing.
- **A list longer than a page has room for** appears one page of its items at a time, the page that holds the mark: `Menu::FirstShown()` returns that page's first item.
- **A list that gets shorter** while it is shown keeps its mark within it.

## Drawing a menu

`reader::MenuDrawer` (`reader/menu_drawer.h`) draws the list that a menu shows as a separate page, in a [glyph panel](text-viewer.md), for any screen with a menu; [The book viewer's menu](book-menu.md) describes the book viewer's.
The drawer decides what goes where, and places it with the text of a screen ([The text of a screen](screen-text.md)) and the glyph panel's rectangles of ink.
The text is at the size and in the serif or the sans that the reader chose, whatever typeface the open book's body is in.
The drawer puts the list's title at the top in bold, with a line under it.
Below the title and the line, it puts the list's items, a line and a half apart and indented by one line height: as many as the page has room for, from the window of items that holds the mark.
The drawer puts a square of ink before the marked item, and draws the option in force in bold.
It indents an item that is nested under others (`MenuSource::MenuIndent()`) by half a line height for each level, up to 5 levels (`kMostIndent`), so that a deeper item still has room for its text.
It cuts a label too long for its line short at a character, and ends it with an ellipsis, as it does a part of a page's lines (below).
Below the items of a list that has a sample paragraph, such as the book viewer's Size list, the drawer draws a line, and below the line the sample, broken into lines as a note's text is (below).
The sample stands as far below the line as the first item stands below the title's line, and the drawer places as many of its lines as the page has room for.
A list that fills the page, or that has a foot, leaves no room for it, and the drawer leaves out both the line and the sample.
A tap on the sample lands on nothing.

For a touch screen, the drawer does two more things, which the book viewer asks for once a touch has come.
The drawer puts the word Back in bold at the right of the title bar, and cuts off the title a line height before it.
On a list longer than the page has room for, it gives up the last row to a foot: Previous at its left where a window of items comes before the one shown, and Next at its right where one comes after it.
Between them it puts which window is shown ("2 of 5"), a line height from each, and leaves that out where it does not fit.
The drawer returns where it drew the list's parts (`MenuDrawer::Spots`), and `Spots::At()` matches a tap to one of them:

- **Each row** runs across the whole page and is a line and a half tall: it begins half the space between two rows' text above its text, and ends as far below it, so every point between two items belongs to one of them.
- **The title bar** runs from the top of the page to the top of the first row; a tap on its right half is on Back.
- **The foot** runs from half that space above its text to the bottom of the page; a tap on its left half is on Previous, and one on its right half on Next, where the foot has them.

Without touch, the drawer draws neither Back nor the foot, and a list looks as it always has.

The drawer draws a screen's own notes the same way, such as the book viewer's note that part of a book could not be imported ([The book viewer](book-viewer.md)).
A note has its title in bold at the top with a line under it, and its text below them, as far below as a menu's first item is below the menu's title.
The drawer breaks the title and the text into lines at their spaces, with as many words on a line as fit between the margins and as many lines as the page has room for.
It cuts a word that is too long for a line by itself at the margin.

The drawer draws a list or a note in one call, with no steps: a list has only as many rows as a page has room for, and each row is one of the screen's labels.

For a screen that the device shows while it sleeps ([The sleep drawer](sleep-drawer.md)), the drawer also places a line of text at the foot of a page, broken into lines at its spaces and each line centered, the last line's bottom at the margin.
`DrawCaption()` clears the page first and returns the top of the text, under which the screen places a picture.
`DrawBand()` keeps the page that the panel holds, leaves out of it whatever reaches the band, which begins half a line above the text, and places the text in bold.

For a book's page, the drawer also places a line above the page's text and a line below it, in the image's smallest size and the faces the screen reads in ([The book viewer](book-viewer.md#the-lines-above-and-below-a-page)).
`DrawPageLines()` keeps the page that the panel holds, centers the line above, and places the line below's three parts: the page at the left, the chapter's title centered, and the battery at the right.
It cuts a part too long for its room short at a character, leaves out the spaces before the cut, and ends the part with an ellipsis; the longest part it reads is 160 bytes.
A caller reads a part out of a book into 161 bytes (`kLinePartRoom`), so that a part that this room cuts short is still longer than 160 bytes, and the drawer cuts it at a whole character and ends it with an ellipsis.
The centered title stays in the room around the panel's middle that comes no nearer than a line's height to the parts at either side.
`PageLineRoom()` returns how far each line reaches into the page: the line's height and a third of it.

## Tests

`tests/unit/reader/actions_test.cpp` checks that each of the X4's buttons produces its action, that a release, a hold and a touch produce none, and which action a touch produces on each part of a page.
`tests/unit/reader/menu_test.cpp` walks a menu of the kind that a reading screen has: a font list containing lists of sizes and typefaces, an action, an empty list, and a list that opens itself.
It covers moving the mark around a list in either direction, opening a list at the option in force, choosing an option and going up a list, an action that keeps the menu open or closes it, going back up to the top and out, closing the menu from any list, an empty list, lists at the greatest depth, a list that gets shorter, and the window of a long list that holds the mark.
It also taps items, Back and the foot, and taps on nothing, on items the list no longer has, on a list that is no longer shown, and on a list too deep to open.
`tests/unit/reader/menu_drawer_test.cpp` draws lists with and without touch, and checks where a tap lands across a row and in the title bar, that the title stops before Back, and how a long list's foot moves from window to window.
It also checks that the foot leaves out which window is shown where that would come near Previous or Next, that a nested item is indented by its level up to the most, and that a label too long for its line is cut short within the margin.
It draws a list's sample below the list's items under a line, in as many lines as fit, and checks that a list that leaves no room for a line of the sample, or that has a foot, draws neither the sample nor the line.
It draws pages of controls, and checks where each slider's row and track are, where its knob stands, that the mark stands only before the marked slider's label, and that a slider whose track would not fit on the page is left out.
The book viewer's tests check how a menu and a note are drawn: they draw the viewer's lists and notes in the glyph panel and count their rows there ([The book viewer](book-viewer.md#tests)).
`e2e.DrawnPages` draws the book viewer's lists, a page of controls, a note and the rest, and compares every glyph and the pixels with a baseline ([Drawn pages and screens](drawn-pages.md)).
