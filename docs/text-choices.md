# The text choices

`reader::TextChoices` (`reader/text_choices.h`) holds the choices by which the [book viewer](book-viewer.md) lays out a book's text:

- the typeface, the size, the margin, and the alignment that the reader chose;
- the width and height of the page's text;
- the [body class](face-setting.md#the-face-of-a-run) of the open book.

It passes them to the [face setting](face-setting.md), which measures the text.
The [page finder](page-finder.md) reads the page's height from them.

## Where the choices come from

`TextChoices` begins with the serif at `TextChoices::kFirstSize`, lines aligned left, and the margin that the application passes to it.
`UseSaved()` then applies the [settings](settings.md) on the card.
If the fonts have no typeface of the saved kind (serif or sans), `UseSaved()` uses the other kind.
If the fonts have neither kind, the viewer cannot start.

A choice in the menu applies immediately.
`TextChoices` passes the choice to the settings session, which saves it with the reader's place.
The margin is at most a quarter of the panel's narrower side (`MostMargin()`).

## The size of the page's text

The text is as wide as the panel, less the margin on each side.
Its height is also less the space for the [lines above and below a page](page-chrome.md).
If the image has no interface face, those lines use the reader's typeface, so their height depends on the choices.
`Apply()` therefore passes the choices to the face setting, gets the space that the lines need from `PageChrome`, and then passes the choices again with the remaining height.

## What a choice changes

Each `Choose...()` function returns whether the layout of pages has changed (`TextChoices::Change`).
`TextChoices` does not know which pages exist.
If the layout has changed, the viewer discards the pages that it laid out ahead, the page history, and the chapter's page count.
When the menu closes, the viewer lays out the page at the reader's place again.

A new size, margin, or typeface releases every face that the fonts image holds, so the panel must be at rest.
A new alignment keeps the faces.
If the fonts lack the chosen typeface, `TextChoices` restores the previous typeface and returns `kRefused`.

## The body class

The [body class](face-setting.md#the-face-of-a-run) can change while the importer is still importing the book.
The viewer tries the new class on the next page that it lays out (`TryBody()`).
The new faces change the line breaks.
The next page might then not begin where the page shown ends, or the previous page might not end where the page shown begins.
The reader would miss a line or read it twice.
If the two pages do not meet, the viewer therefore restores the previous class and lays out the page again.
Otherwise it keeps the new class (`KeepBody()`).

## Tests

```
./build/host/tests/reader_tests --gtest_filter='TextChoices.*'
```

`tests/unit/reader/book_viewer_settings_test.cpp` and `book_viewer_body_class_test.cpp` test the choices in the viewer, and which pages it discards.
