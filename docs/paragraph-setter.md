# The paragraph setter

`layout/paragraph_setter.h` sits between a paragraph's text and the line breaker.
It accepts the text as it arrives, in runs that each have a style.
It finds the words, queries the hyphenator for where each word may be broken, and queries a measure for the widths of the word's pieces.
It passes the breaker its items, and for each line the breaker passes back, it reports which bytes of the paragraph's text are on that line.
It does not work with fonts.
It measures text with a `TextMeasure` that the caller provides, in whatever unit the lines' widths are in.

- **Spaces** are where a line may end.
  Several spaces in a row count as one space as wide as all of them together.
  The setter drops the spaces at the start of a paragraph and the spaces after a line end that the text forces.
  A line feed is such a line end, and so is a call to `EndLine()`, which adds no byte to the text.
  At the start of a line, `EndLine()` ends an empty line, as a second line feed in a row does, so a caller that wants no empty line first asks `AtLineStart()`, which is true until a word comes after the paragraph's start or a line end.
  `AtParagraphStart()` stays true through leading spaces, and becomes false with the first word or line end, even before the setter emits a line.
- **A line's indentation** is the spaces that begin it, in a paragraph that keeps them (`ParagraphSettings::keepsIndent`): the spaces at the start of the paragraph, and those after a line feed.
  The pager sets this for a block whose white space is kept as the book writes it, such as a code listing or a poem in a `pre`.
  These spaces are on no line, as in any other paragraph, and the setter reports how far in they move the line's text (`TextLine::indent`).
  So a line's text, its width, and its count of places between words are the same with the indentation as without it, and the breaker counts the indentation in how full the line is.
  - Each space is as wide as a space in its own style.
    A tab reaches to the next multiple of eight spaces (`kTabStop`), as CSS's `tab-size` has it by default.
    A tab between two words is as wide as a space.
  - A line that the text wraps onto has no indentation, and neither has a line after a call to `EndLine()`: the text writes no line end at either place.
  - A line of only spaces is an empty line, and spaces after the paragraph's last line end add no line.
  - An indentation takes at most half of the paragraph's narrowest line (`kIndentShare`).
    A listing that is indented by 40 characters would otherwise leave no room for its text on a narrow page.
  - It takes less where the line's first word would not fit after it but fits on a line by itself, so that an indentation never leaves the first word too little room.
    The later words of the line break as in any other line, so a shorter line can end with a hyphen where the full line would not.
    A word that is wider than a line may break in any case, and the indentation leaves room for what comes before its first break.
- **Words** are everything else, including a no-break space.
  A word may change style partway through and still be one word: the setter passes the hyphenator the whole word, and measures each part in its own style.
  A character is in the style its first byte arrived in.
  If a run ends partway through a character, the setter puts the bytes that complete the character in that style.
  So a word changes style only where a character begins.
  The setter splits a word in more than eight styles into parts, as it does a run of bytes too long to be one word, and splits it only where a character begins.
- **A picture among the words** reaches the setter as a byte in a style that stands for the picture (`PictureStyle()`), whose number states the picture's width.
  The measure counts each such byte as that wide, with no hyphen after it and nothing added at a line's end ([The chapter pager](chapter-pager.md)).
  The setter treats the style as any other, so a picture beside letters is part of their word, and a line ends beside it only where a line could end beside a letter.
- **Where a line may end inside a word**:
  - Where the hyphenator allows a break, at a penalty the caller sets, with a hyphen shown.
  - At a soft hyphen, in the same way.
    A word that contains a soft hyphen may break at its soft hyphens, and never where the hyphenator would have chosen.
    At either of these two kinds of break, the hyphen is as wide as the measure reports for a hyphen at that place.
    For each piece of a word, the measure returns the piece's width and also what a hyphen shown after the piece adds to the line's width.
    So a measure whose face draws a word's letters differently where a line ends among them (kerned with the hyphen, or with no ligature across the line end) lets the setter count the line's width as the line will be drawn.
    A line shows a hyphen only at these two kinds of break, so only they count for the costs that the caller sets for hyphens in a row and before a paragraph's last line (`ParagraphSettings::hyphenCosts`, [The line breaker](line-breaker.md)).
  - After a hyphen or a dash written in the word, with no penalty and nothing extra shown.
    The exceptions are a hyphen or dash that the word begins with, a place between two of them, a place between a minus and a figure, a place before punctuation that no line may begin with, and a place where a word joiner (U+2060) or U+FEFF follows immediately.
    That punctuation ends a sentence or closes a bracket or a quotation (`. , ; : ! ? ) ] } > " '` and U+2019, U+201D, U+00BB).
    So a question mark after a dash, or the quotation mark that closes interrupted speech, stays on the line with the dash.
    A book puts a word joiner where no line may end, for example on either side of the dash between two years.
    A word joiner prevents a line break only after a dash: a word joiner beside a space does not keep the words on either side of the space together.
    The measure also returns, for each piece, what ending a line after the piece with nothing shown adds to the line's width, and the setter counts it at a break after a hyphen or a dash and inside addresses (below).
    In a face that kerns the dash with the letter after it, the dash at the end of a line moves the pen by its own step, which may be wider than its kerned step.
    Where its own step is narrower, the measure returns 0, so the setter counts the line as wide as its pieces, and the line is drawn that much narrower than counted, never wider.
  - At a zero width space.
- **Addresses** on the web and for e-mail are never broken with a hyphen shown, except at a soft hyphen that the book put in one, and the setter does not pass them to the hyphenator.
  A line may end inside an address where the Chicago Manual of Style allows a URL or an e-mail address to be broken, with nothing extra shown, at the penalty of a hyphen.
  To the breaker, an address is a word whose breaks are at those places, and the breaker breaks an address no more readily than it hyphenates a word.
  The break points are:
  - after a colon, but not inside `://`;
  - after a double slash;
  - before a single slash, a dot, a hyphen-minus, an underscore, a tilde, a question mark, a number sign, a percent sign, a comma, or an at sign, so that the next line begins with that character and plainly continues the address;
  - before or after an equals sign or an ampersand.

  So `(www.gutenberg.org),` may break into `(www.gutenberg` and `.org),`, and `www.gutenberg.org/contact` into `www.gutenberg.org` and `/contact`.
  An e-mail address may break before its `@`, and `http://` may end a line before the rest of its address.
  A line never ends at either end of an address: every break has part of the address on both sides, and a character that a line may end before is always followed by more of the address.
  An address begins after the brackets and quotation marks that open its word.
  It ends before the punctuation at the end of its word that closes a bracket or a quotation or ends a sentence (`. , ; : ! ? ) ] } > " '`, and `’`, `”`, and `»`).

  The setter treats a word as an address if it is one of these:
  - a word that contains `://` with a letter before it;
  - a word that begins with `www.` followed by a letter or a figure;
  - a word with an `@` that has a letter or a figure on either side, and after the `@`, a dot followed by a letter;
  - a domain name, from the word's start to its end or to a slash (`standardebooks.org`, `gutenberg.org/ebooks/11`).

  A domain name is a sequence of labels of letters, figures, and hyphens, with a dot between each two.
  The next-to-last label is two bytes or longer, and the last label is two to six letters, either all lowercase or all uppercase.
  Letters and figures are ASCII ones, and everywhere but in the last label of a domain name, either case is allowed.
  Brackets and quotation marks may open the word before an address that has to be at the word's start.
  Punctuation that contains no letter or figure may follow a domain name, including a period that ends a sentence.
  The rules for a domain's last two labels keep out abbreviations run into a word, such as `e.g.`, `A.B.ish`, or `St.John`.
  A name with a letter after it (`Example.com’s`) is not treated as an address.
  When the setter splits a run of bytes too long to be one word into parts, a later part is an address if the part before it was.
  The same rules decide whether a line may end where the later part begins, using the last bytes of the part before.
- **What the setter reports for a line**: where the line's text begins and ends in the paragraph, how wide the line is, and how many places between words it has (the count that justifying it to the full width needs).
  It also reports whether to show a hyphen after the line, and whether the line ends the paragraph or ends where the text forces a line end.
  A line's text begins with the first character of its first word and ends with the last character of its last word.
- **A paragraph that continues**: when a paragraph continues after the text that the caller passed to the setter, to be laid out separately from that point (one of the blocks that a paragraph too long for one block was cut into), the caller finishes it with `Finish(true)`.
  The breaker then chooses its last line and charges its cost as it does for any other line, instead of letting it run short as a paragraph's last line may.
  The setter does not report that line as ending the paragraph, so the line is justified as the others are.
  A line that the text forces to end is still a last line.
- **Nothing runs past the end of a line.**
  Where a stretch has nowhere to end a line and is wider than the paragraph's narrowest line, a line may end between any two of its characters, as a last resort.
  The setter then fills the lines the stretch runs over as it fills lines of words.
  It does the same with a run of bytes too long for it to accept as one word (252 bytes), which is how text in a script written without spaces comes out as full lines.
  A line may also end without a hyphen at a place where a word could be broken, if the narrowest line has no room for the hyphen.
  Only a character that is itself wider than a line makes a line too wide.
- **A line that cuts a word.**
  The setter reports whether a line that ended as a last resort shows the reader a word or a number in two pieces (`TextLine::cut`).
  The pager uses this to find a table's cell that is too narrow for a word ([The chapter pager](chapter-pager.md)).
  A line that ends beside a picture cuts no word, and neither does one that ends beside a character of a script whose lines may end between any two characters: Chinese, Japanese, Korean, Yi, Thai, Lao, Tibetan, Burmese, Khmer, or Javanese.
- **Memory** is the caller's.
  The setter uses the breaker's nodes, and a 4-byte record for each item that is not yet on a line that the setter has passed to the caller's `TextLineSink`.
  768 records (3 KB) are a sensible number for 256 nodes.
  When the records run out, the setter has the breaker settle lines early and pass them on.
  The setter object itself is about 1.2 KB, most of it for the word it is working on.
- **Flash**: 9.2 KB, as compiled for the device, of which recognizing addresses and finding where they may be broken occupies 2.5 KB.
- **One call's work**: a paragraph needs many calls, and a call need not accept all the text it is offered.
  Each call looks at no more than a word's worth of bytes (255), passes the hyphenator one word at most, has the measure read a word's worth of bytes at most, and passes the breaker one item at most (`ParagraphSetter::MostWorkFor`).
  The setter scans a word once, a byte at a time, for soft hyphens and for whether it is an address, in the call that first cuts the word into pieces.
  The hyphenator and the breaker bound their own work.
- **Not done**:
  - anything on a line that is not text, but for a picture among the words that the caller passes as a byte in a style that stands for it;
  - the line-breaking rules of scripts written without spaces between words;
  - justifying a line, which the line placer does when the caller draws the line ([The line placer](line-placer.md)).

`bn-lines` (`tools/lines`) lays out a file of paragraphs with this code.
It measures in a made-up face whose widths it documents (`layout/made_up_face.h`: a lowercase letter is 36 quarter pixels wide, an `i` 18, an `m` 54), so a person can add up a line's width by hand.
Laying out text in a fonts image's faces uses `layout/face_measure.h` instead, as `bn-pages --fonts` does ([A chapter in pages](pages.md)).
Text between two asterisks is in a second style, a little wider.
Here it runs with the table made in [Hyphenation](hyphenation.md) from the nine patterns that "hyphenation" matches:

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

Each line shows where it begins and ends in the paragraph's text, its width, its number of places between words, its flags (`h`: a hyphen is shown; `l`: it is a last line; `w`: it is too wide), and its text.
`--figures` prints instead the cost of laying out the paragraphs, with a checksum of all the lines (`layout/line_digest.h`: each line's start and end, width, number, places between words, and flags):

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

The tests lay out paragraphs written by hand for each rule.
They also compare the setter with a second way of making a paragraph's items, written for the tests, which handles the whole paragraph at once: it finds, cuts, and measures every word before it passes the breaker anything.
The comparison runs on 600 made-up paragraphs, half of them with addresses among their words, and on 600 more made mostly of addresses and address-like words, on lines that hold one or two of them.
The second way recognizes an address with its own parser (`tests/support/address_reading.h`), which splits a word with the standard library's search functions and shares nothing with the setter's single scan over the bytes.
Another 400 paragraphs, with lines as narrow as a letter, little memory, and text offered a byte or a few bytes at a time, must come out as lines that hold all the text exactly once and whose widths add up.
The tests check which lines cut a word: beside letters of several scripts, beside characters whose lines may end anywhere, beside a picture, and where the setter splits a run too long to be one word.
For a paragraph that continues, the tests check that its last line is balanced against the line before it and is not reported as the last line.
The tests check that every call stays within the bound on one call's work, including on text made to be awkward: one run of 5,000 letters with every letter wider than the line, 500 soft hyphens in a row, 700 line feeds, and a word that changes style at every other letter.

An end-to-end test (`tests/e2e/lines_tool.py`) compares `bn-lines` with a second implementation in Python that lays out the same paragraphs and shares none of its code.
The Python implementation splits each paragraph into the stretches that no line ends inside and the places between them, using a made-up language's hyphenation.
It finds the cost of the cheapest way to end the lines by trying, for every place, every place where a line ending there could have begun.
Over 480 paragraphs, the lines that `bn-lines` prints cost exactly that.
