# The paragraph setter

`ParagraphSetter` (`layout/paragraph_setter.h`) lays out a paragraph's text in lines.
The [line breaker](line-breaker.md) chooses where lines end, but knows only widths.
The setter converts the text to items for the breaker, which are boxes of text, spaces, and breaks.
It then converts each line from the breaker back to a range of the text.

The caller passes the text in runs, each with a *style*, which is a number that the setter passes to the measure.
For each word, the setter:

1. finds the places where a line may end inside the word, some of which come from the [hyphenator](hyphenation.md);
2. gets the widths of the pieces between those places from a `TextMeasure`, which the caller provides;
3. adds the pieces to the breaker, one item at a time.

The setter does not use fonts or pixels: widths are in the unit of the measure.
The [line placer](line-placer.md) justifies the lines.
The setter does not know the rules for line breaks in scripts without spaces between words.

## Spaces and line ends

- Spaces, tabs, and carriage returns separate words.
  Several in a row form one space, as wide as all of them together.
  The setter drops spaces at the start and the end of a line.
- A no-break space (U+00A0) is part of its word.
- A line feed ends the line, and so does a call to `EndLine()`, which adds nothing to the text.
  At the start of a line, each of them creates an empty line.
  To avoid the empty line, call `EndLine()` only if `AtLineStart()` returns false.

### Indentation

With `ParagraphSettings::keepsIndent`, the spaces at the start of a line indent the line.
The [pager](chapter-pager.md) sets it for a block that keeps its white space as written, such as a code listing or a poem in a `pre`.
`TextLine::indent` contains the indentation, which `TextLine::width` does not include.

- The setter indents only the first line of the paragraph and a line after a line feed, not a line after `EndLine()`.
- The style of a space determines its width.
  A tab extends to the next multiple of `kTabStop` spaces, the default of CSS's `tab-size`.
  Between words, a tab is as wide as a space.
- An indentation is at most 1/`kIndentShare` of the narrowest line, so that deeply indented text fits on a narrow page.
- The setter reduces an indentation further if the line's first word would not fit after it.
  Only the part of the word before its first break without a penalty has to fit.
  If even that part is wider than a line, only the part before the first break of any kind has to fit.

## Words

A word is any text between spaces.
The style can change inside a word, and the hyphenator still gets the whole word.
The style can change only between characters: if a run ends inside a character, the whole character has the style of its first byte.

The setter splits a word that is longer than `kMaxWordBytes` or has more than `kMaxStyles` stretches of one style.
It does not pass the parts to the hyphenator.

The caller passes an inline picture as one byte in a special style, which contains the picture's width (`PictureStyle()`).
The setter treats the byte as a letter, so a picture beside letters is part of their word.

### Where a line may end inside a word

| Place | The line shows | Cost |
|---|---|---|
| A hyphenation point | A hyphen | The hyphen penalty |
| A soft hyphen (U+00AD) | A hyphen | The hyphen penalty |
| After a hyphen or a dash in the text | Nothing extra | None |
| At a zero width space (U+200B) | Nothing extra | None |
| Inside an [address](#addresses) | Nothing extra | The hyphen penalty |
| Between any two characters, in a [stretch that is too wide](#stretches-that-are-too-wide) | Nothing extra | `kLastResortPenalty` |

`ParagraphSettings` contains the hyphen penalty, and the additional costs for lines that end at hyphens in a row or before a last line.
Those additional costs apply only if the line shows a hyphen.

If a word contains a soft hyphen, the setter does not pass it to the hyphenator, because the book has already marked its breaks.
Soft hyphens and zero width spaces are never visible in a line, and the setter does not measure them.

After a hyphen or a dash, a line may not end in these cases:

- The word has only hyphens and dashes up to this point.
- Another hyphen or dash follows.
- The character is a hyphen-minus and a digit follows, because it may be a minus sign.
- The character is a hyphen-minus in an address, where a line may end before it instead.
- Punctuation that may not begin a line follows: `. , ; : ! ? ) ] } > " '`, U+2019, U+201D, or U+00BB.
  For example, the quotation mark that closes interrupted speech stays with its dash.
- A word joiner (U+2060) or U+FEFF follows.
  Books use these characters to prevent a line break, for example at the dash between two years.
  The setter respects them only after a hyphen or a dash, so a line can still end at a space beside them.

### Addresses

The setter never adds a hyphen to a web address or an email address, except at a soft hyphen in the text.
A line may end inside an address where the *Chicago Manual of Style* allows it:

- after a colon, but not inside `://`;
- after a double slash;
- before a single slash, or before any of `. - _ ~ ? # % , @`, so that the next line clearly continues the address;
- before or after `=` or `&`.

Each side of a break must contain a part of the address.
A line may end before one of the listed characters only if more of the address follows the character.
For example, `(www.gutenberg.org),` can break into `(www.gutenberg` and `.org),`.

A word is an address in any of these cases:

- It contains `://` after a letter.
- It begins with `www.`, in uppercase or lowercase, and then a letter or digit.
- It contains an `@` between two letters or digits, and later a dot before a letter.
- It begins with a domain name, and either a slash directly follows the name or no letter or digit follows it (`gutenberg.org/ebooks/11`).

In these rules, letters and digits are only those of ASCII.
A *domain name* is a sequence of labels with dots between them.
Labels contain letters, digits, and hyphens.
The last label must have two to six letters, all lowercase or all uppercase, and the label before it at least two characters.
These limits exclude abbreviations such as `e.g.`, and some words with a missing space after a period, such as `St.John`.

Brackets and quotation marks may come before the address.
The punctuation that may not begin a line can follow the address, and is not part of it.
`Example.com’s` is not an address, because a letter follows the name.

If the setter splits a very long word into parts, every part after an address is an address too.

### Stretches that are too wide

A stretch of text with no place where a line may end can be wider than the paragraph's narrowest line.
The setter then allows a line to end between any two characters of the stretch.
If the style changes in the stretch, and the text in the next style fits on a line by itself, the setter allows a line to end only at the change.
In a word that it splits into parts, it also allows a line to end between any two characters.
Text in a script without spaces therefore fills its lines.
If the narrowest line has no room for the hyphen at a hyphenation point or a soft hyphen, a line may end there without a hyphen.

A line is therefore too wide only if a single character is wider than the line, or if the line has no room for the additional width of its end ([Measuring](#measuring)).

`TextLine::cut` is true if such a line end divides a word or a number.
The pager uses it to find table cells that are too narrow ([The chapter pager](chapter-pager.md)).
The flag is false if the line ends beside a picture.
It is also false beside a character of a script in which lines may end anywhere, such as Chinese, or that has no spaces between words, such as Thai.

## Measuring

`TextMeasure::Measure()` gets a stretch of text in one style and the places where a line may end in it.
For each piece between those places, it returns three widths:

- the width of the piece;
- the additional width of a line that ends after the piece with a hyphen;
- the additional width of a line that ends after the piece without a hyphen.

The last two are necessary because a line end can change the glyphs beside it.
For example, a font can kern a dash with the next letter, or combine two letters into a ligature, but only if both are on the same line.
If a line end without a hyphen makes the text before it narrower, the third width is 0, so the setter counts the line as slightly wider than it is drawn.
In a few other cases, the drawn line can be narrower or wider than the setter's width ([The line placer](line-placer.md#limits)).
`FaceMeasure` (`layout/face_measure.h`) implements the interface for real fonts.

## Long paragraphs

A paragraph can have any number of lines in a fixed amount of memory.
The caller provides an array of nodes for the breaker and an array of `Record`s for the setter.
The setter uses one record of 4 bytes for each item on the lines that it has not emitted.
If the records run out, the setter makes the breaker *settle* lines: choose and emit them without the text that follows (`LineBreaker::Settle()`).
If all the records belong to one line, the setter ends that line.

The importer divides a very long paragraph into blocks, and the pager ends each block except the last with `Finish(true)`.
The setter then lays out the block's final line like any other line, and `TextLine::last` is false for it.

One call does a limited amount of work (`ParagraphSetter::MostWorkFor()`), so `AddText()` can return before it has accepted all the text.
A call handles at most one word, and adds at most one item to the breaker or makes it settle lines once.

## Trying it

`bn-lines` (`tools/lines`) lays out a file of paragraphs with this code.
It uses an artificial face (`layout/made_up_face.h`), in which the width of each character depends only on its first byte.
You can therefore add up the width of a line by hand.
Text between two asterisks is in a second, wider style.
To lay out text in real fonts, use `bn-pages --fonts` ([A chapter in pages](pages.md)).

This example uses the table from [Hyphenation](hyphenation.md#building-and-trying-a-table):

```
$ cat text.txt
Nobody on the quay had a word for hyphenation, and the well-known lamp was *lit* before anyone asked.
$ ./build/host/tools/lines/bn-lines text.txt --table table.bnhy --width 640
0	18	584	3	-	Nobody on the quay
19	36	562	4	h	had a word for hy-
36	54	540	2	-	phenation, and the
55	70	508	1	-	well-known lamp
71	85	426	2	-	was lit before
86	99	432	1	l	anyone asked.
```

The columns are the start and end of the line in the text, its width, the number of spaces between words, its flags, and its text.
The flag `h` marks a line that shows a hyphen, and `w` a line that is too wide.
The flag `l` marks a line that ends at a line feed or at the end of the paragraph.

`--figures` prints the cost of the layout and a checksum of the lines (`layout/line_digest.h`), for comparison with the [layout check](layout-check.md) on a device:

```
$ ./build/host/tools/lines/bn-lines text.txt --table table.bnhy --width 640 --figures
paragraphs 1, bytes of text 99, lines 6, the most in one paragraph 6
lines with a hyphen shown 1, too wide 0
words the hyphenator was asked about 18, last-resort breaks 0
lines settled early 0, in 0 paragraphs; lines cut short when the records ran out 0
most nodes in use at once 22 of 256
calls 98; the most work in a call: setter 36 of 1533, breaker 17 of 37888
bytes measured 82; checksum of the lines 65aeed32
```

## Tests

```
./build/host/tests/layout_tests --gtest_filter='ParagraphSetter.*'
ctest --preset host -R 'e2e.LinesTool|fuzz.Paragraph'
```

The unit tests compare the setter, on generated paragraphs, with a simple implementation that handles a whole paragraph at once.
That implementation recognizes addresses with a separate parser (`tests/support/address_reading.h`).
The end-to-end test (`tests/e2e/lines_tool.py`) compares the cost of the lines from `bn-lines` with the lowest possible cost, which a Python implementation calculates.
