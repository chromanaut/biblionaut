# Composing combining marks

`epub/mark_composer.h` composes a book's text while the importer imports a chapter ([Importing a chapter](chapter-import.md)).
It puts the combining marks that follow a base character in Unicode's canonical ordering.
It then replaces the base character and each mark that Unicode composes with it by the single precomposed character they form, by canonical composition (Unicode Standard Annex #15).
So `e` followed by a combining acute accent becomes `é`, and a page draws the font's own glyph for `é`, with the accent where the font places it, rather than a separate accent glyph laid over the letter.

- **Unlike normalization form C (NFC), the composer decomposes nothing first**, so a precomposed character stays as it is.
  NFC turns the angle brackets U+2329 and U+232A into the CJK brackets U+3008 and U+3009, which a book's fonts may have no glyph for, so a page that showed them would show boxes.
  NFC also turns Greek with oxia into Greek with tonos, the angstrom sign into A with ring above, and each of the eight Devanagari letters with nukta from U+0958 to U+095F into two characters.
- **The composer turns fully decomposed text into NFC.**
  The output differs from NFC in text that mixes the two forms: a precomposed character followed by a mark that canonical ordering would put before the character's own mark stays two characters (U+00EA U+0323, which NFC turns into U+1EC7).
- **The composer composes Hangul syllables** written as their component jamo by Unicode's algorithm for Hangul composition.
- **The composer composes nothing across a tag.**
  The importer flushes the composer before an element begins or ends, and at the end of the document.
- **Text arrives in pieces**, as the parser reports it.
  The composer outputs views of those pieces where nothing changes, and text in its own buffer where something does.
  It holds back the last character of a piece if that character might start a composition, together with any marks after it, until the next piece or a flush, in case the next piece begins with a character that composes with them, such as a mark or a Hangul vowel.
  The composer outputs a piece whole if it ends with a space, a line end, a full stop, or a digit, as most pieces do.
- **The composer cuts a run of more than 30 marks** after the 30th, as Unicode's Stream-Safe Text Format does (UAX #15, section 13).
  The composer puts the marks after the cut in canonical order among themselves, and composes them with nothing.
- **Bytes that are not UTF-8** pass through unchanged, and compose with nothing.

## The tables

The build generates the tables from version 17.0.0 of the Unicode Character Database, which it downloads (`third_party/unicode/CMakeLists.txt`, [Third-party components](../THIRD_PARTY.md)).
During the build, `third_party/unicode/composition.cmake` extracts each character's canonical combining class, and each pair of characters that composes, leaving out the pairs that Unicode excludes from composition.
`third_party/unicode/composition.cpp` packs them at compile time, and fails to compile if the data does not fit the packing.

- 968 characters with a combining class, stored as 403 runs of characters with the same class: 1,612 bytes.
- 961 pairs that compose, not counting Hangul, grouped by their 72 second characters: 3,844 bytes, plus 292 for the groups.
- One bit for each run of 32 characters up to U+FFFF, which records whether any of them has a combining class or composes with a preceding character (256 bytes).
  A second bit for each run of 32 records whether any of them begins a composition (256 bytes, plus 16 bytes for ASCII, a bit for each character).
  For most text, the composer looks no further than these bits.

With the code that reads them, the tables occupy 7.0 KB of a firmware's flash, and the composer's code occupies 1.8 KB more, as linked for the device.

To move to another version of Unicode, change the version in `third_party/unicode/CMakeLists.txt` together with its three hashes, and update the entry in `THIRD_PARTY.md`.

## What it costs

The composer occupies 268 bytes on the device, as part of the chapter importer, and allocates nothing from the heap.
As compiled for the device, it costs:

- 6 instructions for each byte of ASCII;
- about 20 for each two-byte character below U+0300, such as `é`;
- 35 to 45 for each character of two or three bytes above U+0300, which it reads only as far as the bits for its run of 32;
- about 70 for each piece of text, and 6 for each tag.

Composing a base character with its marks, where it has some, takes a few hundred instructions.
The documents of the books in `corpus/` hold 34.7 MB of text, which the parser passes to the importer in 1.48 million pieces, with 0.85 million tags.
For those books the composer's cost is about 0.8% of the time an X4 spends importing them, calculated from those counts and the rates that the import check measures on the X4.
For the Chinese novel in `corpus/`, whose characters are nearly all three bytes long, it is about 1.5%.

## Its limits

- It composes; it does not position anything.
  A page draws a mark that composes with nothing, such as a mark after a base character that has no precomposed form with it, as a separate glyph, which the line placer puts on the base character's picture ([The line placer](line-placer.md)).
- In scripts that need shaping, such as Devanagari, Arabic, and Hebrew, the composer puts the marks in canonical order and composes only the pairs that Unicode composes, such as Arabic alef with madda above (U+0622) and Devanagari nnna (U+0929).
  It does no shaping.
- A character newer than the tables' version of Unicode has no combining class and composes with nothing.

## Tests

- `tests/unit/epub/mark_composer_test.cpp` checks each rule above, and runs Unicode's own normalization test, `NormalizationTest.txt`, which the build downloads for the tests.
  For each of its 20,000 lines, the decomposed forms (NFD and NFKD) must compose to the composed forms (NFC and NFKC), and the composer must leave the composed forms unchanged.
  The composer must produce the same output for text passed in pieces of one to five characters as for the same text passed whole.
  For text that needs no change, it must output the text passed, not a copy of it.
- `tests/unit/epub/chapter_import_test.cpp` imports base characters with their marks, written as characters and as numeric character references, out of canonical order and on both sides of a tag, and imports the same document in pieces of several sizes.
- `e2e.ImportTool` (`tests/e2e/import_tool.py`) computes each chapter a second time in Python, composing each run of text between two tags as the sample code of UAX #15 does, with Python's own Unicode data ([Importing a chapter](chapter-import.md)).
- The fuzz target `mark_composer` passes the composer text in pieces, cut and flushed anywhere, and checks that the output matches the same text composed all at once, with composition also ending at each flush there ([Fuzzing](fuzzing.md)).
