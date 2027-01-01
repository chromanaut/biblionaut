# The page finder

`PageFinder` (`books/page_finder.h`) finds the page that the [book viewer](book-viewer.md) requests, and lays it out.
It opens the chapter in the book's [bundle](bundle.md), and the [chapter pager](chapter-pager.md) chooses the page and lays out its lines.
The viewer then draws the page from those lines with the [page drawer](page-drawer.md).

The finder also works ahead, so that the next press does not have to wait for a layout:

- It lays out the *next page* and the *previous page*, the pages after and before the page shown, if they are in the same chapter.
- On the last page of a chapter, it looks for the first page of the next chapter.
- It lays out the chapter's pages so that the viewer can count them, because the footer shows the page's number ([The book viewer](book-viewer.md#the-lines-above-and-below-a-page)).

## Goals

The viewer passes a `Goal` to `Go()`: a chapter, how to enter the chapter, and the direction to search in.

| `Entry` | The page |
|---|---|
| `kStart` | The chapter's first page |
| `kEnd` | The chapter's last page |
| `kDown` | The page that begins with the line at a place. The place where the page shown ends gives the next page |
| `kUp` | The page that ends above a place. The place where the page shown begins gives the previous page |
| `kAbout` | The page to show on entering the chapter at a place, such as an entry of the table of contents, or the page shown after the reader changes the text size |

A goal can have an id, such as the id to which an entry of the contents points.
The finder then finds the id in the chapter, and uses its place.
If the id is after all of the chapter's text, the finder returns the chapter's last page.
If the chapter does not have the id, the finder logs this, and uses the goal's own place.

`GoWhereLeft()` finds the page where the reader left the book ([Saved places](place-file.md)).
If the importer has remade the bundle under other text rules, the finder looks for the place by its position in the source document.

## Finding the chapter

The finder searches through the book's documents in the goal's direction:

- **It skips a document with nothing to show**: an empty one, or one that is not a chapter.
  The next page after a chapter's last page is therefore the first page of the next chapter that has something to show.
  `PageFinder::HoldsOf()` states this rule, and [`ImportAheadChooser`](import-ahead-chooser.md#choosing-a-chapter) uses it too.
- **It stops at a chapter that is not imported** (`kNotImported`).
  The viewer imports the chapter and calls `Again()`, which continues the same search.
- **It stops at a chapter that the importer refused** (`kRefused`).
  The viewer shows a note instead of a page, for every `Entry`.
- **It stops after the last page of a chapter that the importer cut short** (`kCutShort`).
  The viewer shows a note there too.
  The finder returns the note for a goal that enters the chapter at its end, or at the place after its last line.
- **It skips a chapter whose bytes are damaged**, and logs the reason.
  The reader can then still read the rest of the book.
- **It stops if the card fails a read** (`kCardFailed`), and keeps its goal.
  The next read may succeed.
  If the finder skipped the chapter instead, the viewer would show a page of another chapter, and save it as the place where the reader left the book.
  The caller must open the bundle's file again before it calls `Again()`, because storage may refuse every read of a file after one has failed ([Storage](storage.md)).
  The viewer retries once, and then keeps the page shown.

If no chapter is left in that direction, the finder returns `kNoChapter`, and the viewer keeps the page shown.
If the goal has no direction, as when the viewer lays out the page shown again, the finder returns `kNotAgain` instead of skipping the chapter.

## The start of a chapter

The importer takes several seconds for a long chapter, and the first page needs only the chapter's beginning.
So the viewer can import only [the start of a chapter](chapter-import.md#the-start-of-a-chapter), and `StartWanted()` returns how much of it the page needs:

- For a chapter's first page, or a page at an id: `kStartCharacters` characters from the chapter's beginning or from the id.
  This is more than a page holds at the smallest text size.
  If the book's [body class](face-setting.md) is not settled, the finder adds `layout::kBodyClassCharacters`, so that the chapter's own text settles the class before the finder lays out the page.
- For any other page: the whole chapter.

The finder shows a page of a start only if the page ends before the start does.
The pager stops at the first line that does not fit, so this page has the same lines as in the whole chapter.
Otherwise, the finder returns `kNotImported`, and `StartWanted()` then requests the whole chapter.
The finder does the same if the start does not have the id, or if the place where the reader left the book is after the start.
The viewer itself calls `NeedsWhole()` if it cannot find the end of a [footnote](footnotes.md#the-end-of-a-note) in the start.

While only a start is open, the finder lays out ahead only pages that end before the start does.
It does not count the pages of a start, and `CountKey()` returns no [pagination key](pagination-key.md) for it.
After an import, `Book()` closes the start, so that the next search opens the whole chapter.

## Laying out the next page ahead

`AheadStep()` lays out the next page with the same pager, from the place where the page shown ends.
The pager keeps a page's lines in its own array, and the finder copies the lines of the page found to a second array (`Lines()`).
The viewer can therefore draw the page found while the pager lays out the next one.

`CopyAhead()` copies the next page's lines into `Lines()` once the viewer does not need the lines of the page shown.
The viewer can then draw the next page ahead ([Preparing pages](page-preparation.md)), and the pager is free for other work.

When the reader presses the button for the next page, the viewer calls `TakeAhead()`, which returns the page or continues its layout.
A search for any other page discards the pages laid out ahead, and so does `Forget()`, which the viewer calls when it changes how pages are laid out.
Before each new search, the finder also abandons the pager's unfinished work, because the pager rejects new work while it has any.

The finder [checks for input and elapsed time](architecture.md#time-budgets) as it prepares neighboring pages and counts pages across documents in a section.
The viewer decides when the finder works ahead, and for how long in each turn of its loop ([How it works a turn at a time](book-viewer.md#how-it-works-a-turn-at-a-time)).

## Finding the first page of the next chapter ahead

If the page shown is the last of its chapter, `AheadStep()` only records this.
`NextChapterStep()` then does the search that the press would begin: it finds the next chapter, opens it, and lays out its first page.
`TakeAhead()` returns that page, or continues the unfinished search.

The finder stops working ahead if the next page is a note, if there is no next chapter, or if a read fails.
The press then begins a new search.
If the next chapter is not imported, the finder waits until the viewer has imported chapters and calls `Book()`.

The finder has only one segment reader, so it closes the chapter shown when it opens the next one.
From then on, it cannot lay out the previous page or count the chapter's pages.
The viewer therefore counts the pages first, and a press for the previous page opens the chapter again.
A second segment reader would avoid this, but needs another 4 KB of memory.

## Laying out the previous page ahead

Once the finder has copied the next page, or will not lay it out in this chapter, `BeforeStep()` lays out the previous page.
The viewer passes the goal that it would use for a press of Up.
`TakeAhead()` returns this page too.
If the reader presses Down instead, the finder returns the next page from its copy.

## Laying out a page to count

`CountStep()` lays out the page of the open chapter that begins at a given place, and `CountedPage()` returns it.
[Page preparation](page-preparation.md) collects these pages in a `PageCount`.
Each counted page begins where the previous one ended, so the pager [continues from it](chapter-pager.md#continuing-from-the-previous-page) and lays out each block once.
If the viewer draws a page between two of them, the pager lays out the current block again.
This work also needs a free pager (`CanCount()`), and discards the previous page if it is laid out ahead.
So the viewer counts before it lays out the previous page.

`OtherStep()` lays out a page of another document for the page count of a [section](section-pages.md) that spans several documents.
The other document needs a separate segment reader and pager, but uses the finder's setter and arrays.
During each call, the finder gives the [face setting](face-setting.md) the other document's hyphenation tables.

## Releasing faces

The pager needs the metrics of every face on a page, and a fonts image can hold at most `FontImage::kMostHeld` faces at a time.
The face setting holds each face that it uses, and never releases one.
So the finder releases all faces if more than `kKeptFaces` are held when it begins a page.
The setting then loads only the faces that the page needs.
Before the viewer draws another screen, such as the menu, it calls `MakeRoomForScreen()`, which releases the faces under the same condition.
It then also discards the pages laid out ahead, because the pager measured them with those faces.

When the finder lays out a page to count, it releases no faces, because the viewer may still need them to draw the next page.
A count therefore fails if the image cannot hold all the faces that the chapter uses.

## The faces of a page drawn ahead

The viewer draws the next page from the faces held.
It also needs them after the press, for the gray pass, which adds the gray levels to the page on the panel.
If the finder released a face before then, the page would lack that face's glyphs.
So the viewer calls `DrawnAhead()` when it begins to draw that page, and again when it uses or discards the drawing.
In between, the finder does not lay out a page ahead if it would first have to release faces.
It lays out that page only after the press.
A search and `MakeRoomForScreen()` can release the faces even then, because another page or screen replaces the drawing.

## Hyphenation

When the finder opens a chapter, it chooses a built-in hyphenation table for each language of the chapter ([Choosing a table by language](hyphenation.md#choosing-a-table-by-language)).
Text without a language uses the book's language, or the application's default language if the book names none.
If no table exists for a language, the setter does not break its words.

## Steps and memory

`SeekStep()` reads one record of the bundle or does one step of the segment reader, and `PageStep()` does one step of the pager.
The viewer repeats these steps for about 20 ms in each turn of its loop.
A step can take longer if it waits for the [font worker](fonts.md#built-in-font-partition) to measure text.

`Start()` allocates about 24 KB, in the [reader workspace](import-memory.md) or on the heap: the working memory of the line breaker, the paragraph setter, and the pager, and two arrays of `kMostLines` lines.
On a device without PSRAM, the viewer calls `Stop()` to free this memory for an import.
`Stop()` also closes the chapter and forgets the pages laid out ahead.
Before that, the viewer must copy what it still needs, such as `AheadPage()`.

`LendSetter()` lends the paragraph setter to the menu's Text page, which lays out a sample paragraph ([The text of a screen](screen-text.md)).

## Tests

```
./build/host/tests/reader_tests --gtest_filter='PageFinder.*:PagePreparation.*'
```

`tests/unit/reader/page_finder_test.cpp` writes bundles to a simulated card, and steps the finder as the viewer does.
It compares the pages laid out ahead with the pages that a search finds, stops searches at every step, and fails every read of a search.
`tests/support/finder_fixture.h` holds the finder and its books, which the tests of the [footnotes](footnotes.md#tests) also use.
The book viewer's tests press buttons while the finder works ahead ([The book viewer](book-viewer.md#tests)).
