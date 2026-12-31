# The pagination key

`PageFinder::CountKey(chapter)` identifies the page breaks of the open chapter.
A saved count and its page starts belong to that chapter only when **both** parts of the key match.
The finder reads the open bundle's metadata and the setting that the pager uses.
It reads no files, maps no glyphs, and allocates no memory.

## Layout

The layout part applies to every chapter in the book under the same reading choices.
It includes the [font layout checksum](fonts.md#reading-the-image) and all the choices that the [face setting](face-setting.md) applies.
These include the book's body class, page dimensions and margin, alignment, spacing limits, and costs of hyphens.
Two requested sizes that select the same step give the same key.
Switching back to the original choices restores the original key.

`kPaginationRules` in `books/pagination_key.h` identifies the rules that turn those inputs into pages.
Raise it when a change to measurement, line breaking, hyphenation, or page selection can move a page boundary for identical inputs.
This includes changes to limits that can change the pager's result.
An unrelated firmware update or a change to the program's version string leaves the key alone.

## Chapter

The chapter part includes the following inputs.

- The [bundle](bundle.md) identifies the EPUB by its size, ZIP directory checksum, and package checksum.
  The bundle records both import versions because a change that preserves the text can still change its style or picture sizes.
- The chapter number, import state, segment length, directory checksum, block count, and character count identify the imported chapter within that book.
  Moving a segment, touching the EPUB, or rebuilding the same bundle under a different program name preserves the key.
- Each language number with a [hyphenation table](hyphenation.md#choosing-a-table-by-language) contributes its number and the identifier of the selected table.
  This includes language zero, which uses the application's default when the book names no language.
  Equivalent tags that select the same table have the same effect.

The finder returns no key for a chapter it does not have open, a failed choice of faces, a font image without a layout checksum, or a selected table with no known identifier.
A mixed trial with installed reading faces omits the key because the image checksum alone excludes the run source's scalable metrics and fallback choices.
For a file-only reading family the key combines the image checksum with the partition version, ordered file checksums, measurement and layout rules and limits that can change the selected face.
Changing the body size or family also changes the key.
A transient failure to map a file, run the worker or hold measurements invalidates the count even when a fallback allowed the page to be drawn.
A missing character in a known file is a repeatable fallback.
Bump the layout rules in `RunFaces::LayoutChecksum` when changing which file supplies a run without changing the partition version.
An absent checksum differs from a checksum of zero.
The key pairs the role with the selected family number, leaving the old value unchanged for family zero.
The image checksum covers the built-in family table, including the names and the face assignments.
A catalog with a separate override table supplies no checksum because the image checksum omits that table.

Each part is a CRC-32 over a fixed sequence of little-endian 32-bit numbers.
These checksums can collide.
They identify the inputs the reader expects and cannot establish that saved page positions are valid or that the [segment](segment.md) is intact.

## Tests

`tests/unit/reader/pagination_key_test.cpp` checks the encoding, varies the inputs individually, and checks table selection.
`tests/unit/reader/page_finder_test.cpp` checks the key against an open chapter, including changes of size and page height, and checks that asking for a key makes no storage reads.
