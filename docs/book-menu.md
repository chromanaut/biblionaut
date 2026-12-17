# The book viewer's menu

`reader::BookMenu` (`reader/book_menu.h`) is the menu of the [book viewer](book-viewer.md): its lists, what choosing an item does, the page for the front light, and how they are drawn.
It is a [menu](menus.md) with the book viewer's lists in it, and it holds none of what the reader chose.
The viewer decides when the menu is on the panel, passes it each press that waits for it, and applies each choice.

## Its lists

- **Contents**, for a book that has a table of contents: its entries ([The contents](#the-contents)).
- **Font**: Size, the sizes the fonts image has, by name, with a sample paragraph below them ([Sizes](#sizes)); and Typeface, the serif or the sans.
- **Alignment**: left, as in the book, or justified.
- **Sleep screen**: the book's cover, a band over the page, or a plain page ([Going to sleep](book-viewer.md#going-to-sleep)).
- **Light**, on a device with a front light that the firmware drives: a page with a slider ([The light](#the-light)).
- **Books**: the books on the card, with the open book among them.
  The list names each book as its EPUB is named, without the `.epub` ending.

The top list shows what is in force on a second line under each name: "Serif, medium" under Font, "Left" under Alignment, "The book's cover" under Sleep screen, and "55" under Light.
The Font list does the same for its size and its typeface.
An item that opens a list or a page has `›` at the right of its row.
A list of options opens with its mark on the option in force.
The Typeface list has "Not available" at the right of a typeface that the image has no face for.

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
The menu numbers the sizes of an image with more than seven from 1, and shows the size in force as "3 of 8" under Size and "Serif, size 3 of 8" under Font.
It names a size that the image lacks as the nearest size the image has.

Below its sizes, the Size list shows a sample paragraph, the start of Herman Melville's *Moby-Dick*, which is in the public domain ([Drawing a menu](menus.md#drawing-a-menu)).
The sample is in the size and typeface in force, whatever typeface the book's body is in, so it shows how a page reads in the size chosen; the rest of the menu is in its own size and typeface at every choice.
Choosing a size keeps the Size list open, and the viewer draws it again with the sample in that size, so that the reader can try another size, and Back goes up to the Font list.

## Choosing

The menu requests what the reader has chosen from the screen it belongs to (`BookMenu::Owner`, which the book viewer implements) each time it needs a label: the kind of face and its size, the sizes the image has, the alignment, the sleep screen, the books, and how many entries the contents have.
It passes each choice to that screen, which applies it.
So the menu decides which lists there are, what each item says, and which option an item is; the screen decides what a choice changes.

| Chosen | The menu then |
|---|---|
| A size | Stays on the list, which the screen draws again with the sample in that size |
| An alignment or a sleep screen | Goes up a list |
| A typeface | Goes up a list, or stays on the list if the screen could not lay out text in it |
| A book | Closes |
| An entry of the contents | Closes, or stays on the list if the entry leads to no page |
| Light | Shows the light's page in place of the list |

The menu passes a choice to the screen even when it is the one in force.
Any choice except an entry of the contents makes the settings the reader's own, which the viewer then keeps even over settings that it could not read ([The reader's settings](settings.md)).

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
A touch is a tap on what the menu last drew: an item, Back in the title bar, or Previous or Next at the foot of a long list.
A choice moves none of the rows of the list it was made in, so a second quick tap lands on the same row as the first.
A swipe does nothing, since the menu that it asks for is already open.
The menu logs each touch and swipe, where it landed in thousandths of the page across and down, and what it landed on: `book: a touch at 990/20 in the menu: back`, `book: a swipe down from 990/20 in the menu: nothing`.

Once the screen reports that a finger has touched the panel (`NoteTouch()`), the menu is drawn for a touch screen, with Back in the title bar, and with no mark.
A button's press shows the mark again, which is where a tap or the list's option in force left it, and acts as it does on any device; the next touch hides it.
On the X4 and the X3, a strip at the foot of each list says what Back, Confirm, Left and Right do there (`UseButtonRow()`): Confirm is "Open" on a list whose items open something, "Go" on the contents, and "Choose" on a list of options.

## The light

On a device with a front light, the top list has Light, with the light's position from 0 to 100, and choosing it opens a page of controls in place of the list ([Controls](controls.md)).
The application passes the viewer the device's light (`core/light.h`), and the viewer passes it to the menu; only the T5's is driven so far, and the desktop's simulated T5 has one that keeps the level it is set to.
The page has one slider, Brightness, which starts at the position of the light as it is, which the T5's key may have changed.
The position maps to the light's current by its square, so position 10 gives 1% of the full current and position 50 gives 25%, and the dim end, where the eye tells more levels apart, takes up more of the slider.

The menu sets the light at each change of the slider, at once: at each move of a finger that holds it, and at each press of Up, Down, Right or Left, which step it by 5.
The page is due to be drawn again only once no finger holds the slider (`RedrawDue()`), and the viewer then shows it with a fast refresh, so a drag draws one page, when the finger lifts.
The light is what the reader watches while sliding, and a refresh during the drag would leave a trace of the old knob and show the position too late to steer by.
The viewer passes a finger's events on the page to the menu as they come (`TakeLight()`), not with the presses that wait for the panel, so the light follows the finger while the panel refreshes; a touch that waited for the panel, from before the page was shown, is a tap.
Back, or a touch on Back in the title bar, returns to the top list.

The menu logs each position a button sets, and the position the slider has when the finger that holds it lifts: `book: light set to 55 by a button`, `book: light set to 25 by a finger`.
It passes that position to the screen, and the viewer's settings keep it ([The reader's settings](settings.md)); the viewer sets the light to it as it starts.
Until the reader sets the light, the settings keep none, and the light stays as the device started it.

## Drawing

`Draw()` draws the list that the menu shows, or the light's page, into the viewer's panel with the viewer's menu drawer ([Drawing a menu](menus.md#drawing-a-menu)), and keeps where it drew each part, which a tap lands on, and how much room the rows have, by which Right and Left turn a long list's pages.
`LogShown()` logs what was drawn: a list's title, how many items it has and where its mark is (`book: menu: Menu, 4 items, the mark on 1`), or the light's position (`book: menu: Light, at 55`).

## Its limits

- **The lists are fixed**: the menu has the lists above and no way to add one from outside.
  A new list is a new entry in `BookMenu::List`, its labels, and a function of `BookMenu::Owner` that applies its choice.
- **Flash**: about 11 KB, as compiled for the device, of which the sample paragraph and the names of the sizes are about 600 bytes.
- **Memory**: the menu is part of the viewer's own block, and allocates nothing else except the text of a label while it builds one.

## Tests

`tests/unit/reader/book_menu_test.cpp` gives the menu a screen that keeps what the menu chooses and records each call.
It checks that:

- the top list shows what the reader chose, and has Light only on a device with a light;
- the Size list holds the sizes that the screen has, by name, with the mark on the one in force, and a chosen size reaches the screen and the menu stays on the list;
- the names of an image's sizes follow from how many it has, more than seven are numbered, and a size that the image lacks is named as the nearest it has;
- the Size list, and no other, has a sample paragraph below its items, in the size in force, and its rows stay where they are at every size;
- a choice reaches the screen even when it is the one in force;
- a typeface that the screen cannot lay out text in is marked as not available, and choosing it leaves the menu on the list;
- the Books list names each book without its ending, and choosing a book closes the menu;
- the top list has Contents, as its first item, only for a book that has a table of contents, and keeps it while the menu is open;
- the Contents list opens with the mark on the entry of the page shown without reading a label, each entry has its depth, choosing one that leads to a page closes the menu, and choosing one that does not leaves the menu on the list;
- Back closes the menu from the top list, and the menu action closes it from any list;
- a swipe does nothing, and the menu logs it;
- a tap acts on what the menu last drew, and the menu has Back only once a finger has touched the panel;
- a touch hides the mark, and a button's press shows it again, even one that does nothing else;
- a device with a row of buttons below the page has what each does at the foot of the list;
- a change that a press makes is the screen's to draw, so the menu does not report it as due to be drawn;
- the light's page opens at the light's position, each press steps the light and reaches the screen, and Back returns to the list;
- a finger on the slider sets the light at each move, and the page is due to be drawn again, and the position reaches the screen, only once the finger lifts;
- a touch that waited for the light's page is a tap.

The book viewer's tests show the menu on a panel, and check what each choice changes on the page ([The book viewer](book-viewer.md#tests)).
