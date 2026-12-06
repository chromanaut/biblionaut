# A letter and its marks

`epub/mark_composer.h` composes a book's text as a chapter is imported ([Importing a chapter](chapter-import.md)).
The marks written after a letter are put in Unicode's canonical order, and the letter and each mark Unicode composes it with become the one character they come to, by canonical composition (Unicode Standard Annex #15).
So `e` followed by a combining acute is `é`, and a page draws the letter's own glyph, its accent where the font puts it, and not an accent of its own laid over the letter.

- **Nothing is decomposed first**, as NFC would decompose it, so a character that is one already stays as it is.
  NFC makes the angle brackets U+2329 and U+232A the CJK brackets U+3008 and U+3009, which a book's fonts may have no glyph for, so that a page that showed them would show boxes; it makes Greek with oxia Greek with tonos, the angstrom sign an A with a ring, and a Devanagari letter with nukta two characters.
- **Text that is decomposed comes out as NFC has it.**
  What differs from NFC is text that mixes the two: a composed letter followed by a mark that would go before its own stays two characters (U+00EA U+0323, which NFC makes U+1EC7).
- **Hangul's syllables** written as their letters are composed by Unicode's rule for them.
- **Nothing is composed across a tag.**
  The importer lets go of what the composer holds before an element begins or ends, and at the document's end.
- **Text comes in pieces**, as the parser reports it, and goes out as views of them where nothing changes, and as text of the composer's own where something does.
  The last character of a piece is held back if it might begin a composition, for a mark that may begin the next piece; a piece that ends with a space, a line end, a full stop or a digit, as most do, goes whole.
- **A run of more than 30 marks** is cut after 30, as Unicode's stream-safe form of text cuts it (UAX #15, section 13): those after are put in order among themselves, and composed with nothing.
- **Bytes that are not UTF-8** go out as they came in, and compose with nothing.

## The tables

The tables are made from version 17.0.0 of the Unicode Character Database, which the build downloads (`third_party/unicode/CMakeLists.txt`, [Third-party components](../THIRD_PARTY.md)).
As the build goes, `third_party/unicode/composition.cmake` picks out each character's canonical combining class, and each pair of characters that composes, those Unicode excludes from composition left out.
`third_party/unicode/composition.cpp` packs them as it compiles, and refuses to compile data that does not fit the packing.

- 968 characters with a class, as 403 runs of characters with the same class, 1,612 bytes.
- 961 pairs that compose, Hangul's apart, grouped by their 72 second characters: 3,844 bytes, and 292 for the groups.
- One bit for each run of 32 characters up to U+FFFF: whether any of them has a class or composes with a letter before it (256 bytes), and whether any of them begins a composition (256 bytes, and 16 for ASCII, character by character).
  Most text is looked at no further than these.

With the code that reads them, the tables take 7.0 KB of a firmware's flash, and the composer's code 1.8 KB more, as linked for the device.

To move to another version of Unicode, change the version in `third_party/unicode/CMakeLists.txt` and the three hashes with it, and the entry in `THIRD_PARTY.md`.

## What it costs

The composer is 268 bytes on the device, a part of the chapter importer, and takes nothing from the heap.
As compiled for the device, it costs 6 instructions a byte of ASCII; about 20 a character of two bytes below U+0300, such as `é`, and 35 to 45 one of two or three bytes above it, read only as far as its run of 32; about 70 a piece of text, and 6 a tag.
A letter and its marks, where there are some, are composed in a few hundred.
For the books in `corpus/`, whose documents give the importer 34.7 MB of text in 1.48 million pieces, with 0.85 million tags, that comes to about 0.8% of what importing them takes an X4, worked out from those counts and the rates the import check measures there; for its Chinese novel, whose characters are nearly all of three bytes, about 1.5%.

## Its limits

- It composes; it places nothing.
  A mark that composes with nothing, as after a letter there is no composed form of, is drawn as a glyph of its own after the letter, wherever the font draws it.
- Scripts that are shaped, such as Devanagari, Arabic and Hebrew, have their marks put in order and are otherwise as they were.
- A character newer than the tables' version of Unicode has no class and composes with nothing.

## Checked

- `tests/unit/epub/mark_composer_test.cpp` holds it to what each rule above says, and to Unicode's own test of normalization, `NormalizationTest.txt`, which the build downloads for the tests: each of its 20,000 lines in its decomposed forms, NFD and NFKD, has to compose to its composed forms, NFC and NFKC, and those have to come out as they went in.
  Text given in pieces of one to five characters comes out as it does given whole, and text that changes nothing comes out as the text given, not a copy of it.
- `tests/unit/epub/chapter_import_test.cpp` imports letters with their marks written as they are and by number, out of Unicode's order and on both sides of a tag, and the same document in pieces of several sizes.
- `e2e.ImportTool` (`tests/e2e/import_tool.py`) works each chapter out a second time in Python, each run of text between two tags composed as UAX #15's sample code does it, with Python's own Unicode data ([Importing a chapter](chapter-import.md)).
- The fuzz target `mark_composer` holds what comes out of text given in pieces, cut anywhere and let go of anywhere, to that text composed all at once ([Fuzzing](fuzzing.md)).
