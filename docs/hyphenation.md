# Hyphenation

`layout/hyphenator.h` finds a word's hyphenation points, the places where the word may be broken across two lines.
It uses Liang's algorithm, the one TeX uses (Franklin Mark Liang, 1983).
A language is a set of hyphenation patterns: short runs of letters with a number at each position between them, such as `hy3ph` or `1tio`.
The hyphenator lays every pattern that occurs in a word over the word, and each position receives the largest number that any pattern puts there.
The word may be broken where that number is odd.
So one pattern can allow a break, and a longer one can forbid it again.

- **One table for each language.**
  `bn-hyphen` builds the table from the language's patterns, and the hyphenator reads it in place: in the firmware itself, or wherever else it is stored.
  The hyphenator copies nothing out of the table and allocates nothing.
  The table holds the patterns as a trie, which the hyphenator reads one letter at a time.
  `bn-hyphen` stores identical branches of the trie only once.
- **Each table names its language** with a BCP 47 tag (`en-US`, `de-1996`) of up to 32 bytes.
  `bn-hyphen pack --language` writes the tag into the table, and `Hyphenator::Language()` returns it where it lies in the table.
  No code pairs a table with a language by name: `ChapterHyphenators` decides which table hyphenates which text by comparing tags ([Choosing a table by language](#choosing-a-table-by-language), below).
  Version 2 of the table format holds the tag.
  The hyphenator rejects a table of version 1, and reports it as a table of another version (`kOtherVersion`).
- **Built-in tables**: `hyphenation/built_in.h` lists them (`BuiltIn()`), each with its copyright notice.
  It lists one: TeX's patterns for American English.
  The repository holds no patterns.
  The build downloads them (4,938 patterns, and 14 words written out with their hyphenation points), builds from them a table of 38,054 bytes tagged `en-US`, and compiles the table in as constant data.
  On the device the table stays in flash, and the hyphenator reads it there.
  `Hyphenator::Table()` returns the open table's bytes in place, or an empty span when no table is open.
  The build stores the first 32 bits of each packed table's SHA-256 alongside the table so the [pagination key](pagination-key.md) can identify it without scanning its bytes.
  Only a program that uses the tables contains them: the layout and pages checks and the text and book viewers do (`checks/layout_check.h`, `checks/pages_check.h`, `reader/text_viewer.h`, `reader/book_viewer.h`), and a normal firmware, which shows a test pattern, does not.
  A table built from TeX's patterns for German (36,709 of them) is 234,154 bytes.
- **Words.**
  The caller passes a word as UTF-8, and the hyphenator returns each hyphenation point as the number of bytes of the word that come before it.
  Capital letters count as their lowercase forms.
  A character that is not a letter of the language divides the word, and the hyphenator treats each side as a word of its own; bytes that are not valid UTF-8 divide it in the same way.
  The hyphenator returns no hyphenation points for a word of more than 63 characters.
  The paragraph setter does not pass web addresses or email addresses to the hyphenator: it breaks them where the Chicago Manual of Style says to, and never with a hyphen ([The paragraph setter](paragraph-setter.md)).
- **Exceptions** are the words that a language lists with their hyphenation points written out.
  `bn-hyphen` writes them into the table as separate patterns, which no other pattern can change.
- **The hyphenator does not trust a table.**
  Whatever bytes the table holds, the hyphenator reads nothing outside it.
  It hyphenates each word within the work that the table's own header allows: starting positions at each letter and at each end of each stretch of letters, no further from each than the longest pattern, and no more edges at each step than the widest state has (`Hyphenator::MostWorkFor`).
  With the American English table, that bound is 81,915 edges and numbers for a word of 63 letters.
  Real words need far less work than that bound.
- **What the hyphenator caches when it opens a table** occupies 384 bytes of the `Hyphenator` object: the letter that each character below 128 maps to, and the edge that leaves the first state on each letter.
  Every starting position in a word begins at the first state, which has an edge for nearly every letter (27 in English).
  Without the cache, finding the right edge there accounts for a large share of all the lookups.
  The hyphenator also returns before it reads a word whose byte count is smaller than the number of letters a break needs around it: 47% of the words in the Project Gutenberg books in `corpus/` are that short.
  None of this changes what a table means: for each letter, the cache holds the edge that a search through the first state's edges in order would find.
  On the X4, hyphenation adds 18 µs to laying out text for each word that the setter passes to the hyphenator: text with 3.3 million such words takes 159 s to lay out with hyphenation and 100 s without (measured on the device).
  With a hyphenator that searches the first state's edges and looks every character up in the letter list, laying out the same text takes 187 s, 26 µs a word.
- **Flash**: 1.9 KB as compiled for the device, without a table.

`bn-hyphen` builds a table and hyphenates words with one:

```
./build/host/tools/hyphen/bn-hyphen pack patterns.txt --language en --out table.bnhy
./build/host/tools/hyphen/bn-hyphen words table.bnhy words.txt
./build/host/tools/hyphen/bn-hyphen info table.bnhy
```

`pack` reads patterns as they are written for TeX, separated by spaces or line breaks, and accepts the tag of their language (`--language`).
It also accepts three optional inputs: the language's exceptions (`--exceptions`), a list of other forms of its letters such as their capitals (`--letters`), and the minimum number of letters to leave before and after a break (`--left`, `--right`; 2 and 3 by default).
For the nine TeX patterns that match the word "hyphenation", it prints:

```
patterns 9, exceptions 0
letters 9, as 18 characters
states 13, edges 18 (18 if identical branches were stored separately), widest 5
longest pattern 5, values 21 bytes
table 201 bytes
```

`words` prints each word of a file, or of standard input, with a `-` at every hyphenation point: `hy-phen-ation`.
`info` prints what a table holds, starting with its version and its language.
For that table it prints:

```
table 201 bytes, version 2
language en
letters before a break 2, after one 3
characters that are letters 18
edges 18, widest state 5, longest pattern 5
values 21 bytes
most work for a word of 63 letters 6985
```

The build makes the American English table the same way, with `--language en-US`.
It reads the plain-text files that TeX's hyphenation package (hyph-utf8) keeps beside each language's TeX file: `hyph-en-us.pat.txt` for the patterns, and `hyph-en-us.hyp.txt` for `--exceptions`.
`pack` cannot use the TeX file itself, because the file's patterns are inside `\patterns{...}`, which `pack` does not read.
`third_party/hyph-en-us/CMakeLists.txt` names the commit the files come from and the hash of each.
The build leaves the table at `build/host/parts/third_party/hyph-en-us/american_english.bnhy`, to pass to `bn-lines` or `bn-hyphen words`.
A unit test checks that the compiled-in table matches that file byte for byte, and that it hyphenates words as TeX does.

The hyphenator's tests build their own tables in the simplest form, with no branches shared.
They compare the hyphenation points the hyphenator finds with those from laying every pattern over every position: 300 generated sets of patterns, 60 words each.
Given a table with any one byte changed, or byte strings that are not tables at all, the hyphenator must stay within the work that they state and must not read outside them.
The hyphenator must return the language a table was built with, a tag of any bytes up to the maximum length, where it lies in the table.
It must reject a table whose tag is longer, and a table of version 1.
The tests also build some three thousand tables whose first state is not what `bn-hyphen` writes (two edges on one letter, no edge marked last, more edges than the table records for a state, bytes changed anywhere among its edges), and check the hyphenator against a second reader that searches them one edge at a time (`tests/support/hyphen_patterns.h`).
They also check that when a hyphenator opens a table while it already has another open, the hyphenator keeps nothing from the first table.
The tests check the tables that `bn-hyphen` builds the same way, and against the simple tables too.
An end-to-end test (`tests/e2e/hyphen_tool.py`) compares `bn-hyphen` with a second hyphenator that shares none of its code, on 150 generated languages with letters of one to four bytes.
Each language has a different tag, which `info` must print back.
The fuzz target covers tables and words that nobody wrote (see [Fuzzing](fuzzing.md)).

## Choosing a table by language

A table is for one language, and it would break the words of another language in places where that language does not break them.
So the paragraph setter hyphenates the words of a run of text with the table of the run's language, and does not hyphenate them at all where there is no table for that language.
`layout/chapter_hyphenators.h` decides which table that is.

- **A language is a tag**, as BCP 47 writes one (`en`, `en-US`, `de-1996`).
  Two tags are of the same language when they have the same primary subtag, the part before the first hyphen, compared case-insensitively.
  So `en`, `en-US` and `EN-gb` are of one language, and `enm`, Middle English, is of another.
  An underscore ends the primary subtag as a hyphen does, because some books write one in its place.
  A tag with no primary subtag is of no language.
- **A three-letter code is read as its two-letter code.**
  Some books name a language by its ISO 639-2 code where ISO 639-1 assigns it a two-letter code: `eng` for `en`, `ger` or `deu` for `de`.
  A table in `layout/src/chapter_hyphenators.cpp` holds every such code, in both the bibliographic and the terminological forms: 203 codes in alphabetical order, found by binary search (`LanguageCodeAt()`).
  They come from the list that the Library of Congress publishes as the standard's registration authority ([THIRD_PARTY.md](../THIRD_PARTY.md)).
  So a table added for another language needs no change here.
  A code that has no two-letter equivalent, such as `enm`, stays as it is.
- **Each run of a chapter's text** is in one of the chapter's languages, given by its number, or in the book's own language ([Segments](segment.md)).
  Where the book names no language, text in the book's own language counts as being in the application's default language, which the code that reads the book supplies (the application defines one, `kDefaultLanguage` in `reader/built_in_tables.h`).
  Plain text, which names no language, is in the default language too.
- **Text whose tag the importer did not keep** (a tag of more than 23 bytes, or a sixteenth language in one document) is in the language of the element it is inside ([Computed element styles](element-styles.md)), and is hyphenated in that language: nothing in the chapter records that a tag was dropped there.
- **`ChapterHyphenators` decides once for each chapter** which hyphenator each of the chapter's 16 language numbers has: the first hyphenator whose table is of that language, or none.
  It decides from the hyphenators that the code that reads the book holds, the application's default language, the book's own language and the chapter's tags.
  When the setting later lays out a run for the pager, it looks up the run's hyphenator by the run's language number and compares no tags.
  Until the code that opens a chapter passes the setting the chapter's hyphenators (`HyphenateIn()`), the setting has no hyphenator for any language ([The face setting](face-setting.md), and the made-up rules of [A chapter in pages](pages.md)).
  That code is the book viewer, the pages check or `bn-pages`, and each of them reads the book's own language from its bundle ([The bundle](bundle.md)) when it opens the bundle.
- **Memory**: `ChapterHyphenators` is 64 bytes on the device, a pointer for each language number.
- **Flash**: 2.0 KB as compiled for the device, half of it the codes, at five letters each.

The unit tests check `SameLanguage()` with tags in either case, with regions, with underscores, with three letters and with no primary subtag.
They check that the table of codes is in order, holds no code twice, and maps a sample of codes to the two-letter codes that the list assigns them.
They check `ChapterHyphenators` with an English book with a German passage, a German book with an English passage, a book that names no language and the default language that stands for it, the first of two hyphenators of one language, a hyphenator with no table open, numbers for which a chapter has no language, more tags than a chapter can have, and a segment's own tags.
The tests of the settings check that a setting assigns a heading no hyphenator, whatever its language.
The tests of the book viewer and the pages check lay out an English book, a German one, one that names no language, and passages in other languages, and check that the lines are hyphenated or not according to the tables' languages.
The face setting's fuzz target passes it tags of any bytes for two tables, the default language, the book and the chapter, and checks each run against a straightforward computation of which hyphenator the run should have ([Fuzzing](fuzzing.md)).
