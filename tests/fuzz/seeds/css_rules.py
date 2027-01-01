"""The seeds of the fuzz target css_rules (tests/fuzz/css_rules_fuzz.cpp).

Its input: byte 0 (how much memory there is, and the order of the sheets), then
sheets and a document, separated by zero bytes.

A document has a line for each call of a parser: `<name|attribute|value` opens
an element, `>` closes one, `"` begins a line of text, and `#` is a picture.
"""

from __future__ import annotations

from .registry import write


RULES_SHEET = rb"""body { margin: 0 5%; font-family: Georgia, "Times New Roman", serif }
h1, h2 { text-align: center; page-break-before: always; margin: 2em 0 1em; font-weight: bold }
p { text-indent: 1.5em; margin: 0 }
h2 + p, p.first, blockquote > p { text-indent: 0 }
p.first::first-letter, .drop::first-letter { float: left; font-size: 3em; line-height: 1 }
div.note p, div.note li > p { margin-left: 2em !important; font-size: 0.9em }
#end, p#end.first { text-align: right; margin-left: 0 }
.i { font-style: italic } .b.i { font-weight: bold } .I { text-decoration: underline }
section[epub|type~="dedication"] > p, [hidden], a[href^='#'] { text-align: center; display: none }
[lang|=en] i, [title$="s" i], [ *|type = "note" ] p { vertical-align: super }
hgroup > h2 + p + p, hgroup > h2 + p + p + p, tr + tr td, td + td { font-variant: small-caps }
ol > li + li > p, div div div > p, * + blockquote { margin-top: 1em; margin-top: 2em; padding: 1px 2px }
a > b c, a > b > c d { width: 50%; height: auto; width: 99999px }
"""


RULES_SECOND_SHEET = rb"""p { text-indent: 3em; text-align: left !important }
.first { text-indent: 2em; float: right }
h2 + p { line-height: 1.2 }
div.note p { margin-left: 3em !important }
* { break-inside: avoid }
"""


# A document's own rules, as the last sheet: names that come before and after
# the others in order, more selectors under existing names, and new nodes.
RULES_OWN_SHEET = rb"""p { float: right } a.b > p.a, zz + p.first { width: 2px } * { height: 1px }
i { font-family: A Face } div p + q, aa + aa + p { float: none } [k*=c i] > [k] + .first { width: 3px }
"""


# Attribute conditions in most of their forms, nearly all of them false, and an
# id required of an ancestor. Also an import, a declaration that the reader
# ignores, and an `!important` declaration before one of the same property that
# is not.
RULES_ASKING_SHEET = rb"""@import "more.css";
[title~='v w'] p, [title~=''] p, [title~=zz] i, [lang|=en-GB] i, [title*=zzz] p, [k^=''] p { width: 4px }
#start > i, #nope p, p#nope.first, div#nope > p { height: 4px }
[type] p, [TYPE=note] > p, li[type~=note] { text-indent: 5px }
q, p.first { color: red; width: 1px !important; width: 2px; height: 1px; height: 2px !important }
"""


# A document, with a line for each element that opens or closes.
RULES_DOCUMENT = b"""<html|xmlns:epub|http://www.idpf.org/2007/ops|lang|en-GB
<body|class|b i
<section|epub:type|frontmatter dedication
<p
>
<P|CLASS|first
>
>
<hgroup
<h2
>
<p
>
<p
>
<p
>
<p
>
>
<h2|title|Headings
>
<p|style|margin-top: 1em; text-indent: 4em; margin-left: 9em
>
<p|class|first  drop\tI|id|start
<i|class|i
>
<a|href|#end|hidden|
>
>
<div|class|note|title|NOTES|k|abc
<p|k|
>
<p|class|first
>
<ol
<li
<p
>
>
<li|epub:type|note
<p
>
>
>
<div
<div
<p
>
>
>
>
<blockquote
<p
>
>
<blockquote|o:type|note
<p|class|first
>
>
<table
<tr
<td
>
<td
>
>
<tr
<td
>
<td
>
>
>
<a
<b
<x
<b
<c
<y
<c
<d
>
>
>
>
>
>
>
>
<p|class|first|id|end|style|float: none !important; text-align: justify
>
<p|class|FIRST|id|END|O:TYPE|note
>
>
>
"""


# For the computed styles of elements: a sheet with every conversion of a value
# into an amount, and a document with every kind of element, the attributes that
# describe an element's appearance or its meaning, and an element that is not
# displayed but has content.
STYLES_SHEET = rb"""html { font-size: 110%; margin: 1em } body { margin: 0 5% 2em; padding: 1px; line-height: 1.4 }
h1 { font-size: 2.5rem; margin: 2em 0 1em; text-align: center; page-break-before: always; page-break-after: auto }
p { text-indent: 1.5em; margin: 0; text-align: justify; line-height: 120% } .first::first-letter { float: left;
  font-size: 3em; font-weight: bold; font-family: Georgia } .small { font-size: small } .big { font-size: 18px }
.rem { font-size: 1.2rem; margin-left: 2rem; line-height: 1.5rem } .px { line-height: 20px; margin: 10px 2.5% -1em 1in }
.sans { font-family: "Trade Gothic", sans-serif } .unset { font-family: initial; font-weight: initial;
  text-align: initial; line-height: normal; text-indent: initial; list-style: initial }
.b6 { font-weight: 600 } .b5 { font-weight: 500 } .er { font-weight: bolder } .u { text-decoration: underline }
.s { text-decoration: line-through } .nou { text-decoration: none } .up { vertical-align: super }
.down { vertical-align: -0.2em } .base { vertical-align: baseline } .caps { font-variant: small-caps }
.same { font-weight: inherit; font-style: inherit; font-size: inherit; text-align: inherit; text-indent: inherit;
  line-height: inherit; list-style-type: inherit; vertical-align: inherit; font-family: inherit; font-variant: inherit }
.own { margin: inherit; padding: inherit; width: inherit; height: inherit; float: inherit; display: inherit;
  break-before: inherit; break-after: inherit; break-inside: inherit }
.block { display: block } .inline { display: inline } .item { display: list-item } .gone { display: none }
.auto { margin: 0 auto; width: 75% } .left { float: left; height: 2em } .keep { break-after: avoid;
  break-inside: avoid; break-before: avoid } .none { list-style-type: none } .roman { list-style: upper-roman }
.huge { font-size: 99999em; margin: 99999em -99999px; line-height: 99999; text-indent: -99999% }
"""


STYLES_DOCUMENT = b"""<html|xml:lang|en-GB|lang|fr
<head
<title
>
>
<body
<h1|class|keep
<small
>
<big|class|same
>
>
<h2
>
<h3
>
<h4
>
<h5|class|rem
>
<h6|align|RIGHT
>
<p|class|first small
<i
<b
<sup
<em|class|base
>
>
>
>
<span|class|big up
<span|class|down
>
>
>
<div|class|px sans
<p|class|rem unset
<code|class|same
>
<kbd
>
>
<pre
<span
>
>
>
<p|class|b6 u
<span|class|b5
<span|class|er
<s
<u|class|nou
<ins
>
>
>
>
>
<sub|class|up block
>
>
<blockquote|align|center
<address
>
>
<ul
<li
<ul
<li
<ul|type|Square
<li|type|a
>
>
>
>
>
<li|class|none same
>
>
<ol|type|A|class|roman
<li
>
<li|type|x|class|unset
>
>
<menu
<li
>
>
<dl
<dt
>
<dd
>
>
<figure
>
<hr|align|center
>
<table|align|center
<caption|align|left
>
<tr|align|right
<th
>
<td|align|justify|class|auto
>
>
>
<center
<p|class|own
>
>
<div|class|gone
<p|class|block
<b
>
>
>
<p|hidden|
<i
>
>
<span|class|left item
>
<div|class|inline|dir|rtl
<p|dir|LTR
<span|dir|up
>
>
>
<p|lang|de
<span|xml:lang|de-CH|lang|it
>
<span|lang|
>
<span|lang|DE
>
<span|lang|a-tag-that-is-longer-than-a-tag-may-be
>
>
<p|class|huge
<p|class|huge
<p|class|huge
>
>
>
<math
<mi
>
>
<ruby
<rt
>
>
<unknown|style|font-size: 2em; margin: 1em; display: block; list-style: square
>
>
>
"""


# Every value that the style stack reads. A list item has each value, and so
# does an element inside the item, so that an inherited value has something to
# inherit. All of this is inside raised, italic, and underlined text. The seeds
# split it into three parts, each short enough for the engine to keep whole.
STYLES_WORDS = [
    (b"font-size", b"xx-small x-small small medium large x-large xx-large smaller larger initial inherit 0 12px 2rem"),
    (b"font-weight", b"normal bold bolder lighter 100 600 900 initial inherit"),
    (b"font-style", b"normal italic oblique initial inherit"),
    (b"font-variant", b"normal small-caps initial inherit"),
    (b"font-variant-numeric", b"normal oldstyle-nums tabular-nums initial inherit"),
    (b"text-decoration", b"none underline line-through overline initial inherit"),
    (b"vertical-align", b"baseline sub super top text-top middle bottom text-bottom 2px -2px 50% initial inherit"),
    (b"font-family", b"serif sans-serif monospace cursive Georgia initial inherit"),
    (b"text-align", b"left right center justify start end initial inherit"),
    (b"text-indent", b"0 1.5em -1em 5% 10px 1rem initial inherit"),
    (b"line-height", b"normal 1.2 1.2em 120% 20px 1.5rem 0 initial inherit"),
    (b"list-style-type", b"none disc circle square decimal decimal-leading-zero lower-alpha upper-alpha lower-roman "
     b"upper-roman lower-latin upper-latin initial inherit"),
    (b"display", b"block inline inline-block list-item none initial inherit"),
    (b"margin-left", b"0 auto 1em -1em 5% 10px 1rem initial inherit"),
    (b"padding-top", b"0 1em 5% 10px 1rem initial inherit"),
    (b"width", b"auto 0 10em 50% 100px initial inherit"),
    (b"height", b"auto 0 10em 50% 100px initial inherit"),
    (b"float", b"left right none initial inherit"),
    (b"break-before", b"auto always avoid left right page initial inherit"),
    (b"break-after", b"auto always avoid page initial inherit"),
    (b"break-inside", b"auto avoid initial inherit"),
    (b"white-space", b"normal nowrap pre pre-wrap pre-line break-spaces initial inherit"),
    (b"position", b"static relative absolute fixed sticky initial inherit"),
    (b"top", b"auto 0 -0.5em 2px 50% initial inherit"),
    (b"bottom", b"auto 0 -0.25em -2px 10% initial inherit"),
    (b"text-transform", b"none uppercase lowercase capitalize full-width initial inherit"),
    (b"letter-spacing", b"normal 0 0.12em -0.05em 2px 0.1rem 99em initial inherit"),
    (b"visibility", b"visible hidden collapse initial inherit"),
    (b"opacity", b"0 1 0.5 0% -1 0e2 initial inherit"),
]


def styles_words(part: int) -> tuple[bytes, bytes]:
    """Returns the sheet and the document for a third of those properties."""
    words = [(name, n, word) for name, all_words in STYLES_WORDS[part::3] for n, word in enumerate(all_words.split(b" "))]
    sheet = b"".join(b".%s-%d { %s: %s }\n" % (name, n, name, word) for name, n, word in words)
    document = (b"<html|lang|en\n<body\n<ol|type|a\n<sup\n<i\n<u|dir|rtl\n" +
                b"".join(b"<li|class|%s-%d\n<b|class|%s-%d\n>\n>\n" % (name, n, name, n) for name, n, _ in words) +
                b">\n" * 6)
    return sheet, document


# Elements nested deeper than the style stack keeps, each with its own language.
# One far inside is not displayed, and has content.
STYLES_DEEP_DOCUMENT = (b"".join(b"<div|lang|l%d|class|%s\n" % (n, b"gone" if n == 36 else b"big") for n in range(40)) +
                        b"<p\n>\n" + b">\n" * 40)


# The cells of a document's tables: with spans, in rows inside and outside a
# group, outside any row, with a span that is not a number, inside another cell,
# in a table in a cell, in tables nested deeper than the code follows, and with
# a rowspan beyond the last column.
TABLES_DOCUMENT = (
    b"<body\n<table\n<td\n\"outside a row\n>\n<thead\n<tr\n<th|colspan|2\n\"two wide\n>\n"
    b"<th|rowspan|3\n\"three high\n>\n>\n>\n<tbody\n<tr\n<td|rowspan|2\n\"two high\n>\n<td\n\"beside\n>\n>\n"
    b"<tr\n<td|rowspan|x|colspan|300\n\"no number\n<td\n\"in a cell\n>\n>\n>\n>\n"
    b"<tr\n<td\n<table\n<tr\n<td\n\"inner\n>\n>\n>\n\"after the inner\n>\n>\n>\n" +
    b"<table\n<tr\n<td\n\"deep\n" * 6 + b">\n>\n>\n" * 6 +
    b"<table\n<tr\n<td|colspan|64\n\"wide\n>\n<td|rowspan|2\n\"past\n>\n>\n<tr\n<td\n\"below\n>\n>\n>\n>\n")


# A document's blocks: text directly inside an element and beside blocks, white
# space alone, line breaks, rules, pictures, headings, lists with their numbers,
# a table's cells, quotations, adjoining margins and content that separates
# them, page breaks, a first letter's style, and text that begins with a float.
BLOCKS_SHEET = rb"""body { margin: 0 5%; line-height: 1.4 } h1 { margin: 2em 0 1em; page-break-before: always }
h2 { page-break-after: avoid } h3 { break-after: always } p { margin: 0; text-indent: 1.5em }
p.first { text-indent: 0; margin-top: 1em } p.first::first-letter { float: left; font-size: 3em; font-weight: bold }
div.first::first-letter { font-variant: small-caps } .drop { float: left; font-size: 3em }
.verse span { display: block; margin-left: 2em } .note { margin: 1em 2em; padding: 0.5em 1em 7px; font-size: 0.9em }
.spacer { height: 2em; margin: 1em 0 } .pull { margin: -0.5em 0 1em -2em } .centre { width: 60%; margin: 2em auto }
.side { float: right; width: 30% } .keep { break-inside: avoid } .gone { display: none } .inl { display: inline }
blockquote { margin: 1em 40px 20px } ol.roman { list-style-type: upper-roman } .item { display: list-item }
td, th { padding: 2px 4px } hr { margin: 1em 25%; height: 1px } .mixed { margin: 4% 0 19px } br.b { display: block }
"""


BLOCKS_DOCUMENT = b"""<html|xml:lang|en
<body
"\r\x0c\t 
<h1
"The first
<i
"heading
>
>
<p|class|first
"It began,
<b
" slowly
>
"\t
<br
>
"a line of its own.
>
<p
<span|class|drop
"T
>
"he letter is dropped.
<span|class|drop
"Not this.
>
>
<p
<b
<span|class|drop
<span|class|drop
#
>
"A
>
>
"picture and a letter.
>
<div
"Text straight in a division.
<p
"Then a paragraph.
>
"And text after it.
<div
>
"And more.
>
<div|class|verse
<p
<span
"A line of verse,
>
"
<span
"and another.
>
>
>
<div|class|note
<p
"A note.
>
<p|class|pull
"Pulled.
>
>
<div|class|spacer
>
<div|class|spacer
<span
"
>
>
<div|class|spacer
<div|style|height: 3px
>
>
<p|class|centre
"Centred.
>
<div|class|side
<p|class|mixed
"To the side.
>
>
<h2
"Kept with what follows
>
<p|class|keep
"Together.
>
<h3
"A page ends
>
<blockquote
<p
"Quoted.
>
<blockquote
"In a quotation.
>
"And after.
>
<ul
<li
"One
>
<li
<p
"Two
>
<p
"Two again
>
>
<li
<ul
<li
"Inside
>
>
"Three
>
<li
<h3
"A heading in an item
>
>
<li
<hr
>
"After a rule.
>
<li|class|gone
"Gone
>
>
<ol|start|5|class|roman
<li
"Five
>
<li|value|9
"Nine
>
<li|value|x
"Ten
>
<ol|start|-2
<li
"Minus two
>
>
>
<ol|start|999999999
<li
>
<li|value|+12
"Twelve
>
>
<p|class|item|value|4
"An item by its display
>
<li
"An item in no list
>
<table
<caption
"A table
>
<tr
<th
"Head
>
<td
"Cell
<p
"and a paragraph
>
>
<td|class|inl
"In line
>
<td
>
>
>
<hr
>
<hr|class|gone
>
<pre
"  kept
"    as written
>
<p
<br
>
"After an empty line.
<br|class|gone
>
<br|class|b
>
<BR
>
>
<p
#
"A picture in a line.
>
<div|class|gone
"Nothing
<p
#
<br
>
>
>
<div|class|first
<div|class|first
>
"The inner one closed.
>
<div|class|first
<hr
>
"After a rule.
>
<i
"Text in no block of its own.
>
<H5
"Capitals
>
<h6|class|inl
"In line
>
>
>
"After everything.
"""


# The same constructs inside more open elements, so that blocks open and close
# too deep for the style stack to keep.
BLOCKS_DEEP_DOCUMENT = (b"".join(b"<div|class|%s\n\"at %d\n" % (b"note" if n % 3 else b"spacer", n) for n in range(8)) +
                        b"<p|class|first\n\"text\n<br\n>\n>\n<hr\n>\n<ol\n<li\n\"item\n>\n>\n" + b">\n\"after\n" * 8)


def make() -> None:

    def seed(name: str, choices: int, *parts: bytes) -> None:
        write("css_rules", name, bytes([choices]) + b"\0".join(parts))

    # The two low bits select the table's memory, the next two the cascade's,
    # and the next two the order of the sheets.
    seed("two-sheets-and-a-document", 0, RULES_SHEET, RULES_SECOND_SHEET, RULES_DOCUMENT)
    seed("the-sheets-the-other-way", 1 << 4, RULES_SHEET, RULES_SECOND_SHEET, RULES_DOCUMENT)
    seed("a-sheet-given-twice", 2 << 4, RULES_SHEET, RULES_SECOND_SHEET, RULES_DOCUMENT)
    seed("a-sheet-left-out", 3 << 4, RULES_SHEET, RULES_SECOND_SHEET, RULES_DOCUMENT)
    seed("a-documents-own-rules-last", 0, RULES_SHEET, RULES_SECOND_SHEET, RULES_OWN_SHEET, RULES_DOCUMENT)
    seed("a-table-with-room-for-part", 1, RULES_SHEET, RULES_SECOND_SHEET, RULES_OWN_SHEET, RULES_DOCUMENT)
    seed("a-table-with-room-for-little", 2, RULES_SECOND_SHEET, RULES_OWN_SHEET, RULES_DOCUMENT)
    seed("a-table-with-room-for-next-to-nothing", 3, RULES_SECOND_SHEET, RULES_DOCUMENT)
    seed("room-for-a-few-open-elements", 1 << 2, RULES_SHEET, RULES_SECOND_SHEET, RULES_DOCUMENT)
    seed("room-for-one-open-element", 2 << 2, RULES_SHEET, RULES_OWN_SHEET, RULES_DOCUMENT)
    seed("room-for-no-open-element", 3 << 2, RULES_SHEET, RULES_OWN_SHEET, RULES_DOCUMENT)
    seed("more-nodes-than-a-table-takes", 0,
         b"".join(b"a%d p { margin-top: %dpx }\n" % (n, n) for n in range(256)) + b"one-more p, q { float: left }\n",
         b"a7 i, a8 > i { width: 1px }", b"<a254\n<a8\n<p\n>\n<i\n>\n<q\n>\n>\n>\n")
    seed("more-classes-than-are-looked-at", 0, b".c0 { float: left } .c15 { width: 1px } .late { height: 1px }",
         b"<p|class|" + b" ".join(b"c%d" % n for n in range(16)) + b" late\n>\n<p|class|late c0 c0\n")
    seed("what-is-asked-and-is-not-so", 0, RULES_SHEET, RULES_ASKING_SHEET, RULES_DOCUMENT)
    # Long values that match a rule's condition except for the last byte,
    # wherever the search starts, and attributes whose names differ only in
    # their prefixes.
    asked = b"a" * 111 + b"b"
    long = b"a" * 900
    seed("long-values-that-nearly-hold-what-is-asked", 0,
         b"".join(test * 8 + b" { float: left }\n" for test in (b"[*|t*=%s i]" % asked, b"[*|t*=%s]" % asked)),
         b"<p|t|%sc|u:t|%sc|v:t|%sb\n" % (long, long, long))
    seed("long-words-that-nearly-are-what-is-asked", 0,
         b"".join(b"[*|t%s=%s i] { margin: 1px }\n" % (test, asked) for test in (b"", b"~", b"|", b"^", b"$", b"*")),
         b"<p|t|%s|u:t|%s-c\n>\n<p|t|%s\n" % (b" ".join([b"a" * 111 + b"c"] * 8), asked, b" ".join([b"a" * 60] * 14)))
    # An element whose attributes need more tests than the cascade makes. There
    # are rules for the element itself, for elements inside it, and for elements
    # after it. Most search the long attributes for short values, and a few test
    # no attribute.
    searches = b"[*|t*=aab]" * 7
    few = b"[*|t]{float:left}p{width:1px}[*|t] q{height:1px}p q{float:right}p+i{width:2px}\n"
    many = b"<p|t|%s|u:t|%sb\n<q\n>\n>\n<i|t|aab\n>\n" % (b"a" * 2200, b"a" * 2200)
    seed("more-tests-of-an-element-than-are-made", 0,
         few + b"".join(searches + b"[t^=%s]{margin-top:1px}\n" % (b"a" * (n + 1)) for n in range(32)), many)
    seed("more-tests-of-what-an-element-is-to-others-than-are-made", 0,
         few + b"".join(searches + b"[t^=%s] q{margin-top:1px}\n" % (b"a" * (n + 1)) for n in range(32)), many)
    # Items nested directly in items, deeper than the markers that a block
    # keeps, and from right to left. Also empty items, one of which has a rule
    # and one no marker, places where a line may end, and the options of a
    # `select`.
    seed("nested-and-empty-items", 0, b"ul { padding-left: 2em } li { margin-left: 3px } .n { list-style-type: none }",
         b"<ol\n<li\n<ul\n<li\n<ol\n<li\n<ul\n<li\n<ol\n<li\n\"five deep\n>\n>\n>\n>\n>\n>\n>\n>\n>\n>\n"
         b"<div|dir|rtl\n<ul\n<li\n<ol\n<li\n\"right to left\n>\n>\n>\n>\n>\n"
         b"<ul\n<li\n>\n<li\n\" \n<span\n>\n>\n<li\n<hr\n>\n>\n<hr|style|display: list-item\n>\n<li|class|n\n>\n"
         b"<li\n<ul\n<li\n>\n>\n>\n>\n"
         b"<p\n\"a long\n<wbr\n>\n\"word\n<select\n<option\n\"one\n>\n<optgroup\n<option\n\"two\n>\n>\n>\n>\n")
    # Text, pictures, rules, items, cells, and drawings that a book hides,
    # visible content inside them, and blocks of text with a size of zero.
    seed("what-is-hidden", 0,
         b".h{visibility:hidden}.v{visibility:visible}.o{opacity:0}.z{font-size:0}.p{font-size:9px}.d{float:left}",
         b"<p|class|h\n\"one\n<b|class|v\n\"two\n<br\n>\n>\n<br\n>\n<wbr\n>\n#\n>\n<br|class|h\n>\n"
         b"<div|class|o\n<p|class|v\n\"three\n#\n>\n<hr\n>\n>\n<hr|class|h\n>\n<q|class|h\n<q|class|v\n\"four\n>\n>\n"
         b"<ol\n<li|class|h\n\"five\n>\n<li|class|h\n>\n<li\n<i|class|o\n\"six\n>\n>\n"
         b"<li|class|h\n<ul\n<li|class|v\n\"seven\n>\n>\n>\n>\n"
         b"<table\n<tr\n<td|class|h\n\"eight\n>\n<td\n\"nine\n>\n>\n>\n"
         b"<div|class|z\n\"ten\n#\n<p\n\"eleven\n<b|class|p\n\"twelve\n>\n>\n<p|class|p\n\"thirteen\n>\n>\n"
         b"<svg|class|h\n\"fourteen\n>\n<svg\n#\n<text|class|o\n\"fifteen\n<br\n>\n<hr\n>\n>\n>\n"
         b"<svg|class|h\n<text|class|v\n\"sixteen\n>\n>\n<p\n<b|class|d h\n\"S\n>\n<b|class|d\n\"eventeen\n>\n>\n")
    # A selector part of a higher kind outranks any number of a lower kind:
    # a class outranks eight element names, and an id outranks every class
    # that a selector can have.
    seed("one-of-a-higher-kind-over-many-of-a-lower", 0,
         b".a { float: left } a a a a a a a p { float: right } #x { width: 1px } "
         b"p.a.a.a.a.a.a.a.a.a.a.a.a[b][b][b][b][b][b][b]:link:link:link { width: 2px; height: 2px }",
         b"<a\n" * 7 + b"<p|class|a|id|x|b||href|\n")
    # A table of 40 bytes, and things that do not fit in it: a name, a list of
    # families, a rule's declarations, and the later selectors of a rule.
    small = b"<p|class|first\n<q\n>\n>\n"
    seed("no-room-for-a-name", 3, b"p { float: left } a-name-that-is-too-long-for-the-table { float: right }", small)
    seed("no-room-for-an-id", 3, b"p { float: left } #an-id-that-is-too-long-for-the-table { float: right }", small)
    # A table of 300 bytes that the first rules fill to the last byte, which
    # leaves no room to begin the next rule.
    seed("no-room-to-begin-a-rule", 2, b"p{float:left}" * 9 + b"p{width:1px}" * 6 + b"p{height:1px}q{float:left}", small)
    seed("no-room-for-a-list-of-families", 3,
         b"p { font-family: A Family With A Long Name, Another Of Them, serif } q { float: left }", small)
    seed("no-room-for-what-a-rule-sets", 3,
         b"p { margin: 1px 2px 3px 4px; padding: 1px 2px 3px 4px; width: 99999px; height: 99999px } q { float: left }",
         small)
    seed("no-room-for-the-later-selectors-of-a-rule", 3, b"p, q, r, s, t, u, v, w { float: left } q { width: 1px }",
         b"q { float: right }", small)
    # The style stack. The two high bits select how many open elements it keeps.
    seed("what-each-element-comes-to", 0, STYLES_SHEET, STYLES_DOCUMENT)
    seed("what-each-element-comes-to-with-three-kept", 1 << 6, STYLES_SHEET, STYLES_DOCUMENT)
    seed("what-each-element-comes-to-with-one-kept", 2 << 6, STYLES_SHEET, STYLES_DOCUMENT)
    seed("what-each-element-comes-to-with-none-kept", 3 << 6, STYLES_SHEET, STYLES_DOCUMENT)
    seed("what-each-element-comes-to-with-no-sheet", 0, STYLES_DOCUMENT)
    seed("elements-deeper-than-are-kept-and-more-languages", 0, STYLES_SHEET, STYLES_DEEP_DOCUMENT)
    seed("elements-deeper-than-three-kept", 1 << 6, STYLES_SHEET, STYLES_DEEP_DOCUMENT)
    for part, kept in enumerate((0, 0, 2 << 6)):
        seed(f"the-words-the-stack-of-styles-reads-{part + 1}-of-3", kept, *styles_words(part))
    # Text that `position: relative` moves up and down, as normalize.css moves
    # `sup` and `sub`: inside text that moves the other way, and in a block that
    # moves.
    seed("text-moved-up-and-down", 0,
         b"sub, sup { vertical-align: baseline; position: relative } sup { top: -0.5em } sub { bottom: -0.25em }\n"
         b".u { position: relative; top: -2px } .d { position: relative; bottom: -10%; top: 0.2em }\n"
         b".i { position: inherit; top: inherit }",
         b"<p\n<sup\n\"2\n>\n<sub\n\"2\n>\n<span|class|u\n<span|class|d\n<i|class|d\n\"down\n>\n>\n>\n"
         b"<sub|class|u\n>\n<sup|class|d i\n>\n>\n<p|class|u\n<span|class|u\n>\n>\n")
    # The blocks of a document. DocumentBlocks keeps as many open elements as
    # the style stack does.
    seed("the-blocks-of-a-document", 0, BLOCKS_SHEET, BLOCKS_DOCUMENT)
    seed("the-blocks-of-a-document-with-three-kept", 1 << 6, BLOCKS_SHEET, BLOCKS_DOCUMENT)
    seed("the-blocks-of-a-document-with-none-kept", 3 << 6, BLOCKS_SHEET, BLOCKS_DOCUMENT)
    seed("the-blocks-of-a-document-with-no-sheet", 0, BLOCKS_DOCUMENT)
    seed("blocks-deeper-than-three-kept", 1 << 6, BLOCKS_SHEET, BLOCKS_DEEP_DOCUMENT)
    seed("blocks-deeper-than-one-kept", 2 << 6, BLOCKS_SHEET, BLOCKS_DEEP_DOCUMENT)
    seed("the-cells-of-tables", 0, BLOCKS_SHEET, TABLES_DOCUMENT)
    seed("the-cells-of-tables-with-three-kept", 1 << 6, BLOCKS_SHEET, TABLES_DOCUMENT)
    # Quotations, and the text that rules for `::before` and `::after` generate.
    # With one element kept, the document is nested deeper than the style stack
    # keeps.
    quoting = (b"q::before { content: no-open-quote } .o::before { content: open-quote } .c::after { content: close-quote }"
               b"\n.n { quotes: none } .a { quotes: auto } .e q::before, .e q::after { content: none } "
               b".both, .both::after { content: close-quote; float: left }\n")
    quotations = (b"<p\n<q\n\"a\n<q|class|o\n<span|class|n\n<q\n\"b\n>\n<i|class|a\n<q\n>\n>\n>\n>\n>\n>\n"
                  b"<p|class|e\n<q\n>\n<q|class|c|hidden|\n>\n>\n<div|class|both\n<q|class|o c\n#\n>\n>\n"
                  b"<q\n<b|hidden|\n<q\n>\n>\n>\n")
    seed("quotations", 0, quoting, quotations)
    seed("quotations-with-one-kept", 2 << 6, quoting, quotations)
    # Elements that come first in their parents, and ones that do not.
    seed("the-first-in-its-parent", 0,
         b"p:first-child { text-indent: 0 } p { text-indent: 1em } .a > :first-child + p { float: left }\n"
         b"tr:first-child td:first-child, :first-child p.b:first-child { width: 1px } :first-child { height: 1px }",
         b"<div|class|a\n\"text\n<p\n<i\n>\n<i\n>\n>\n<p\n<p|class|b\n>\n>\n<p\n>\n>\n<table\n<tr\n<td\n>\n<td\n>\n>\n"
         b"<tr\n<td\n>\n>\n>\n")
    # Blocks that elements around, before, and after them keep with other
    # blocks, and blocks inside elements that their margins center. With one
    # element kept, most of those elements are too deep to be kept.
    keeping = (b".w { page-break-after: avoid } .j { page-break-before: avoid } .t { page-break-inside: avoid }\n"
               b".m { width: 60%; margin: 0 auto; padding: 0 1em } .l { display: block } .e { height: 50%; margin: 1em 0 }\n")
    kept = (b"<body\n<h2\n<span|class|l\n\"One\n>\n<span|class|l\n\"Two\n>\n>\n<p\n\"Three\n>\n<div|class|w\n<p\n\"Four\n>\n>\n"
            b"<div|class|e\n>\n<p\n\"Five\n>\n<div|class|j\n<div\n<p\n\"Six\n>\n>\n<p\n\"Seven\n>\n>\n<div|class|t\n\"Eight\n<p\n"
            b"\"Nine\n>\n<ul\n<li\n\"Ten\n>\n>\n<hr\n>\n>\n<div|class|w\n>\n<div|class|j\n>\n<p\n\"Eleven\n>\n<div|class|m\n\"Twelve\n"
            b"<p\n\"In it\n>\n<div|class|m t\n<p\n\"In both\n>\n>\n<table\n<tr\n<td\n<p\n\"In a cell\n>\n>\n>\n>\n>\n>\n")
    seed("blocks-kept-with-others", 0, keeping, kept)
    seed("blocks-kept-with-others-with-three-kept", 1 << 6, keeping, kept)
    seed("blocks-kept-with-others-with-one-kept", 2 << 6, keeping, kept)
    # Reversed lists, whose items DocumentBlocks numbers in a second walk: with
    # and without a start, with an item that has its own value, with a nested
    # list and a hidden item, and more lists than DocumentBlocks counts.
    reversed_lists = (b"<body\n<ol|reversed|\n<li\n\"Three\n>\n<li|value|7\n\"Seven\n>\n<li\n\"Six\n<ol\n<li\n\"Own\n>\n"
                      b">\n>\n<li|style|display: none\n>\n>\n<ol|start|2|reversed|reversed\n<li\n\"Two\n>\n<li\n\"One\n>\n"
                      b">\n" + b"<ol|reversed|\n<li\n\"Two\n>\n<li\n\"One\n>\n>\n" * 16 + b">\n")
    seed("reversed-lists", 0, BLOCKS_SHEET, reversed_lists)
    seed("reversed-lists-with-three-kept", 1 << 6, BLOCKS_SHEET, reversed_lists)
    # Drawings, of which the document shows only the pictures: one with text and
    # a picture in a paragraph, one with only shapes, one with a line end and a
    # rule, a hidden one, and a cover's wrapper with a drawing inside it.
    drawings = (b"<body\n<p\n\"one \n<svg\n<desc\n\"What it shows\n>\n<text\n\"A \n<tspan\n\"label\n>\n>\n<g\n<image\n#\n"
                b">\n>\n>\n\" two\n>\n<div\n<svg:svg\n<svg:path|d|M 0 0\n>\n>\n>\n<p\n\"three \n<SVG\n\"with\n<br\n>\n"
                b"<hr\n>\n>\n\" four\n>\n<svg|style|display: none\n<text\n\"Hidden\n>\n>\n<svg\n\" \n<svg\n<image\n#\n"
                b">\n>\n\" \n>\n>\n")
    seed("drawings", 0, BLOCKS_SHEET, drawings)
    seed("drawings-with-three-kept", 1 << 6, BLOCKS_SHEET, drawings)
    # Notes: a footnote with a rule, endnotes in a list of notes, a note by each
    # of its roles, a note that begins with a line end, a `br` that is a note, a
    # `type` with another prefix, and attributes that do not mark a note, such as
    # the `type` value `note`. With three elements kept, the endnote is deeper
    # than DocumentBlocks keeps.
    notes = (b"<body\n<p\n\"A reference\n<a|epub:type|noteref|href|#n1\n\"1\n>\n>\n<aside|epub:type|footnote|id|n1\n"
             b"<p\n\"One\n>\n<p\n\"Two\n>\n<hr\n>\n>\n<section|epub:type|endnotes\n<h2\n\"Notes\n>\n<ol\n"
             b"<li|epub:type|endnote footnote\n<p\n\"Three\n>\n>\n>\n>\n<div|role|doc-footnote\n<br\n>\n\"Four\n>\n"
             b"<div|role|doc-endnote\n\"By the other role\n>\n<div\n<br|epub:type|footnote\n>\n\"After a note's br\n>\n"
             b"<div|x:type| rearnote\t\n\"Five\n>\n<p\n\"Text \n<span|epub:type|note\n\"inside\n>\n>\n"
             b"<div|epub:type|Footnote noteref|role|note doc-endnotes\n\"Not a note\n>\n<ol|type|note\n<li\n"
             b"\"Nor this\n>\n>\n>\n")
    seed("notes", 0, BLOCKS_SHEET, notes)
    seed("notes-with-three-kept", 1 << 6, BLOCKS_SHEET, notes)
    seed("a-document-and-no-sheet", 0, RULES_DOCUMENT)
    seed("a-sheet-and-no-document", 0, RULES_SHEET, b"")
    seed("nothing", 0)
