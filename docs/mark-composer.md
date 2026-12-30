# Composing combining marks

Some books write an accented letter as two or more characters: the letter, and then a combining mark for each accent.
A font usually also has one glyph for the whole letter, the precomposed character, with the accent where the font's designer placed it.
A page should use that glyph, and not draw a separate accent over the letter.

`MarkComposer` (`epub/mark_composer.h`) therefore converts the text of a chapter to precomposed characters while the importer [imports the chapter](chapter-import.md).
It sorts the combining marks after a base character into Unicode's canonical order.
It then replaces the base character, and each mark that Unicode composes with it, with one character (canonical composition, Unicode Standard Annex #15).
For example, it replaces `e` and U+0301 (combining acute accent) with `é`.

## Rules

- **The composer does not decompose.**
  Normalization form C (NFC) first decomposes every character, and so replaces some precomposed characters with others.
  For example, it replaces the angle brackets U+2329 and U+232A with the CJK brackets U+3008 and U+3009, for which a book's fonts may have no glyph.
  The composer keeps the characters that the book uses.
- **For fully decomposed text, the output is NFC.**
  The output differs from NFC if a mark follows a precomposed character, and canonical order puts that mark before the character's own mark.
  NFC turns U+00EA U+0323 into U+1EC7, and the composer leaves the two characters as they are.
- **The composer composes Hangul syllables** from their jamo, by Unicode's algorithm.
- **The composer does not compose across a tag.**
  The importer flushes the composer where an element begins or ends, and at the end of the document.
- **The composer sorts and composes at most 30 marks after a base character** (`kMostMarks`), the limit of Unicode's Stream-Safe Text Format (UAX #15, section 13).
  It treats the marks after the thirtieth as a separate run with no base character.
- **Bytes that are not UTF-8** pass through unchanged, and compose with nothing.

The parser passes the text in pieces, and the composer returns views of those pieces wherever the text does not change.
At the end of a piece, the composer holds back a character that could compose with the start of the next piece, and any marks after that character.
It returns them with the next piece, or when the importer flushes it.

## The tables

The build downloads the Unicode Character Database, and generates the tables from it ([Third-party components](../THIRD_PARTY.md)).
`third_party/unicode/composition.cmake` extracts each character's canonical combining class, each pair of characters that composes, without the pairs that Unicode excludes from composition, and each combining mark.
`third_party/unicode/composition.cpp` packs them at compile time, and fails to compile if the data does not fit the packing.

The composer does not use the list of combining marks.
The importer uses the list to keep a letter and its marks together in a [drop cap](chapter-import.md#drop-caps) and in a [long paragraph](chapter-import.md#paragraphs-longer-than-a-block).
The list also has marks whose combining class is 0, such as some vowel signs of Thai.

Most text contains nothing to compose, so the tables also have two bits for each run of 32 characters up to U+FFFF.
The first bit records whether any character of the run has a combining class or composes with a character before it.
The second records whether any character of the run begins a composition.
For most characters, the composer reads no more than these bits.
Composing takes about 1% of the time that an X4 spends importing a book, calculated from counts of the text in `corpus/` and rates measured on the X4.

To move to another version of Unicode, change the version in `third_party/unicode/CMakeLists.txt` together with every file's hash, and update the entry in `THIRD_PARTY.md`.

## Limits

- The composer does not position marks.
  If Unicode has no precomposed character for a letter and its mark, the mark stays a separate character, and the [line placer](line-placer.md) places its glyph on the letter.
- The composer does no shaping.
  In scripts such as Arabic, Hebrew, and Devanagari, it only sorts the marks and composes the pairs that Unicode composes.
- A character that is newer than the tables has no combining class, and composes with nothing.

## Tests

```
./build/host/tests/epub_tests --gtest_filter='MarkComposer.*'
```

`tests/unit/epub/mark_composer_test.cpp` also runs Unicode's own normalization test, `NormalizationTest.txt`, which the build downloads.
`e2e.ImportTool` composes each chapter a second time in Python, and compares the results.
The fuzz target `mark_composer` passes text in pieces, and compares the output with a second implementation that composes the whole text at once ([Fuzzing](fuzzing.md)).
