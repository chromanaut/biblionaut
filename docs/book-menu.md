# The book viewer's menu

`reader::BookMenu` (`reader/book_menu.h`) is the menu of the [book viewer](book-viewer.md): its lists, what choosing an item does, the page for the front light, and how they are drawn.
It is a [menu](menus.md) with the book viewer's lists in it, and it holds none of what the reader chose.
The viewer decides when the menu is on the panel, passes it each press that waits for it, and applies each choice.

## Its lists

- **Font**: Size, the sizes the fonts image has; and Typeface, the serif or the sans.
- **Alignment**: left, as in the book, or justified.
- **Sleep screen**: the book's cover, a band over the page, or a plain page ([Going to sleep](book-viewer.md#going-to-sleep)).
- **Light**, on a device with a front light that the firmware drives: a page with a slider ([The light](#the-light)).
- **Books**: the books on the card, with the open book among them.
  The list names each book as its EPUB is named, without the `.epub` ending.

The top list shows what is in force beside each name: `Font: serif, 30 px`, `Alignment: left`, `Sleep screen: the cover`, `Light: 55`.
A list of options opens with its mark on the option in force.
The Typeface list marks a typeface that the image has no face for "(not available)".

## Choosing

The menu requests what the reader has chosen from the screen it belongs to (`BookMenu::Owner`, which the book viewer implements) each time it needs a label: the kind of face and its size, the sizes the image has, the alignment, the sleep screen, and the books.
It passes each choice to that screen, which applies it.
So the menu decides which lists there are, what each item says, and which option an item is; the screen decides what a choice changes.

| Chosen | The menu then |
|---|---|
| A size, an alignment or a sleep screen | Goes up a list |
| A typeface | Goes up a list, or stays on the list if the screen could not lay out text in it |
| A book | Closes |
| Light | Shows the light's page in place of the list |

The menu passes a choice to the screen even when it is the one in force.
Any choice makes the settings the reader's own, which the viewer then keeps even over settings that it could not read ([The reader's settings](settings.md)).

## Presses and touches

`Take()` acts on one press that waited for the menu, and returns whether nothing changed, the menu changed and is to be drawn again, or the menu closed.
A button's press acts as its action does in any menu ([Actions and menus](menus.md)).
A touch is a tap on what the menu last drew: an item, Back in the title bar, or Previous or Next at the foot of a long list.
A swipe does nothing, since the menu that it asks for is already open.
The menu logs each touch and swipe, where it landed in thousandths of the page across and down, and what it landed on: `book: a touch at 990/20 in the menu: back`, `book: a swipe down from 990/20 in the menu: nothing`.

Once the screen reports that a finger has touched the panel (`NoteTouch()`), the menu is drawn for a touch screen, with Back and the foot; a device whose buttons alone are used keeps the menu as it was.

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

`Draw()` draws the list that the menu shows, or the light's page, into the viewer's panel with the viewer's menu drawer ([Drawing a menu](menus.md#drawing-a-menu)), and keeps where it drew each part, which a tap lands on.
`LogShown()` logs what was drawn: a list's title, how many items it has and where its mark is (`book: menu: Menu, 4 items, the mark on 1`), or the light's position (`book: menu: Light, at 55`).

## Its limits

- **The lists are fixed**: the menu has the lists above and no way to add one from outside.
  A new list is a new entry in `BookMenu::List`, its labels, and a function of `BookMenu::Owner` that applies its choice.
- **Flash**: about 11 KB, as compiled for the device.
- **Memory**: the menu is part of the viewer's own block, and allocates nothing else except the text of a label while it builds one.

## Tests

`tests/unit/reader/book_menu_test.cpp` gives the menu a screen that keeps what the menu chooses and records each call.
It checks that:

- the top list shows what the reader chose, and has Light only on a device with a light;
- the Size list holds the sizes that the screen has, with the mark on the one in force, and a chosen size reaches the screen and the menu goes up a list;
- a choice reaches the screen even when it is the one in force;
- a typeface that the screen cannot lay out text in is marked as not available, and choosing it leaves the menu on the list;
- the Books list names each book without its ending, and choosing a book closes the menu;
- Back closes the menu from the top list, and the menu action closes it from any list;
- a swipe does nothing, and the menu logs it;
- a tap acts on what the menu last drew, and the menu has Back only once a finger has touched the panel;
- a change that a press makes is the screen's to draw, so the menu does not report it as due to be drawn;
- the light's page opens at the light's position, each press steps the light and reaches the screen, and Back returns to the list;
- a finger on the slider sets the light at each move, and the page is due to be drawn again, and the position reaches the screen, only once the finger lifts;
- a touch that waited for the light's page is a tap.

The book viewer's tests show the menu on a panel, and check what each choice changes on the page ([The book viewer](book-viewer.md#tests)).
