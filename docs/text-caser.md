# Casing text

`epub/text_caser.h` puts a book's text in the case that CSS `text-transform` asks for, while the importer imports a chapter ([Importing a chapter](chapter-import.md)).
The style stack computes each element's `text-transform` ([Computed element styles](element-styles.md)).
The importer writes the element's text in that case, so the chapter's segment holds the text as a page shows it, and the pager and the page drawer need not know about cases.

- **`uppercase` and `lowercase`** map each character by Unicode's full case mappings that hold in every language.
  So `ß` becomes `SS` in uppercase, and `ŉ` becomes `ʼN`.
- **`capitalize`** maps the first letter of each word to titlecase, and leaves the rest of the word as it is written.
  So `ǆ` at the start of a word becomes `ǅ`, not `Ǆ`.
  As CSS specifies, it changes only a letter that is lowercase: the caser maps a letter to titlecase only where the letter's uppercase differs from it, so a capital, a digit, and a letter of a script without case stay as they are.
- **A word**, for `capitalize`, is a run of characters between separators: white space, punctuation, and symbols.
  An apostrophe, a period, or a middle dot between two letters keeps the word going, so `don't` and `l·lí` are each one word.
  A hyphen ends a word, so `jean-paul` is two words.
  Digits are part of a word, so `3rd` has no first letter to capitalize.
  Combining marks, a soft hyphen, and the invisible joiners and direction marks between characters change nothing.
  The caser tells a separator by the blocks of Unicode where punctuation and symbols are, not by a table of every character, so a character in a block of letters is part of a word.
- **A word goes on across elements**, so `<i>wor</i>ld` is one word.
  The importer passes the caser all of a block's shown text, cased or not, and the quotation marks it generates ([Importing a chapter](chapter-import.md), Quotation marks).
  A word ends where a block element begins or ends, and where a line ends (`br`).
  Text that is shown nowhere (inside `display: none`, in a drawing, or hidden in another way) is not cased and is part of no word.
- **The importer composes the cased text** ([Composing combining marks](mark-composer.md)).
  So a letter whose uppercase is a letter followed by a mark becomes the precomposed letter where Unicode has one, as it would have if the book had written it that way.
- **Bytes that are not UTF-8** pass through unchanged and change nothing about words.

## The tables

The build generates the tables from version 17.0.0 of the Unicode Character Database, which it downloads (`third_party/unicode/CMakeLists.txt`, [Third-party components](../THIRD_PARTY.md)): the simple mappings of `UnicodeData.txt`, and the mappings of `SpecialCasing.txt` that hold in every language.
During the build, `third_party/unicode/case.cmake` extracts them.
`third_party/unicode/case.cpp` packs them at compile time, and fails to compile if the data does not fit the packing.
`unicode::MapCase()` (`unicode/case.h`) reads them.

- 1,505 characters with an uppercase mapping, stored as 204 runs of characters that map the same distance away, each run of consecutive characters or of every other character: 1,224 bytes.
- 1,488 characters with a lowercase mapping, as 186 runs: 1,116 bytes.
- The 58 characters whose titlecase mapping is not their uppercase mapping, as 14 runs: 84 bytes.
  Every other character's titlecase is its uppercase.
- The 151 mappings to two or three characters, such as `ß` to `SS`, which `MapCase()` searches first: 1,208 bytes.
- Every mapping stays within its plane of 65,536 characters, so a run stores the distance in 16 bits.

The tables occupy 3.6 KB of a firmware's flash, and the code that reads them 0.7 KB, as compiled for the device.
The caser's code occupies 1.9 KB more.

To move to another version of Unicode, change the version in `third_party/unicode/CMakeLists.txt` together with every file's hash, and update the entry in `THIRD_PARTY.md`.

## What it costs

The caser occupies one byte, as part of the chapter importer, and allocates nothing from the heap.
The importer cases text through a buffer of 128 bytes on its stack, which the composer reads before the importer writes the next part of the text over it.

- `Case()` decodes each character once.
  It maps an ASCII character with a few comparisons, and any other character with a binary search of the case's mappings to two or three characters and, where it finds none, one of the case's runs (two for titlecase).
  It tells whether the character separates words with a few comparisons.
- `Pass()`, which the importer calls for text without a transform, reads its text backward from the end, to learn whether the text ends inside a word.
  It stops at the last character that is part of a word or separates words: for nearly all text one or two characters, and at most every byte of the text, where the text is nothing but combining marks or bytes that are not UTF-8.

## Its limits

- **The caser leaves out the mappings that depend on the language or on the letters around a character.**
  A capital sigma at the end of a word becomes `σ` in lowercase, not `ς`.
  A Turkish or Azerbaijani `i` becomes `I` in uppercase, not `İ`, and Lithuanian's rules for the dot above an `i` do not apply.
  A browser applies these mappings where the element's language calls for them.
- **A first letter is cased as the text of its element.**
  A `::first-letter` rule's own `text-transform` changes nothing: the stack computes it, and the importer does not apply it.
- **`full-width` and `full-size-kana`** are not read ([Style sheets](css.md)).
- **Small capitals are drawn from the font.**
  A book that lowercases a name to set it in small capitals shows small capitals where the face has them, and capitals where it has none ([The face setting](face-setting.md)).

## Tests

- `tests/unit/epub/text_caser_test.cpp` checks `MapCase()` against Unicode's own files, `UnicodeData.txt` and `SpecialCasing.txt`, which the build downloads, for every character in the first two planes and every 97th character above them.
  It checks each rule above with text written for it, and that the caser writes only whole characters, as many as its room holds.
  On randomly generated text, it checks that the caser follows words through text it passes as it does through text it cases.
- `tests/unit/epub/chapter_import_test.cpp` imports text in each case, across elements, with quotation marks, line ends, and hidden text, and imports the same document in pieces of several sizes.
- `e2e.ImportTool` (`tests/e2e/import_tool.py`) works out each chapter a second time in Python, casing each character with Python's own case mappings and telling words by Unicode's categories of characters, and composing the result ([Importing a chapter](chapter-import.md)).
- The fuzz target `text_caser` passes the caser text in pieces, cased in each way or passed, and checks that the result and the words match the same text cased all at once ([Fuzzing](fuzzing.md)).
