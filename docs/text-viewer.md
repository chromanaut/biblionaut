# The text viewer

Instead of the test pattern, the application can show text laid out in a fonts image's faces (`reader/text_viewer.h`).
The text is the card's `/layout/paragraphs.txt`, the file that the [layout check](layout-check.md) lays out, and the viewer shows it a page at a time.
The viewer is for looking at faces and sizes on a panel, and it is the first place in the application's loop where the hyphenator, the paragraph setter and the fonts work together.
On the desktop, set `BN_TEXT` to an image that `bn-font` made and `BN_STORAGE` to the folder that stands for the card:

```
BN_STORAGE=card BN_TEXT=courier.bnfn ./build/window/app/desktop/biblionaut-desktop --window
```

On a device, a firmware built with the viewer shows the same file from the card in the faces of the image in its `fonts` partition ([Fonts on a device](fonts.md#fonts-on-a-device) explains how to write an image there):

```
tools/idf --device x4 -DBN_TEXT_VIEWER=ON build flash        # back to normal: -DBN_TEXT_VIEWER=OFF
```

| Button | What it does |
|---|---|
| Right, Down | Shows the next page with a fast refresh (every fifteenth page with a half refresh) |
| Left, Up | Shows the previous page |
| Confirm | Switches to the image's next size, starting from the beginning of the page on screen |
| Back | Switches from the serif to the sans, or back to the serif, starting from the same place |

On a touch screen, tap the left third to go back a page and anywhere else to go forward.
Swipe down from the top edge and tap **Size** to cycle sizes or **Typeface** to switch faces.
Tap **Back** at the top right or swipe right from the left edge to return to the page unchanged.

The viewer keeps where each page it has shown begins, as a byte of a paragraph's text, which means the same place in any size or face.
After a change of size or face, the viewer lays out the page shown again, starting with the line that holds the page's first word, and the page keeps its number.
Because the viewer keeps where the pages before it began, Left or Up then shows the previous page, laid out in the new size or face from where that page began.
The viewer then lays out the pages after that page again from its end, so going forward from any page never skips text or shows any twice.
Going back over pages that began in another size or face can repeat or skip a few lines between two of them, because each page begins where it began in the other size or face.

The viewer reads the text as `bn-lines` does: an empty line ends a paragraph, a line end inside a paragraph ends a line of the text there, and text between two asterisks is italic.
Unlike `bn-lines`, the viewer limits how long a paragraph can be, and cuts a longer one (the limits are below).
The paragraph setter lays out each paragraph: it measures the paragraph with the image's faces, and hyphenates it with the built-in table of the application's default language, which the viewer assumes plain text is in ([Choosing a table by language](hyphenation.md#choosing-a-table-by-language)).
The viewer justifies every line to the full width except the last line of a paragraph and a line that ends where the text ends a line.
The viewer leaves a 24-pixel margin around the text (`TextViewer::kMargin`) and puts a third of a line between paragraphs.
Every glyph sits on a whole pixel, and each glyph is the same number of pixels after the glyph before it wherever that pair occurs, kerned as their face kerns them.
The viewer draws letters that the face joins as the face's ligature, and joins the letters of each line on their own, so a word broken between two f's has an f and the hyphen on one line and its remaining letters joined afresh on the next ([the measure](fonts.md#reading-the-image) explains how, and why).
The viewer draws a line with the same code the book viewer uses ([The line placer](line-placer.md)), which draws each of the line's words with the measure's own `GlyphRun`, so the page shows exactly what the measure measured.
In a justified line, the line placer spreads the leftover width between the words in whole pixels: each gap receives the same number of pixels, and as many gaps as there are pixels still left over receive one more, spread evenly along the line.

The viewer keeps no picture of the page.
Laying out a page produces a list of its glyphs, each with the position of its picture (12 bytes per glyph, at most 3,072 glyphs).
Normally the list records each picture's offset in the fonts image.
When measured glyphs share one blank area, an optional glyph source can give the panel a handle at placement time, while the face and shaped glyph index are available.
The handle occupies the same four bytes as the offset.
The source resolves the list before the first band and keeps the pictures available through both passes until the panel clears the list.
During placement the panel reserves the next list entry before the source can borrow unused bytes at the end for extra glyph handles.
During resolution the source can borrow more of the same space for glyph pictures.
Both grow backward from the end and stay in place until the panel clears the page.
Later additions to the list must fit before the borrowed bytes.
If a source cannot supply a picture, the panel draws a hollow box in the measured bounds of the missing glyph.
The panel receives the page as a picture with four levels of ink, whose strips the glyph panel makes from the list (`ui/glyph_panel.h`, which the book viewer also uses to show its pages).
The glyph panel makes them one band of 16 rows at a time, as the panel requests them, rotated to the orientation in which the device is held for reading, with the darker ink where two glyphs overlap.

A layout can ask `GlyphPanel::SafeHorizontalInset(top, height)` how many pixels to leave on each side of a horizontal band in reading orientation.
The glyph panel uses the corner radius that the display reports in `core::DisplaySize` and rounds the clearance up to a whole pixel at the end of the band nearest the top or bottom edge.
It returns zero for square corners and for bands outside the rounded corners.
The query leaves the page dimensions and drawing area unchanged.

Besides glyphs, the list holds rectangles, from which the reader's screens and the lines on a book's page are drawn.
`PlaceInk()` fills a rectangle with a level of ink, from light gray to black: a line, a bar or a block.
`Invert()` turns each pixel of a rectangle into its opposite, as everything placed before it left the pixel, so text placed first shows as paper on black.
What is placed afterward in an inverted rectangle is not inverted, and neither is a picture whose rows its owner supplies.
A rectangle needs no picture and none of its owner's bytes.
The list keeps it in pieces of at most 255 by 255 pixels, each of which takes the room of a glyph.

Apart from an inverted rectangle, ink only darkens, so nothing placed on a page shows paper over a glyph.
To show something else across the foot of a page, the caller first leaves out of the list every glyph that reaches a row and below, and the rows of each rectangle and each picture from there down (`LeaveOutFrom()`), as the book viewer's band does when the device sleeps ([The book viewer](book-viewer.md#going-to-sleep)).
A caller can also mark glyphs that stop being true while the page stays on the panel (`MarkPassing()`), as the book viewer's battery charge does.
`LeaveOutPassing()` then leaves them out, wherever on the page they are.
The book viewer calls `EndPageText()` before adding page chrome or controls.
A glyph source can use `PageTextCount()` during resolution to identify that first part of the list, even after either cut.
Clearing the list clears the count.

On a panel that shows four levels, as the X4's does, the panel first shows the page with every pixel that has any ink in black.
The panel then requests the bands again and marks the pixels with one level of ink and those with two, and the gray pass (see [Grays](panel-and-buttons.md#grays)) turns them light gray and dark gray; the drive voltages stay on between the two.
A page with no gray in it has no gray pass.
On a panel with two levels, a pixel with two or three of the three levels of ink is black.

The viewer shows the first page with a full refresh and the following pages with fast refreshes, for which the panel writes only the new-image plane and drives only the pixels that change.
It shows every fifteenth page turned with a half refresh, though, which clears the slight ghosting that each fast refresh leaves.
(The book viewer also shows the first page of another chapter or book with a half refresh.)
A fast refresh is correct only if the old-image plane holds what the panel shows, in black and white ([The panel's two planes](panel-and-buttons.md#the-panels-two-planes)).
After the gray pass, the old-image plane holds the pass's marks instead.
On the X4's panel, the firmware cannot always know what either plane holds after the drive voltages switch off (the X3's panel keeps both planes as they are).
So once a page is on the panel, the panel requests its bands once more and writes the page into the old-image plane wherever that plane may not hold it, from the page's list while the list is still there.
Only then is the panel free for the next page.
If the viewer must show a page before then, the panel shows it with a half refresh.

Once the panel has finished showing a page, the glyph panel can pass the panel a page to write into the new-image plane before the page's refresh (`GlyphPanel::Prepare()`, through `core::Display::Prepare()`), so that when the viewer turns to that page, its refresh starts at once with nothing to write first.
The glyph panel passes the panel nothing to write ahead of the first page.
A page that the cadence shows with a half refresh is written ahead like any other, since a half refresh needs only the new-image plane.
The panel treats a page written ahead as a fixed picture until it shows that page.
If the list changes before then, the glyph panel passes the panel the new list as another picture, which the panel writes like any other, so the panel never shows what it wrote ahead for a different page.
If the viewer requests a page while the panel writes it ahead, as a page turned or anew, the panel continues the writing from the band it had reached, starts the refresh after the last band, and writes no band twice.
`GiveBackMemory()` frees the list, its bands and a picture's row, once the caller has waited until the panel is not writing a page from them.
A page whose refresh has already started finishes without them.
`TakeMemoryBack()` allocates them again.
The book viewer uses this pair to make room for the importer on a device without PSRAM.
After the panel fails (`core::Display::Failed()`), the glyph panel shows nothing until `StartAgain()` starts the panel again.
It keeps its memory and the list, and shows the next page with a full refresh, as it does the first page of all, because the panel may show part of a page.
The panel shows nothing while it writes a page ahead (`WritingAhead()`), so a request made meanwhile does not have to wait for the writing.
When the list changes, the glyph panel stops the writing (`core::Display::Abandon()`), and the panel accepts the next page at once.

Nothing in the viewer waits.
In each turn of the loop the viewer works for about 20 ms.
In each step, the viewer reads 256 bytes of a paragraph, makes one call of the setter or places one line, or the glyph panel makes one band and the panel writes it, so the buttons keep responding during a paragraph of any length.
The viewer acts on a button once the page in progress is laid out and the panel is free.
It abandons a page whose refresh has not begun in favor of the page requested, and it skips the grays of a page that the panel has already shown.
For each page shown, the viewer logs a line that states which page it was, counted from the first page of the text, and where the time went.
Here the viewer shows two pages, switches to the other size and then to the sans, and goes back a page:

```
text: page 1, serif 34 px, 19 lines, 286 glyphs: set 2 ms, planes 8 ms, full refresh 3586 ms, gray planes 9 ms, gray pass 221 ms, old plane 8 ms
text: page 2, serif 34 px, 18 lines, 272 glyphs: set 2 ms, planes 11 ms, fast refresh 428 ms, gray planes 11 ms, gray pass 223 ms, old plane 9 ms; the end of the text
text: page 2, serif 30 px, 17 lines, 279 glyphs: set 10 ms, planes 10 ms, fast refresh 428 ms, gray planes 15 ms, gray pass 216 ms, old plane 9 ms; the end of the text
text: page 2, sans 30 px, 17 lines, 279 glyphs: set 5 ms, planes 15 ms, fast refresh 439 ms, gray planes 18 ms, gray pass 218 ms, old plane 9 ms; the end of the text
text: page 1, sans 30 px, 21 lines, 375 glyphs: set 3 ms, planes 13 ms, fast refresh 436 ms, gray planes 17 ms, gray pass 224 ms, old plane 22 ms
```

(This output is from the desktop, in a build with the sanitizers: the refreshes are the simulated panel's, and the other times are no measure of a device.)

At start, the viewer allocates about 51 KB for the X4's panel, most of it for the list of glyphs, and 140 KB for the paragraph that it is laying out.
If the heap cannot supply that, the viewer logs that it cannot allocate the memory, and shows nothing.
Laying out a page allocates nothing except 8 bytes in the list of where the pages begin.
A paragraph has these limits:

| What a paragraph can have | At most | Set by |
|---|---|---|
| Text, with a byte for each line end inside the paragraph | 65,536 bytes | `TextViewer::kMostParagraphBytes` |
| Asterisks, each of which changes the style | 512 | `TextViewer::kMostStyleChanges` |
| Lines, as laid out | 3,072 | `TextViewer::kMostParagraphLines` |

The viewer cuts the paragraph at the first of these limits, and goes on with the text after the next empty line.
So a text file with no empty line in it is one paragraph, and the viewer shows only its beginning, however long the file is.
A larger size or a wider face needs more lines for the same text, so it can cut a very long paragraph sooner.
In Noto Serif or Noto Sans, English prose with no line ends of its own reaches the limit on text first: on an X4 at 38 px, where a line holds about 22 bytes, 65,536 bytes need about 3,000 lines (calculated).
In a face as wide as Courier Prime at 38 px, it reaches the limit on lines first.
If a change of size cuts the paragraph before the place where the page shown begins, the page shows the next paragraph.

The viewer reads the image one face at a time ([Reading the image](fonts.md#reading-the-image)), because an X4 or an X3 cannot map the whole of a large image.
It holds the regular and the italic of the serif or the sans at the size the text is laid out in, and the fallback face of that size if the image has one.
When the size or the face changes, it releases them and holds the next ones.
It then logs a line that states what it holds: how many faces, how much of the image they occupy, and how much is mapped, which is more, because flash is mapped in 64 KB pages and the table of faces occupies one page.
That line also reports any face that there is no room for, and the viewer does not draw the text that would have used that face.
The desktop counts room the same way as the device it simulates.

With `-DBN_TEXT_TOUR=ON` as well (`BN_TEXT_TOUR` on the desktop), the viewer pages through the text by itself, so that it can be timed with nobody at the buttons.
It goes from the image's smallest size to its largest, and shows two pages in the serif or the sans and two in the other at each size.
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

Over the twenty pages, laying out a page took at most 41 ms, including kerning, ligatures and reading the page's paragraphs from the card.
Making a page's rows from the list of glyphs and writing them to the panel took 46 to 73 ms; writing the marks for its grays took about as long again, and so did writing the old-image plane after them.
The rest of the time is the panel's own: a fast refresh took 498 to 507 ms (the sixteenth page, which the viewer showed with a half refresh, took 1.58 seconds), and a gray pass took 0.2 seconds.
Each of the ten times the viewer changed faces (serif and sans at each of the five sizes), it held two faces.
It mapped 22 stretches of the image in all, and none of the mappings failed.
At most 896 KB of the 10.1 MB image was mapped at once.
The run left 237,056 bytes of the heap free, but did not include the 140 KB that the viewer allocates for a paragraph: with it, about 94,000 bytes stay free (calculated).
The person looking at the panel judges whether the letters are easy to read at each size.

The viewer's tests pass it hand-written images on panels rotated each of the four ways, and check every pixel the panel shows against the level of its ink, which the test computes itself.
`e2e.TextViewer` runs the desktop application on an image that `bn-font` makes of Courier Prime and adds up the ink in the pictures that the simulated panel saves.
Two pages of text must hold exactly the ink that `bn-font info` reports for each of their letters, plus a hyphen's ink for each broken word, and nothing else.
The test then passes the application an image of a font that joins letters, Noto Sans, and a page of words with f's in them.
That page must have as many glyphs as the words have once joined by the ligatures that `bn-font info --ligatures` reports for the image.
In the unit tests, with a face that joins letters, each line ends exactly on the margin, to the pixel, whether it ends with a whole word, a joined word, or a word broken inside a ligature.

The glyph panel's tests run its refreshes through `hw::PlanePanel`, on a simulated panel that keeps its planes as the X4's panel does and that, like the X4, shows a wrong picture wherever a plane holds the wrong contents.
They check that:

- a fast refresh turns a page after writing only the new-image plane;
- a half refresh shows a page anew, and every fifteenth page turned, after writing only the new-image plane;
- turning a page leaves no trace of the previous page after a gray pass, after the drive voltages switch off at the end of a fast refresh, and after a page whose grays were skipped;
- a half refresh shows a page correctly when the old-image plane was emptied before the panel wrote it again;
- the panel reports the times measured from a button press;
- a page written ahead starts its refresh first, with nothing written before it;
- a page turned to before the panel has written any of it ahead, part way through, or after its last band, is written once, into the new-image plane alone, and the panel times only the bands it writes after the request;
- a page requested anew part way through writing it ahead is written once too, into the new-image plane alone;
- the panel writes ahead the page turn that the cadence shows with a half refresh, and starts that refresh first;
- when the list changes after a page was written ahead, the panel writes the page again and shows the list as it now is;
- when the list changes while the panel writes a page ahead, the panel writes no more of that page;
- `GiveBackMemory()` frees the memory once a page's refresh has started, the page finishes without it, and `TakeMemoryBack()` allocates it again to show another page;
- the panel writes nothing ahead of the first page, or while another page is being shown.
