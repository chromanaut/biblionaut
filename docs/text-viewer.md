# Trying faces on the panel

In place of the test pattern, the application can show text set in a fonts image's faces (`reader/text_viewer.h`): the card's `/layout/paragraphs.txt`, the file the [layout check](layout-check.md) sets, a page at a time.
It is for seeing faces and sizes on a panel, and the first place the hyphenator, the paragraph setter and the fonts work together in the application's loop.
On the desktop, with `BN_TEXT` naming an image `bn-font` made and `BN_STORAGE` the folder that stands for the card:

```
BN_STORAGE=card BN_TEXT=courier.bnfn ./build/window/app/desktop/biblionaut-desktop --window
```

On a device, a firmware built for it shows the same file from the card in the faces of the image in its `fonts` partition ([Fonts on a device](fonts.md#fonts-on-a-device) says how an image gets there):

```
tools/idf --device x4 -DBN_TEXT_VIEWER=ON build flash        # back to normal: -DBN_TEXT_VIEWER=OFF
```

| Button | What it does |
|---|---|
| Right, Down | The next page, by a fast refresh (every fifteenth by a half refresh) |
| Left, Up | The page before, of those gone through |
| Confirm | The next of the image's sizes, from where the page shown begins |
| Back | The sans in place of the serif, or the serif again, from the same place |

The text is read as `bn-lines` reads it: an empty line ends a paragraph, a line end inside one is a line the text ends, and what is between two asterisks is in italic.
A paragraph is set by the paragraph setter with the image's faces for its measure and the built-in table of the reader's default language, which plain text is taken to be in ([Choosing a table by language](hyphenation.md#choosing-a-table-by-language)), its lines spread to the full width but the last, with 24 pixels left round the text and a third of a line between paragraphs.
Every glyph is on a whole pixel, and as many pixels after the one before it wherever the two come, kerned as their face kerns them; and letters the face joins are drawn as its ligature, each line's by themselves, so that a word broken between two f's has an f and the hyphen on one line and its other letters joined afresh on the next ([the measure](fonts.md#reading-the-image) says how, and why).
A line is drawn by what the book viewer draws one with ([Where a line's glyphs go](line-placer.md)), which goes through each of its words with the measure's own `GlyphRun`, so what is on the page is what was counted.
What a spread line has over goes between its words in whole pixels: the same to each place, and one more to as many places as there are pixels still left, taken evenly along the line.

No picture of the page is kept.
Setting a page leaves a list of its glyphs, each with where its picture goes (12 bytes a glyph, 3,072 of them at the most), and the panel is given the page as a picture of its four levels of ink, whose strips are made from the list (`reader/glyph_panel.h`, which the book viewer shows its pages with as well) a band of 16 rows at a time as the panel asks for them, turned the way the device is held to be read, with the darker ink where two glyphs meet.
On a panel that shows four levels, as the X4's does, a page is shown first with every pixel that has any ink black; then the panel asks for the bands again, marks the pixels with one level of ink and with two, and the gray pass (see [Grays](panel-and-buttons.md#grays)) makes those light and dark gray, the drive voltages kept up between the two.
A page with no gray in it has no gray pass.
On a panel of two levels, a pixel with two or three levels of ink of the three is black.

The first page is shown by a full refresh, and the pages after it by fast refreshes, for which only the new-image plane is written and only the pixels that change are driven; but every fifteenth by a half refresh, which clears the little ghosting each fast refresh leaves.
(The book viewer shows the first page of another chapter or book by a half refresh as well.)
A fast refresh is right only if the old-image plane holds what the panel shows, in black and white ([The panel's two planes](panel-and-buttons.md#the-panels-two-planes)).
After the gray pass it holds the pass's marks instead, and on the X4's panel what either plane holds once the drive voltages are switched off is not always known (the X3's keeps them as they are).
So once a page is on the panel, the panel asks for its bands once more and writes it into the old-image plane wherever that may not hold it, from the page's list while that is still there, and only then is it free for the next page.
A page that has to be shown before that is done is shown by a half refresh.

A page can be written into the new-image plane ahead of its showing, once no page is being shown (`GlyphPanel::Prepare()`, through `core::Display::Prepare()`), so that showing it as a page turned starts its refresh at once, with nothing to write first; nothing is written ahead of the first page, nor of a page the cadence shows by a half refresh, which writes both planes anyway.
To the panel, a page written ahead is the picture it was written as until it is shown: the list changed before then is given as another picture, which the panel writes as any other, so what was written ahead is never shown for another page.
A page asked for while it is being written ahead is shown once the writing is done, and is not written again.
`GiveBackMemory()` frees the list, its bands and a picture's row, once the caller has waited until the panel is not writing a page from them.
A page whose refresh has already started finishes without them.
`TakeMemoryBack()` allocates them again.
The book viewer uses the pair to make room for the importer on a device without PSRAM.
Nothing is shown while a page is being written ahead (`WritingAhead()`), so whatever is asked meanwhile need not wait for it: the list changed stops the writing (`core::Display::Abandon()`), and the panel takes the next page at once.

Nothing in it waits.
A turn of the loop works for about 20 ms: a paragraph is read 256 bytes at a step and given to the setter a call at a step, its lines are placed one at a step and the bands written one at a step, so a paragraph of any length leaves the buttons answering.
What a button asks for is done once the page under way is set and the panel is free: a page whose refresh has not begun is given up for the one asked for, and one already shown gives up its grays.
For each page shown, a line says what it was and where the time went:

```
text: page 1, serif 30 px, 17 lines, 382 glyphs: set 3 ms, planes 8 ms, full refresh 3588 ms, gray planes 20 ms, gray pass 225 ms, old plane 19 ms
text: page 2, serif 30 px, 16 lines, 324 glyphs: set 5 ms, planes 11 ms, fast refresh 434 ms, gray planes 14 ms, gray pass 215 ms, old plane 17 ms; the end of the text
text: page 1, serif 34 px, 15 lines, 273 glyphs: set 4 ms, planes 9 ms, fast refresh 434 ms, gray planes 12 ms, gray pass 214 ms, old plane 8 ms
text: page 1, sans 34 px, 15 lines, 292 glyphs: set 3 ms, planes 7 ms, fast refresh 429 ms, gray planes 11 ms, gray pass 221 ms, old plane 11 ms
```

(From the desktop, in a build with the sanitizers: the refreshes are the simulated panel's, and the rest is no measure of a device.)
It takes about 51 KB from the heap for the X4's panel, most of it the list of glyphs, and keeps the paragraph being set, 64 KB of text at the most.

The image is read a face at a time ([Reading the image](fonts.md#reading-the-image)), since a device cannot map the whole of one: the viewer holds the regular and the italic of the serif or the sans at the size text is set in, and the fallback face of that size if the image has one, and gives them up for the next when the size or the face is changed.
A line says what it holds then: how many faces, how much of the image they are, and how much is mapped, which is more, since flash is mapped in pages of 64 KB and the table of faces takes one.
A face there is no room for is said in that line, and what would have been set in it is not drawn.
The desktop counts room as the device it simulates does.

With `-DBN_TEXT_TOUR=ON` as well (`BN_TEXT_TOUR` on the desktop) the viewer goes through the text by itself, for timing it with nobody at the buttons: from the image's smallest size to its largest, two pages in the serif or the sans and two in the other.
On an X4, with the image of the `noto` preset in its partition and a file of text on its card:

```
text: serif 22 px: 2 faces held, 288 KB of the image; 448 KB mapped
text: page 1, serif 22 px, 22 lines, 610 glyphs: set 27 ms, planes 73 ms, full refresh 3575 ms, gray planes 72 ms, gray pass 206 ms, old plane 58 ms
text: page 2, serif 22 px, 22 lines, 456 glyphs: set 21 ms, planes 50 ms, fast refresh 505 ms, gray planes 64 ms, gray pass 203 ms, old plane 51 ms
text: sans 22 px: 2 faces held, 266 KB of the image; 448 KB mapped
text: page 1, sans 22 px, 22 lines, 458 glyphs: set 22 ms, planes 48 ms, fast refresh 503 ms, gray planes 62 ms, gray pass 206 ms, old plane 48 ms
```

(and so on through 26, 30 and 34 px)

```
text: serif 38 px: 2 faces held, 691 KB of the image; 896 KB mapped
text: page 1, serif 38 px, 14 lines, 209 glyphs: set 20 ms, planes 53 ms, fast refresh 504 ms, gray planes 66 ms, gray pass 202 ms, old plane 52 ms
text: page 2, serif 38 px, 14 lines, 219 glyphs: set 1 ms, planes 55 ms, fast refresh 507 ms, gray planes 67 ms, gray pass 200 ms, old plane 54 ms
text: sans 38 px: 2 faces held, 640 KB of the image; 832 KB mapped
text: page 1, sans 38 px, 14 lines, 201 glyphs: set 22 ms, planes 50 ms, fast refresh 499 ms, gray planes 63 ms, gray pass 205 ms, old plane 49 ms
text: page 2, sans 38 px, 13 lines, 194 glyphs: set 8 ms, planes 48 ms, fast refresh 501 ms, gray planes 61 ms, gray pass 207 ms, old plane 48 ms
text: the tour is done.
```

Over the twenty pages, setting one took 41 ms at the most, kerning and ligatures and all, of which reading its paragraphs off the card is a part; making its rows from the list of glyphs and writing them to the panel took 46 to 73 ms, and about as long again for the marks of its grays, and again for the old-image plane after them.
The rest is the panel's own: a fast refresh of 498 to 507 ms (the sixteenth page, by a half refresh, 1.58 seconds) and a gray pass of 0.2.
Ten times two faces were held, 22 stretches of the image mapped in all and none refused, 896 KB mapped at the most, of an image of 10.1 MB; and 237,056 bytes of the heap stayed free.
Whether the letters are good to read at each size is for whoever looks at the panel.

Its tests give it images written by hand, on panels turned each of the four ways, and hold every pixel the panel shows to the level of its ink, worked out in the test; and `e2e.TextViewer` runs the desktop application on an image `bn-font` makes of Courier Prime and adds up the ink in the pictures the simulated panel saves: two pages of text hold the ink that `bn-font info` gives for each of its letters, and a hyphen's for each word broken, and nothing else.
It then gives the application an image of a font that joins letters, Noto Sans, and a page of words with f's in them, which has to have as many glyphs as the words come to when joined by what `bn-font info --ligatures` says the image joins.
In the unit tests a face that joins letters has each of its lines end on the margin to the pixel, whole words, joined words and words broken inside a ligature alike.

The glyph panel's tests run its refreshes through `hw::PlanePanel`, on a simulated panel that keeps its planes as the X4's does and, as the X4 would, shows a wrong picture wherever a plane holds the wrong contents.
They check that:

- a fast refresh turns a page with only the new-image plane written;
- a half refresh shows a page anew, and every fifteenth page turned, with both planes written;
- a page turned leaves nothing of the page before after a gray pass, after the drive voltages switch off at the end of a fast refresh, and after a page whose grays were left out;
- a half refresh shows a page correctly when the old-image plane was emptied before the panel wrote it again;
- the panel reports the times from a press;
- a page written ahead starts its refresh first, with nothing written before it;
- a page asked for while the panel writes it ahead is written once;
- when the list changes after a page was written ahead, the panel writes the page again and shows the list as it now is;
- when the list changes while the panel writes a page ahead, the panel writes no more of that page;
- `GiveBackMemory()` frees the memory once a page's refresh has started, the page finishes without it, and `TakeMemoryBack()` allocates it again to show another page;
- the panel writes nothing ahead of the first page, while another page is being shown, or for the page turn that the cadence shows with a half refresh.
