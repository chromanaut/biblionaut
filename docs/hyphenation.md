# Hyphenation

`Hyphenator` (`layout/hyphenator.h`) finds a word's *hyphenation points*, the places where a line may end inside the word.
The [paragraph setter](paragraph-setter.md) passes it the words of a book, and passes the points to the [line breaker](line-breaker.md).
`ChapterHyphenators` (`layout/chapter_hyphenators.h`) chooses the hyphenator for each language of a chapter.

The hyphenator uses Liang's algorithm, as TeX does (Franklin Mark Liang, 1983).
A language is a set of patterns, which are short runs of letters with numbers between them, such as `hy3ph` or `1tio`.
The hyphenator finds every pattern that occurs in a word, and each position in the word gets the largest number that any of those patterns has there.
A line may end where that number is odd.
One pattern can therefore allow a break, and a longer pattern can forbid the same break.

## Words

The caller passes a word as UTF-8, and `Find()` returns each hyphenation point as the number of bytes before it.

- Capital letters count as their lowercase forms, if the table lists them.
- A character that is not a letter of the language divides the word, as do bytes that are not valid UTF-8.
  The hyphenator treats each side as a separate word.
- A word of more than `kMaxLetters` characters has no hyphenation points.
- The paragraph setter does not pass web addresses or email addresses to the hyphenator, because the reader could mistake the hyphen for part of the address ([Addresses](paragraph-setter.md#addresses)).

## Tables

Each language has one table.
`bn-hyphen` builds the table from the language's patterns, and the hyphenator reads it in place, without copying it or allocating memory.
The table stores the patterns as a trie, which the hyphenator reads one letter at a time.
`bn-hyphen` stores identical branches of the trie only once.

A language also has *exceptions*, which are words with their hyphenation points written out.
`bn-hyphen` stores each exception as a pattern whose numbers are larger than any number that an ordinary pattern can have.

**Built-in tables.**
`BuiltIn()` (`hyphenation/built_in.h`) lists the built-in tables, each with its copyright notice.
The only built-in table is for American English, and occupies about 38 KB of flash.
The build downloads TeX's patterns, because the repository contains none, and `bn-hyphen` packs them.
The build compiles the table as constant data, so the hyphenator reads it from flash.
A firmware contains the tables only if it uses them, as the book viewer does.
The build also stores the first 32 bits of the table's SHA-256, with which the [pagination key](pagination-key.md) identifies the table.

**The hyphenator does not trust a table.**
It never reads outside the table, even if the table is damaged.
The header of the table limits the work for each word (`MostWorkFor()`).

**A cache makes the first step fast.**
The hyphenator searches the trie from every position in a word, and each search begins in the trie's first state, which has an edge for nearly every letter.
`Open()` therefore caches the first state's edge for each letter, and the letter for each character below 128.
Without the cache, an X4 takes about a sixth longer to lay out hyphenated text.
`Find()` also returns early if a word has too few bytes for a break.
About half of the words in English text are that short.

### The table's format

Numbers are little-endian.
The table consists of exactly five parts:

1. **The header**, 16 bytes:

   | Offset | Bytes | Content |
   |---|---|---|
   | 0 | 4 | `BNHY` |
   | 4 | 1 | The version, 2. The hyphenator reports any other version as `kOtherVersion` |
   | 5 | 1 | The fewest letters before a break |
   | 6 | 1 | The fewest letters after a break |
   | 7 | 1 | The most letters in a pattern, counting the ends of a word |
   | 8 | 2 | The number of entries in the letter list |
   | 10 | 2 | The number of edges |
   | 12 | 2 | The size of the values, in bytes |
   | 14 | 1 | The most edges that leave one state |
   | 15 | 1 | The size of the language tag, in bytes, at most `kMaxLanguageBytes` |

2. **The language tag**, in BCP 47 form (`de-1996`).
   The code only compares it, so it may contain any bytes.
3. **The letter list**, 4 bytes for each character that counts as a letter, in the order of the code points:
   - the code point, 3 bytes;
   - the letter's number, 1 to 254.
     Another form of a letter, such as its capital, has its own entry with the same number.
4. **The edges** of the trie, 5 bytes each.
   A state is a sequence of edges, and the first state begins at edge 0:
   - the number of the letter that the edge matches, 1 byte, or 0 for the end of a word;
   - the edge at which the next state begins, 2 bytes, or 0xFFFF if no pattern continues;
   - 2 bytes whose bit 15 marks the last edge of the state.
     The other bits are 0 if no pattern ends here.
     Otherwise they are one more than the offset of the pattern's numbers in the values.
5. **The values**, which are the numbers of the patterns, without zeros.
   Each pattern has one byte with the count of its numbers, and then two bytes for each number:
   - the position, as a count of letters back from the pattern's end;
   - the number, 1 to 15.

The hyphenator reads a state's edges in order, and follows the first edge that matches the letter.
It stops after the edge that is marked last, or after as many edges as the header allows for a state.
In a table that `bn-hyphen` did not write, several edges of a state can match the same letter.
The cache must then choose the same edge as this search.

## Choosing a table by language

Patterns are valid for only one language.
The paragraph setter therefore hyphenates text with the table for the text's language, and does not hyphenate the text if there is no such table.

Each run of a chapter's text has a language number: 0 for the language of the book, or 1 and above for a language that the [chapter's segment](segment.md) lists.
`ChapterHyphenators` compares the languages once for each chapter, and stores a pointer to a hyphenator, or null, for each number.
For each language, it chooses the first hyphenator whose table has the same language.
To lay out a run, the [face setting](face-setting.md) only looks up the pointer.

Two rules apply if a tag is missing:

- If the book names no language, `ChapterHyphenators` uses the application's default language (`kDefaultLanguage` in `books/built_in_tables.h`).
  Plain text is also in the default language.
- If the importer could not store a tag ([limits](limits.md)), the text has the language of the text around it.

The code that opens a chapter passes the `ChapterHyphenators` to the face setting (`HyphenateIn()`).
Until then, the paragraph setter does not hyphenate the text.

**Comparing tags.**
`SameLanguage()` compares only the primary subtags, which are the parts before the first hyphen, and ignores case.
So `en`, `en-US`, and `EN-gb` are the same language, and `enm` (Middle English) is a different one.
Books do not always follow BCP 47, so the function also accepts two other forms:

- An underscore ends the primary subtag, as in `en_US`.
- An ISO 639-2 code counts as the two-letter ISO 639-1 code of the same language: `eng` as `en`, and both `ger` and `deu` as `de`.
  The source file lists all of these codes ([THIRD_PARTY.md](../THIRD_PARTY.md) names their source), so the list needs no change when you add a table for another language.

## Building and trying a table

```
./build/host/tools/hyphen/bn-hyphen pack patterns.txt --language en --out table.bnhy
./build/host/tools/hyphen/bn-hyphen words table.bnhy words.txt
./build/host/tools/hyphen/bn-hyphen info table.bnhy
```

`pack` reads patterns as TeX writes them, separated by spaces or line breaks.
It cannot read a TeX file, in which the patterns are inside `\patterns{...}`.
Use the plain-text files that TeX's hyphenation package (hyph-utf8) has for each language: `hyph-en-us.pat.txt` contains the patterns, and `hyph-en-us.hyp.txt` the exceptions.
`bn-hyphen` without arguments prints the options for the exceptions, for the capitals and other forms of the letters, and for the fewest letters before and after a break.

For the nine TeX patterns that occur in the word "hyphenation", `pack` prints:

```
patterns 9, exceptions 0
letters 9, as 18 characters
states 13, edges 18 (18 if identical branches were stored separately), widest 5
longest pattern 5, values 21 bytes
table 201 bytes
```

`words` reads words from a file or from standard input, one on each line, and prints each word with a `-` at every hyphenation point: `hy-phen-ation`.

`info` prints what a table contains:

```
table 201 bytes, version 2
language en
letters before a break 2, after one 3
characters that are letters 18
edges 18, widest state 5, longest pattern 5
values 21 bytes
most work for a word of 63 letters 6985
```

The host build writes the American English table to `build/host/parts/third_party/hyph-en-us/american_english.bnhy`, for use with `bn-hyphen` and `bn-lines`.
`third_party/hyph-en-us/CMakeLists.txt` pins the patterns.

## Tests

```
./build/host/tests/layout_tests --gtest_filter='Hyphenator.*:AmericanEnglish.*:SameLanguage.*:LanguageCodes.*:ChapterHyphenators.*'
./build/host/tests/tools_tests --gtest_filter='HyphenPack.*'
ctest --preset host -R 'e2e.Hyphen|fuzz.Hyphen'
```

The unit tests compare the hyphenator with a slow implementation that tries every pattern at every position, on generated patterns and words.
They also pass it damaged tables, and check that it stays within the table and within `MostWorkFor()`.
The end-to-end test (`tests/e2e/hyphen_tool.py`) compares `bn-hyphen` with a Python implementation, and a [fuzz target](fuzzing.md) tries arbitrary tables and words.
