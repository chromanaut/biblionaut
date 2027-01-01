# The text choices

`reader::TextChoices` (`reader/text_choices.h`) holds how the [book viewer](book-viewer.md) lays out a book's text: the typeface, the size, the margin, and the alignment that the reader chose, the size of the page's text, and the body class of the open book.
It passes them to the [face setting](face-setting.md), which lays the text out.
The [page finder](page-finder.md) reads the page's height from them.

## Where the choices come from

The class begins with the serif at 30 pixels (`TextChoices::kFirstSize`), lines aligned left, and the margin that the application passes it.
`UseSaved()` then applies the choices in the [settings](settings.md) on the card.
If the fonts image has no face of the saved kind, it uses the other kind, and the viewer cannot start if the image has neither a serif nor a sans.

A choice in the menu applies at once.
The class gives it to the settings session, which saves it with the reader's place.
The margin is at most a quarter of the panel's narrower side (`MostMargin()`).

## The size of the page's text

The text is as wide as the panel less the margin on each side.
Its height is also less the room of the [lines above and below a page](page-chrome.md).
Those lines are in the reader's typeface where the image has no interface face, so `Apply()` chooses the faces, asks the lines how much room they take, and then chooses the faces again for the height that is left.

## What a choice changes

Each choice returns whether pages are now laid out differently (`TextChoices::Change`).
The class does not know which pages exist: where the layout changed, the viewer discards the pages laid out ahead, the page history, and the chapter's page count, and lays out the page around the reader's place once the menu closes.

A new size, margin, or typeface releases every face that the fonts image holds, so the panel must be at rest.
A new alignment keeps them.
If the image lacks the chosen typeface, the class returns to the one before and reports that the choice was refused.

## The body class

The [body class](face-setting.md) can change while the book is still being imported.
The viewer tries the new class on the next page that it lays out (`TryBody()`).
It keeps the class (`KeepBody()`) only if that page begins or ends where the page shown does, so that no line is skipped or shown twice.
Otherwise it returns to the class before.

## Tests

`tests/unit/reader/text_choices_test.cpp` checks the defaults, the size of the text, what each choice reports, a typeface that the image lacks, and the trial of a body class.
It also checks that a new size, typeface, or book releases the faces that the text before it used.
`book_viewer_settings_test.cpp` and `book_viewer_body_class_test.cpp` check which pages the viewer discards.
