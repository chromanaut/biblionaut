# The pagination key

The [book viewer](book-viewer.md) saves a chapter's page count and the places where its pages begin in the [page index](page-index.md).
The count and the places are valid only while the chapter's text, the fonts, and the reading choices stay the same.
A `PaginationKey` (`books/pagination_key.h`) identifies these inputs with two checksums, and the viewer uses a saved count only if both match.

`PageFinder::CountKey(chapter)` returns the key of the open chapter.
It reads no files, maps no glyphs, and allocates no memory.

## The layout checksum

`layout` is the same for every chapter of a book under the same reading choices.
It covers:

- **The fonts**, through the layout checksum that `FaceSetting::LayoutChecksum()` returns.
  For a [fonts image](fonts.md#reading-the-image), this is the checksum that the image records.
  For reading fonts from [the partition's font files](fonts.md#built-in-font-partition), it also covers the files' checksums, the installed script fonts, and the rules and memory limits that decide which file supplies a run.
- **The choices that the [face setting](face-setting.md) applies**: the family, the size, the book's body class, the size and the margin of the page, the alignment, the limits on a block's spacing, and the costs of hyphens.
  If the setting chooses the same installed size for two requested sizes, both give the same key.
- **`kPaginationRules`**, which identifies the rules that turn these inputs into pages.
  Raise it when a change to measuring, line breaking, hyphenation, or page breaking can move a page's start for the same inputs.
  This includes a change to a limit that can change the result.
  The firmware's version is not part of the key.

If you change which font file supplies a run, or how a file's text is sized, without changing the partition's version, raise `kLayoutRules` in `RunFaces::LayoutChecksum()`.

## The chapter checksum

`chapter` covers:

- **The book**: the size of the EPUB, and the checksums of its ZIP directory and its package document, as the [bundle](bundle.md) records them.
- **Both versions of the import** (`kImportTextRules` and `kImportVersion`), because a change that keeps the text can still change a style or a picture's size.
- **The chapter**: its number, its import state, and the length, directory checksum, block count, and character count of its [segment](segment.md).
- **The hyphenation tables**: each language number that has a [table](hyphenation.md#choosing-a-table-by-language), and the table's identifier.
  Number 0 is the book's own language, or the application's default language if the book names none.

The key does not change if a segment moves within the bundle, if the EPUB's modification time changes, or if another firmware version makes the same bundle again.

## When there is no key

Without a key, the viewer counts the pages in memory, and neither loads nor saves a count.
`CountKey()` returns no key in these cases:

- The chapter is not open, or only [its start](page-finder.md#the-start-of-a-chapter) is imported.
- **Fonts of the book or of the card are open** ([Embedded fonts](fonts.md#embedded-fonts-in-the-book-viewer)).
  The checksum does not cover these fonts, so a saved count could not show with which of them it was made.
- The fonts image records no layout checksum, or the caller gave the face setting a separate table of font families, which the image's checksum does not cover.
- The image has installed sizes of the chosen family while the font files are also in use.
  Neither checksum covers this mix.
- A font file could not be mapped or measured.
  The viewer still draws the page with other faces, but its lines may break at other places.
  A character that a font file lacks is different: the firmware always replaces it in the same way, so the key stays valid.
- The face setting could not choose a size.
- A hyphenation table is not one of the built-in tables, and so has no identifier.

## Limits

Each part is a CRC-32 over a fixed sequence of little-endian 32-bit numbers, so two different inputs can have the same checksum.
A checksum of 0 is as valid as any other.
A matching key does not prove that the saved places are valid or that the segment is intact.
The page index and the pager check those themselves.

## Tests

`tests/unit/reader/pagination_key_test.cpp` tests the encoding and each input, and `tests/unit/reader/page_finder_test.cpp` tests `CountKey()` with an open chapter.

```
./build/host/tests/reader_tests --gtest_filter='PaginationKey.*:PageFinder.*Count*'
```
