# Casing text

With the CSS property `text-transform`, a book can show an element's text in uppercase, in lowercase, or with each word capitalized.
`TextCaser` (`epub/text_caser.h`) applies that property while the importer [imports a chapter](chapter-import.md).
The chapter's [segment](segment.md) then holds the text as a page shows it, so the pager and the page drawer need no code for `text-transform`.

The [style stack](element-styles.md) computes each element's `text-transform`.
The caser maps the element's text, and the [mark composer](mark-composer.md) then composes the result.
If an uppercase mapping is a letter and a combining mark, the composer therefore replaces them with the precomposed letter, if Unicode has one.

## Rules

- **`uppercase` and `lowercase`** use Unicode's full case mappings, so a character can become two or three.
  For example, `ß` becomes `SS` in uppercase, and `ŉ` becomes `ʼN`.
- **`capitalize`** maps the first letter of each word to titlecase, and does not change the rest of the word.
  For example, `ǆ` at the start of a word becomes `ǅ`, not `Ǆ`.
  As CSS specifies, the caser changes only a lowercase letter: it uses the titlecase mapping only if the uppercase mapping changes the letter.
- **A word** is a run of characters between separators: white space, punctuation, and symbols.
  - An apostrophe, a period, or a middle dot between two characters of a word is part of the word, so `don't` and `l·lí` are each one word.
  - A hyphen ends a word, so `jean-paul` is two words.
  - A digit is part of a word, so `3rd` has no first letter to capitalize.
  - Combining marks, soft hyphens, and invisible joiners and direction marks do not affect words.
- **A word can continue across elements**, so `<i>wor</i>ld` is one word.
  The importer therefore passes the caser all the text that a block shows, with or without a transform, and also the quotation marks that it generates.
  It calls `Reset()` to end the word where a block element begins or ends, and at a line break (`br`).
  The caser does not receive hidden text, such as text inside `display: none`.
- **Bytes that are not UTF-8** pass through unchanged, and do not affect words.

The caser has no table that classifies every character.
It recognizes separators by the Unicode blocks of punctuation and symbols, and treats nearly every other character as part of a word.

## The tables

The build downloads the Unicode Character Database, and generates the tables from it ([Third-party components](../THIRD_PARTY.md)).
`third_party/unicode/case.cmake` extracts the simple mappings of `UnicodeData.txt`, and the mappings of `SpecialCasing.txt` that apply in every language and context.
`third_party/unicode/case.cpp` packs them at compile time, and fails to compile if the data does not fit the packing.
`unicode::MapCase()` (`unicode/case.h`) reads them.

To move to another version of Unicode, change the version in `third_party/unicode/CMakeLists.txt` together with every file's hash, and update the entry in `THIRD_PARTY.md`.

## Limits

- **The caser does not apply the mappings that depend on the language or on the neighboring letters.**
  A capital sigma at the end of a word becomes `σ` in lowercase, not `ς`.
  A Turkish or Azerbaijani `i` becomes `I` in uppercase, not `İ`, and the Lithuanian rules for the dot above an `i` do not apply.
- **The importer ignores a `text-transform` in a `::first-letter` rule.**
  The first letter gets the case of its element's text.
- **The values `full-width` and `full-size-kana`** have no effect ([Style sheets](css.md)).
- **The caser does not produce small capitals**, which depend on the font.
  If a book uses `lowercase` so that a name appears in small capitals, and the reading face has no small capitals, the page shows the name in capitals ([The face setting](face-setting.md)).

## Tests

```
./build/host/tests/epub_tests --gtest_filter='TextCaser.*:UnicodeCase.*'
```

`tests/unit/epub/text_caser_test.cpp` also checks `MapCase()` against Unicode's own files, which the build downloads.
`e2e.ImportTool` applies `text-transform` to each chapter a second time in Python, and compares the results.
The fuzz target `text_caser` cases a text in several calls, and compares the output with the output of a single call ([Fuzzing](fuzzing.md)).
