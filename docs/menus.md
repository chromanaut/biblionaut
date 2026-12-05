# Actions and menus

A screen is gone through by actions, not by buttons (`reader/actions.h`): the next thing and the one before, the chapter after and the one before, the menu, select and back.
A screen that speaks of actions works on any device whose buttons, or whose keys and touch, are given to them, and `reader::ActionOf()` gives each button its action.
On an X4 or an X3:

| Button | Action |
|---|---|
| Down | next |
| Up | previous |
| Right | next chapter |
| Left | previous chapter |
| Confirm | select |
| Back | back |

On the T5 a touch on the left third of the page is Up and anywhere else Down, one on the band across its bottom Confirm, and its two buttons Right and Left ([The T5](t5.md)).
Power is the application's, and asks nothing of a screen.
An action is the press of its button: a button let go, or held, asks for nothing.
No button of an X4's is the menu action; a screen opens its menu with select where select has nothing else to do, as the book viewer does on a page.

## A menu

A menu (`reader/menu.h`) is lists, one inside another, of what a screen offers: the same for every screen, and knowing nothing of drawing.
What a list holds is asked of the screen (`reader::MenuSource`) whenever it is wanted: its title, how many items it has, and of each its text and what it is.
An item opens another list, is one of its list's options (and says whether it is the one in force), or is an action.
So a list is made as it is asked for, from what the screen has then (the sizes a fonts image has, the books on the card), and nothing is a fixed table.

| Action | In a menu |
|---|---|
| next, previous | The mark to the item after, or before, round the list |
| select, next chapter | The item marked: a list opened, or an option or an action chosen |
| back, previous chapter | Up to the list it was opened from; from the top, the menu closed |
| menu | The menu closed, from any list |

- **A list opened** has its mark on the option in force, if it has one, and on its first item if not.
- **Choosing** an option or an action is the screen's, which says whether the menu stays on the list, goes up a list, or is closed.
- **Lists go six deep** (`Menu::kMostDepth`): an item that would open a list deeper opens nothing.
- **A list longer than a page has room for** is shown a page of its items at a time, the one that holds the mark (`Menu::FirstShown()`).
- **A list that grows shorter** while it is shown has its mark held within it.

## Drawing a menu

`reader::MenuDrawer` (`reader/menu_drawer.h`) draws the list a menu shows as a page of its own, in a [glyph panel](text-viewer.md), for any screen with a menu: the book viewer's is in [A book on the panel](book-viewer.md#the-menu).
Its text is set in the faces the screen reads in, as a paragraph that says nothing of how it is set.
The list's title is at the top in bold, with a line under it; below them its items, a line and a half apart and indented by a line's height, as many as the page has room for, the window of them that holds the mark.
A square of ink stands before the item marked, and an option in force is in bold.
A label too long for the page is cut where its next glyph would pass the right margin.

It draws a note of a screen's own the same way, such as the book viewer's that part of a book could not be imported ([A book on the panel](book-viewer.md)): its title in bold at the top with a line under it, and its text below them as far as a menu's first item stands below its title.
Each is broken into lines at its spaces, as many words on a line as fit between the margins, and as many lines as the page has room for; a word too long for a line by itself is cut at the margin.

The line and the square are pieces of one strip all ink, 255 pixels wide and as thick as the square, made in the bytes the screen keeps for a page's own pictures: a few hundred bytes at the sizes text is read at, and with no room for it there they are not drawn.
A list or a note is drawn in one call, with no steps: a list's rows are as many as a page has room for, and each is one of the screen's labels.

## Checked

`tests/unit/reader/actions_test.cpp` holds each of an X4's buttons to its action, and a release and a hold to none.
`tests/unit/reader/menu_test.cpp` goes through a menu of the kind a reader has (a font list with lists of sizes and typefaces in it, an action, a list with nothing in it, and one that opens itself): the mark moved round a list either way, a list opened at the option in force, an option chosen and the menu gone up a list, an action that keeps the menu or closes it, back up to the top and out, the menu closed from any list, a list with nothing in it, the most lists deep, a list grown shorter, and the window of a long list that holds the mark.
A menu's drawing, and a note's, are checked through the book viewer's tests, which draw its lists and its notes in the glyph panel and count their rows there ([A book on the panel](book-viewer.md#checked)).
