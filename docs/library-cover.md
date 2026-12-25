# The open book's cover in the library

The [library](screens.md#the-library) shows the open book's cover at the start of that book's row.
`reader::LibraryCover` (`reader/library_cover.h`) makes the cover at the size of the row, and the library decides when.
The other rows have no cover.

## Its size

The room for the cover is as high as the content of the row and two thirds as wide (`PicturePlaces::RoomIn()`, [The parts of a page](page-parts.md#rows)), so the row is no higher than without it.
On an X4, that is 67 by 101 pixels.
The cover is as large as fits there with its own proportions, in the middle of the room.

## Where it comes from

- **Which picture it is**: the book's bundle records which of the book's pictures its package names as the cover.
  `reader::CoverSearch` (`reader/cover_search.h`) reads those records, 32 in a step, until it finds that one.
  The [sleep screen](sleep-drawer.md) finds its cover in the same way.
- **At the first visit**, `LibraryCover` has the viewer's [`PagePictures`](page-pictures.md) fit the cover to the room.
  That opens the EPUB to read the picture's size, makes the picture, and stores it in the [picture cache](picture-cache.md).
- **The size it has then** goes into the open book's record in the [library's index](library-index.md).
- **At a later visit**, the library passes that size to `Begin()`, and the cover comes from the cache with a few reads of the card.
  The EPUB stays closed.
- **Where the cache has lost the cover**, `LibraryCover` makes it again as at the first visit.
  The cache has 64 places, which the pictures of the books' pages use too, and gives up the picture that it stored longest ago.
- **A size that does not fill the room** in one direction, such as one from a device with another panel, counts as unknown.

The cover is one of the page's own pictures (`PagePictures::AddOwn()`): its pixels are in memory, so the library draws the row again without a read of the card.

## When the library makes it

The library begins the cover once it knows the rows of the first page.

1. **The first drawing** has an empty frame in the cover's place, so that the text of the row stays where it is.
   It waits for the search of the bundle's records, because the row of a book without a cover has no frame, but not for the cover.
2. **The library then gets the cover ready**, once the page has its titles and before it reads those of the other books.
3. **The second drawing** has the cover.
   Titles that came too late for the first drawing wait for the second too ([Titles of new books](screens.md#titles-of-new-books)).
   So the page is drawn at most twice, but such titles can appear a second or two later than they would without a cover of several megapixels.

**The frame comes first even where the cover is ready**, as when the reader turns back to the first page.
The library draws with a fast refresh, which does not clear what the panel showed before from under grays: on an X4, a cover drawn directly over the menu showed traces of the menu's text.
After the first drawing there is only paper in the frame.
When the mark moves on a page that has the cover, the library draws the page once, with the cover.

The library works on the cover while the panel refreshes and afterward, for at most 20 ms in a turn but for the end of the last step.
A press comes first, and the library goes on with the cover after it.
Another page, a choice, sleep and a failure of the panel end the making.
The library begins the cover again when it next shows the first page, or when the panel works again.

The library logs the cover's size, how long it took and whether it was made or found, or why the row has none.

## What the row shows

| The book | The start of its row |
|---|---|
| Its cover is ready | An empty frame in the first drawing, and then the cover, with a thin light line around it, which shows where a white cover ends |
| Its cover is being made | An empty frame |
| Its cover cannot be made | An empty frame |
| It names no cover | The text, with no room for a cover |
| Its cover is an SVG file | The text, with no room for a cover ([Page pictures](page-pictures.md)) |

## Its memory

The cover takes no block of memory of its own, only the 76 bytes of `LibraryCover`, and about 1.5 KB of flash with its search.
Its pixels are in the bytes that the book viewer keeps for a page's own pictures, which it does not use while the library shows.
On an X4 they take about 1.7 KB of those 16 KB.

`PagePictures` makes the cover in the first block of the [reader workspace](import-memory.md#reader-workspace), where the library also reads titles.
So the two take turns, and `LibraryCover` returns that memory as soon as the cover ends, or gives way to titles.

## Tests

`tests/unit/reader/library_cover_test.cpp` makes covers from books on a simulated card.
It checks the size of covers of several shapes, that a cover whose size is known leaves the EPUB closed, that one that the cache has lost is made again, that the making ends where the card damages every copy, and what the row shows for a book without a cover, with a drawing or with a damaged file.
It stops the making after every number of steps, and checks that the memory is free and that the cover can begin again.
It also checks that each book gets its own cover, one book after another, and how many records a step of the search reads.

`tests/unit/reader/library_screen_test.cpp` checks when the library draws the page: with the frame and then with the cover, at each visit, after a turn back to the first page and after the panel has started again, and once where only the mark moves.
It checks that the page does not wait for the cover, that the page's titles come before the making and those of the other books after it, and that a press, sleep and a failed panel end it.
`tests/unit/reader/shell_test.cpp` goes from a book to the library and back several times, and checks that the book's own pictures still show.
It also checks that titles and the cover share the workspace.
