# The glyph panel

`ui::GlyphPanel` (`ui/glyph_panel.h`) holds one page as a list of glyphs, rectangles, and pictures, and shows that page on the e-ink panel.
The [book viewer](book-viewer.md), the library, their [menus](menus.md) and notes, and the [controls viewer](controls.md#the-controls-viewer) draw with it.
`bn-pages` uses it to draw images of pages ([A chapter in pages](pages.md)).

On an X4, a bitmap of a whole page in four levels would take 96 KB of the few hundred KB of RAM.
The glyph panel therefore keeps only the list, and draws the page from it in *bands* of `kBandRows` rows, each when the panel requests it.
`core::Display` calls these bands strips.

## The list of a page's glyphs

The code that lays out a page calls `Place()` for each glyph, with the position of the pen and the baseline.
An entry of the list holds the glyph's position, its size, and the offset of its bitmap in the fonts image.
The glyph panel reads the bitmap each time it draws a band, so the caller must hold the glyph's face until the page is shown ([Reading the image](fonts.md#reading-the-image)).

The list has room for `kMostGlyphs` entries, or for fewer if the owner calls `LimitPlacements()` before `Start()`.
The glyph panel leaves out every entry that does not fit, and `LeftOut()` returns how many.

### Glyphs from another source

Firmware that draws glyphs on demand gives the glyph panel a `GlyphSource` ([Fonts](fonts.md)).
The source supplies bitmaps through *handles*: the entry of such a glyph holds a handle instead of an offset.
The source can assign handles at two times:

- **When the caller places a glyph**, in `Handle()`.
  A face that only measures text can give all of its glyphs the same blank bitmap, so the offset of that bitmap does not identify the glyph.
  The source must therefore assign the handle while it still has the face and the glyph's index.
- **Before the glyph panel draws the first band**, in `Resolve()`, which can also assign handles to other entries.

The bitmaps must stay readable until the glyph panel calls the source's `Clear()`, because the panel can request the bands several times.
If the source cannot supply a bitmap, the glyph panel draws a hollow box of the glyph's size, so that a missing letter does not look like a space.

The source can keep its data in the unused end of the list (`SpareInk()`).
It takes bytes from the end backward, and the data stays in place until `Clear()`.
Before the glyph panel calls `Handle()`, it reserves the entry of the glyph that the caller is placing.
If a later entry would overlap the bytes that the source has taken, the glyph panel leaves the entry out.

The book viewer calls `EndPageText()` before it adds the header, the footer, or controls.
In `Resolve()`, the source can then distinguish the text of the page from the interface (`PageTextCount()`).

## Rectangles

The list also holds rectangles, from which screens make lines, bars, and blocks:

- `PlaceInk()` fills a rectangle with one level of ink, from light gray to black.
- `Invert()` inverts everything that the caller has already placed in the rectangle, so black text on white becomes white text on black.
  It does not affect pictures, or anything that the caller places later.

The list holds a rectangle in pieces of at most 255 by 255 pixels, and each piece takes one entry.

## Pictures

`PlacePicture()` adds a picture of the book as a box, and the glyph panel gets its pixels from a `draw::PictureRows` ([Pictures on a page](page-pictures.md)).
The glyph panel keeps one row of a picture at a time.

Each time the panel requests the bands, the glyph panel requests the rows of each picture once, in order from the top.
The object that supplies the rows can therefore read them from the card in sequence.
To keep that order, it divides a page with a picture into bands of the page's rows.
If the panel is mounted a quarter turn from the reading orientation, as the X4's is, such a band is a [window](panel-and-buttons.md#windows-of-a-plane) as tall as the panel.
A window takes slightly longer to write than whole rows, so the glyph panel divides a page without a picture into bands of the panel's own rows.

## Drawing a band

The panel can request the bands of a page three times, and something waits for them each time: the refresh, the grays, and then the next fast refresh ([Showing a page](#showing-a-page)).
`ui::InkBand` (`ui/ink_band.h`) therefore draws and converts 16 pixels at a time:

- **The band stores the page's rows in 32-bit words**, with two bits of ink for each pixel.
  A glyph's bitmap also has two bits for each pixel, so the band reads up to 16 pixels at once, shifts them into place, and combines them with the ink already there.
- **The band keeps the page's orientation until it has all the ink.**
  Every device's panel is mounted a quarter turn from the page, so each pixel in a row of a glyph belongs to a different byte of the panel's format.
  The band turns the finished pixels in squares of four by four, and skips blocks that hold only paper.
- **`kBandRows` is the number of pixels in a word.**
  On a panel mounted a quarter turn, that many rows are the same number of the page's columns, so each row of the band is one word.

A panel requests a band in one of two formats:

- **Levels**, with two bits for each pixel (`core::PanelPicture::Strip()`), for `hw::LevelPanel`.
- **The bits of the controller's planes**, with one bit for each pixel (`core::PanelPicture::WriteBits()`), for `hw::PlanePanel`.
  A `core::PlaneRule` states which levels set the bits of a plane.
  The band makes these bits directly from the ink, so that `PlanePanel` need not convert levels.

Only the desktop tools and the tests draw for a panel that is not mounted a quarter turn from the page.
The band converts the pixels for such a panel one byte at a time, which is slower but needs little code.

## Leaving things out of a page

Apart from `Invert()`, ink only darkens a page, so a caller cannot cover a glyph with paper.
It can take things out of the list instead:

- `LeaveOutFrom()` removes each glyph that reaches a given row or is below it, and cuts off rectangles and pictures at that row.
  The [menu drawer](menus.md) uses it to make room for the band that the device shows while it sleeps.
- `LeaveOutPassing()` removes the glyphs that the caller marked with `MarkPassing()`.
  The menu drawer marks the battery's charge, which would become wrong while the page stays on the panel.

## Rounded corners

Some panels have rounded corners, and report the radius in `core::DisplaySize`.
`SafeHorizontalInset(top, height)` returns how many pixels a layout must leave free on each side of `height` rows from `top` on, so that the corners do not cut off their content.
It returns zero if the corners are square or the rows do not reach them.
The glyph panel does not clip or move anything by itself.

## Showing a page

`Show()` passes the page to the panel, and `Tick()` runs the panel's work until a given time.
Neither waits for the panel.

Each pixel has one of four levels of ink.
If two things overlap, the glyph panel draws the darker ink.
A panel such as the X4's first shows the page in black and white, with every gray pixel black.
If the page has any gray, the panel then requests the bands again for a second pass, which shows the grays ([Grays](panel-and-buttons.md#grays)).
A panel with only two levels shows the two darker levels of ink as black, and light gray as white.

`Show()` takes a `Change`, which states how the page follows the previous page and determines the refresh:

| `Change` | The page | Refresh |
|---|---|---|
| any | the first page after `Start()` | full, or half after `StartWithHalfRefresh()` |
| `kTurn` | the next or the previous page | fast, and half for every `kHalfEvery`th page |
| `kMore` | the same page with more on it | fast, and not counted as a page |
| `kAnew` | anything else, such as another chapter | half |

A fast refresh drives only the pixels that change, and leaves faint traces of earlier pages (ghosting), which a half refresh clears.

A fast refresh is correct only if the controller's old-image plane holds the page that the panel shows ([The panel's two planes](panel-and-buttons.md#the-panels-two-planes)).
After a gray pass, and on some panels after the drive voltages switch off, the plane may hold something else.
The panel then requests the bands once more after it has shown the page, and writes them into the old-image plane.
The list must therefore stay unchanged until `Tick()` returns `kShown`.
If the caller changes the list earlier, the old-image plane may be wrong, and the panel then shows the next page with a half refresh.

To show something else sooner, a caller can:

- abandon a page whose refresh has not started, with `GiveUp()` or by changing the list;
- make the panel skip the grays, with the `hurried` argument of `Tick()`.

## Writing a page ahead

After the panel has shown a page, the caller can put the next page in the list and call `Prepare()`.
The panel then writes that page into the new-image plane without showing it, and a later `Show()` starts the refresh immediately, whether fast or half.
`Prepare()` returns false before the first page, while the panel is busy with a page, and if the panel cannot write ahead.

- If the caller calls `Show()` while the panel is still writing the page, the panel continues from the band that it has reached.
- If the list changes while the panel is writing, the glyph panel stops the writing, and the panel can accept the next page immediately.
- If the list changes after that, the glyph panel passes the changed page to the panel as a different `core::PanelPicture` object (`pages_`), so that the panel writes it in full.

## Its memory

`Start()` allocates the list, the ink of one band, and one row of a picture.
It also allocates the levels of one band, unless the panel requests every band as bits (`core::Display::MostPlaneStripBytes()`).
The list is by far the largest: `kMostGlyphs` entries of 12 bytes, or the limit from `LimitPlacements()`.
On a device without PSRAM, such as the X4, the reading firmware sets a lower limit (`fonts::FontBudget::kSmallReaderPlacements`).

`GiveBackMemory()` frees this memory, and `TakeMemoryBack()` allocates it again.
The book viewer uses them on a device without PSRAM to make room for the importer ([Sharing page memory with the importer](import-memory.md)).
The caller must first wait until the panel has finished writing the page (`Writing()`).
A refresh that has started finishes without the list.

## After the panel fails

If the panel fails (`core::Display::Failed()`), the glyph panel shows nothing until `StartAgain()` starts the panel successfully.
It keeps its memory and the list.
It shows the next page with a full refresh, because the panel may still show part of a page.

## Tests

```
./build/host/tests/ui_tests --gtest_filter='GlyphPanel.*'
```

`tests/unit/ui/glyph_panel_test.cpp` shows pages through `hw::PlanePanel` on a simulated panel.
Like the X4's panel, the simulated panel shows wrong pixels if a plane holds the wrong contents before a refresh.
`tests/unit/ui/ink_band_test.cpp` compares `InkBand` with a band that draws pixel by pixel, for random shapes, sizes, and turns.
`e2e.BookViewer` adds up the ink in the images that the desktop's panel saves, and compares the sum with the ink that `bn-font info` reports for the letters of the page.
