# Where a word may be broken

`layout/hyphenator.h` finds the places a word may be broken across two lines, by the method TeX uses (Franklin Mark Liang, 1983).
A language is a set of patterns: short runs of letters with a number at each place between them, such as `hy3ph` or `1tio`.
Every pattern that occurs in a word is laid over it, each place takes the largest number any pattern puts there, and the word may be broken where that number is odd.
So one pattern can allow a break and a longer one forbid it again.

- **A table for each language**, made from its patterns by `bn-hyphen` and read where its bytes lie: in the firmware itself, or wherever else it is kept.
  Nothing is copied out of it and nothing is allocated.
  The patterns are a tree, read a letter at a time, and branches that are alike are kept once.
- **A table says which language it is of**, as a tag of BCP 47 (`en-US`, `de-1996`) of up to 32 bytes, which `bn-hyphen pack --language` writes into it and `Hyphenator::Language()` gives, where it lies in the table.
  Nothing else in the firmware names a language: which table breaks which text is worked out by comparing tags ([Which text a table is for](#which-text-a-table-is-for), below).
  The tag is in the second version of the format; a table of the first is refused, and said to be of another version (`kOtherVersion`).
- **Tables are built in** (`hyphenation/built_in.h`, `BuiltIn()`, a list of them with each one's copyright notice), so far one: TeX's patterns for American English.
  No patterns are in this repository: the build downloads them (4,938 patterns, and 14 words written out with their breaks) and makes them into a table of 38,054 bytes that says it is of `en-US`, which is compiled in as constant data.
  On the device it stays in flash and is read there.
  The tables are only in a program that asks for them: the layout and pages checks and the text and book viewers (`reader/layout_check.h`, `reader/pages_check.h`, `reader/text_viewer.h`, `reader/book_viewer.h`), and not a normal firmware, which shows a test pattern.
  A table made from TeX's patterns for German (36,709) is 234,154 bytes.
- **A word** is given as UTF-8, and the places come back as how many bytes of it come before each break.
  Capitals count as their small letters.
  A character the language has no letter for divides the word, and each side is looked at by itself; so do bytes that are not UTF-8.
  A word of more than 63 characters is given no places.
  The paragraph setter does not ask about an address on the web or for e-mail, which it breaks where the Chicago Manual of Style says and never with a hyphen ([Setting a paragraph's text in lines](paragraph-setter.md)).
- **Words written out** with their breaks, as a language's exceptions are, go into the table as patterns of their own that no other pattern can change.
- **A table is not trusted.**
  Whatever its bytes are, nothing outside it is read, and a word is answered within the work the table's own header allows: no more starts than the word has letters, no further from each than the longest pattern, no more edges at a step than the widest state has (`Hyphenator::MostWorkFor`).
  With the American English table that is 81,915 edges and numbers for a word of 63 letters.
  Over the 235,976 words of a dictionary, the most any one took was 633, and they took 214 each on average.
- **What is noted of a table** when it is opened, 384 bytes in the object: which letter each character below 128 is, and which edge leaves the first state on each letter.
  Every start in a word begins at the first state, which has an edge for nearly every letter (27 in English), so finding the one wanted there was a third of all the looking over that dictionary.
  And a word of fewer bytes than a break needs letters about it is sent back before it is read: 47% of the words of the Project Gutenberg books in `corpus/` are such.
  What a table says is not changed by any of it: the first state's edges are noted in the order they would be gone through.
  On the X4, setting the text of 34 books with the words hyphenated took 159 s, and 100 s with none: 18 µs for each of the 3.3 million words asked about.
  Going through the first state's edges and looking every character up in the letter list, it was 187 s, 26 µs a word.
- **Flash**: 1.9 KB, as compiled for the device, without a table.

`bn-hyphen` makes a table and breaks words with one:

```
./build/host/tools/hyphen/bn-hyphen pack patterns.txt --language en --out table.bnhy
./build/host/tools/hyphen/bn-hyphen words table.bnhy words.txt
./build/host/tools/hyphen/bn-hyphen info table.bnhy
```

`pack` takes patterns as they are written for TeX, with spaces or line ends between them, and the language they are of (`--language`); and optionally the language's exceptions (`--exceptions`), a list of its letters' other forms such as their capitals (`--letters`), and the fewest letters it leaves before and after a break (`--left`, `--right`: 2 and 3 unless told).
For the nine patterns of TeX's that the word "hyphenation" meets, it says:

```
patterns 9, exceptions 0
letters 9, as 18 characters
states 13, edges 18 (18 before like branches were kept once), widest 5
longest pattern 5, values 21 bytes
table 201 bytes
```

`words` prints each word of a file, or of what it is given to read, with a `-` at every place it may be broken: `hy-phen-ation`.
`info` says what a table holds, its version and its language first; of that table:

```
table 201 bytes, version 2
language en
letters before a break 2, after one 3
characters that are letters 18
edges 18, widest state 5, longest pattern 5
values 21 bytes
most work for a word of 63 letters 6985
```

The build makes the American English table the same way, with `--language en-US`, from the plain-text files that TeX's hyphenation package (hyph-utf8) keeps beside each language's TeX file: `hyph-en-us.pat.txt` for the patterns and `hyph-en-us.hyp.txt` for `--exceptions`.
The TeX file itself will not do, as its patterns are inside `\patterns{...}`, which `pack` does not read.
`third_party/hyph-en-us/CMakeLists.txt` names the commit they are taken from and the hash of each.
The table is left in the build, at `build/host/parts/third_party/hyph-en-us/american_english.bnhy`, for `bn-lines` or `bn-hyphen words` to be given; a unit test holds what is compiled in to that file, byte for byte, and to words whose breaks TeX gives.

Its tests write tables of their own, the plain way and with nothing shared, and compare the places found with laying every pattern over every place: 300 made-up sets of patterns, 60 words each.
A table with any one byte changed, and tables of bytes that are no table at all, have to be answered within the work they state and without a read outside them.
A table says the language it was made with, a tag of any bytes up to the most, where it lies in the table; one whose tag is longer, or of the first version, is refused.
A table whose first state is not what `bn-hyphen` would write (two edges on one letter, no edge marked last, more edges than the table says a state has, bytes changed anywhere among its edges) is held to a second reading of it, an edge at a time (`tests/support/hyphen_patterns.h`), in some three thousand such tables; and a table opened on a hyphenator that had another open to nothing being left of the first.
The tables `bn-hyphen` makes are checked the same way, against the plain ones too.
And an end-to-end test (`tests/e2e/hyphen_tool.py`) sets `bn-hyphen` beside a second way of breaking the same words that shares none of its code, on 150 made-up languages with letters of one byte to four, each with a tag of its own that `info` has to give back.
Tables and words that nobody wrote are the fuzz target's (see [Fuzzing](fuzzing.md)).

## Which text a table is for

A table is of one language, and it would break the words of another where that one does not break them.
So a run's words are broken by the table of its language, and by none where no table is of it: `layout/chapter_hyphenators.h` works out which.

- **A language is a tag**, as BCP 47 writes one (`en`, `en-US`, `de-1996`), and two tags are of one language where they have the same primary subtag, which is what comes before the first hyphen, in letters of either case.
  So `en`, `en-US` and `EN-gb` are of one language, and `enm`, Middle English, is of another.
  An underscore ends the primary subtag as a hyphen does, since some books write one in its place; and a tag with no primary subtag is of no language.
- **A three-letter code is read as its two-letter one.**
  Some books name a language by its code of ISO 639-2 where ISO 639-1 gives it one of two letters: `eng` for `en`, `ger` or `deu` for `de`.
  Every such code is in a table in `layout/src/chapter_hyphenators.cpp`, the bibliographic and the terminological forms both, 203 of them in the order of their letters and found by halving (`LanguageCodeAt()`), from the list the Library of Congress publishes as the standard's registration authority ([THIRD_PARTY.md](../THIRD_PARTY.md)).
  So a table added for another language needs nothing changed here.
  A code that has no two-letter one, such as `enm`, stays itself.
- **A run of a chapter's text** is in one of the chapter's languages, by its number, or in the book's own ([A chapter's bytes](segment.md)).
  Text in the book's own language, where the book names none, is taken to be in the reader's default language, which whoever reads the book says (the application has one, set where it is put together, `reader/src/app.cpp`); and plain text, which names no language, is in it too.
- **Text whose tag was not kept** when the chapter was imported (a tag of more than 23 bytes, or a sixteenth language in one document) is in the language of the element it is inside ([What each element comes to](element-styles.md)), and is hyphenated as that is: nothing in the chapter says that a tag was left out there.
- **Worked out once for a chapter** (`ChapterHyphenators`): from the hyphenators whoever reads the book holds, the reader's default language, the book's own and the chapter's tags, which hyphenator each of the chapter's 16 language numbers has, the first whose table is of it, or none; so that setting a run looks one up and compares no tags.
  A setting told nothing of a chapter has no hyphenator for any language.
  Whoever opens a chapter tells the setting ([A book's blocks in an image's faces](face-setting.md), and the made-up rules of [A chapter in pages](pages.md)): the book viewer, the pages check and `bn-pages`, each of which reads the book's own language from its bundle ([The file a book is imported into](bundle.md)) as the bundle is opened.
- **Memory**: `ChapterHyphenators` is 64 bytes on the device, a pointer for each number.
- **Flash**: 2.0 KB, as compiled for the device, half of it the codes, five letters each.

Its unit tests hold `SameLanguage()` to tags in letters of either case, with regions, with underscores, of three letters and with no primary subtag; the table of codes to its order, to no code twice and to codes the list gives; and `ChapterHyphenators` to an English book with a German passage, a German book with an English one, a book that names no language and the default that stands for it, the first of two hyphenators of one language, one with no table open, numbers a chapter has no language of, more tags than a chapter has, and a segment's own tags.
The settings' tests hold a heading to no hyphenator whatever its language, and the book viewer's and the pages check's an English book, a German one, one that names none and passages in other languages to lines broken or not as the tables' languages say.
The face setting's fuzz target tells it tags of any bytes for two tables, the default, the book and the chapter, and holds each run to a plain working-out of them ([Fuzzing](fuzzing.md)).
