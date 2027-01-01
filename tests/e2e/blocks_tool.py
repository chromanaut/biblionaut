#!/usr/bin/env python3
"""End-to-end test of bn-css cascade --blocks, which prints the blocks of a
document (epub/document_blocks.h).

The test compares the tool, line for line, with a second implementation in
Python. DocumentBlocks keeps a little about each open element as it reads, while
reference/blocks.py keeps the whole document and searches it. The documents are
one written to exercise every rule, and random ones with random style sheets.

usage: blocks_tool.py BN_CSS WORK_DIR
"""

from __future__ import annotations

import random
import shutil
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.dont_write_bytecode = True  # Or Python leaves compiled copies of the tests' scripts beside them.

import styles_tool  # noqa: E402
from reference.blocks import MOST_COUNTED_LISTS, blocks_lines  # noqa: E402
from reference.css import checksum, known_families  # noqa: E402
from support import Failure, expect  # noqa: E402

# ---- The documents and the style sheet.

SHEET = b"""body { margin: 0 5%; font-family: Georgia, serif; line-height: 1.4 }
h1 { margin: 2em 0 1em; text-align: center; page-break-before: always }
h2 { page-break-after: avoid; margin: 1.5em 0 0.5em } h3 { break-after: always }
p { margin: 0; text-indent: 1.5em } p.first { text-indent: 0; margin-top: 1em }
p.first::first-letter { float: left; font-size: 3em; font-weight: bold }
.drop { float: left; font-size: 3em } .verse span { display: block; margin-left: 2em; text-indent: -1em }
.note { margin: 1em 2em; padding: 0.5em 1em; font-size: 0.9em } .spacer { height: 2em; margin: 1em 0 }
.pull { margin: -0.5em 0 1em } .centre { width: 60%; margin: 2em auto } .side { float: right; width: 30% }
.keep { break-inside: avoid } .gone { display: none } .break { page-break-after: always }
blockquote { margin: 1em 40px; font-style: italic } blockquote p { margin: 0.5em 0 }
ol.roman { list-style-type: upper-roman } li.plain { list-style-type: none } .item { display: list-item }
td, th { padding: 2px 4px } hr { margin: 1em 25%; height: 1px } .big { font-size: 150% }
ol.nest { padding-left: 1em } .nest li { margin-left: 3px; padding-right: 2px }
.rtl { text-align: right } pre { margin: 1em 0 1em 2em } .inl { display: inline } .pad { padding: 1em 0 }
.with { page-break-after: avoid } .join { page-break-before: avoid } .line { display: block } .hollow { height: 40%; margin: 1em 0 }
.unseen { visibility: hidden } .seen { visibility: visible } .clear { opacity: 0 } .small0 { font-size: 0 } .px { font-size: 16px }
.middle { width: 70%; margin: 0 auto; padding: 0 1em } .ems { width: 20em; margin: 0 auto } li:first-child { font-weight: bold }
"""

DOCUMENT = b"""<html xmlns="http://www.w3.org/1999/xhtml" xml:lang="en"><head><title>A title</title></head><body>
<h1>The first <i>heading</i></h1>
<p class="first">It began, as these things do, <b>slowly</b>. And then<br/>a line of its own.</p>
<p>A second paragraph, <span class="big">louder <i>here</i></span> and <span xml:lang="fr">en fran&#231;ais</span>.</p>
<p><span class="drop">T</span>he letter is dropped by a floated element. <span class="drop">Not</span> this one.</p>
<p><b><span class="drop">&#8220;A</span></b> floated element inside another, at a paragraph's start.</p>
<div>Text straight in a division. <p>Then a paragraph.</p> And text after it. <div></div> And more.</div>
<div class="verse"><p><span>A line of verse,</span> <span>and another,</span><span>and a third.</span></p></div>
<div class="note"><p>A note.</p><p>Its second paragraph.</p></div>
<div class="spacer"></div><div class="spacer"><span> </span></div><div class="spacer">Not empty.</div>
<p class="pull">Pulled up.</p><div class="pad"><p class="pull">After padding.</p></div>
<p class="centre">Centred by its margins.</p><div class="side"><p>Floated to the side.</p></div>
<h2>A heading kept with what follows</h2><p class="keep">Kept together.</p>
<h4><span class="line">A heading</span><span class="line">of two lines</span></h4><p>Kept with them.</p>
<div class="with"><h1>One</h1><p>and two</p></div><p>are kept with this.</p><div class="join"><div><p>As is this.</p></div>
<p>But not this.</p></div><div class="with"><p>An empty element</p></div><div></div><p>parts nothing.</p><div class="with"></div>
<p>Nor does it keep.</p><div class="keep">All <p>of</p><ul><li>this</li><li>is</li></ul><hr/><div><p>together,</p></div></div>
<p>and this is not.</p><h2>Kept by</h2><p class="join">both sides once.</p><h2><p class="with">A heading in a heading</p></h2>
<p>is kept.</p><div class="with"><div class="break"><p>A page ends</p></div></div><p>between these.</p><div class="middle">Beside
<p>and in</p><div class="note"><p>a centered</p></div><div class="middle"><p>element,</p><div class="ems"><p>and one in ems,</p>
</div></div><table><tr><td><p>or a table.</p></td></tr></table></div><table class="middle"><tr><td>Centered</td></tr></table>
<div class="hollow"></div><p>No height above this.</p><h3>After this a page ends</h3><p>On a new page.</p><div class="break"><p>One.</p></div><div><div><p>Two.</p></div></div>
<blockquote><p>Quoted.</p><blockquote><p>Quoted in a quotation.</p></blockquote>And after.</blockquote>
<ul><li>One</li><li><p>Two</p><p>Two again</p></li><li><ul><li>Inside, first</li></ul>Three, after its list</li>
<li><h3>A heading in an item</h3><p>And its text.</p></li><li><hr/>After a rule.</li><li class="gone">Gone</li></ul>
<ol start="5" class="roman"><li>Five</li><li value="9">Nine</li><li>Ten</li><li class="plain">Plain</li>
<li value="x">Twelve</li><ol><li>One of its own</li></ol></ol>
<ol start="-2"><li>Minus two</li><li>Minus one</li></ol><ol start="1000000000"><li>One</li></ol>
<ol reversed="reversed"><li>Three</li><li value="9">Nine</li><li><ol reversed=""><li>One of its own</li></ol></li></ol>
<ol start="1" reversed=""><li>One</li><li>Zero</li></ol><ul reversed=""><li>Not reversed</li></ul>
<p class="item">An item by its display</p><li>An item in no list</li><li value="7">With a value</li>
<ul><li></li><li> <span></span> </li><li class="plain"></li><li><hr/></li><hr class="item"/><li><svg><text>x</text></svg></li></ul>
<ol class="nest"><li><ul><li><ol><li><ul><li><ol><li>Five deep</li></ol></li></ul></li></ol></li></ul></li></ol>
<div dir="rtl"><ol class="nest"><li><ul><li>Right to left, nested</li></ul></li></ol></div>
<ul><li class="plain"><ul><li>Outer none</li></ul></li><li><ul><li class="plain">Inner none</li></ul></li>
<li><ul><li/></ul></li></ul>
<table><caption>A table</caption><tr><th>Head</th><td>Cell <p>and a paragraph</p> and more</td></tr>
<tr><td><ul><li>An item in a cell</li></ul></td><td></td><td class="inl">In line</td></tr></table>
<table><td>Outside a row</td><thead><tr><th colspan="2">Two wide</th><th rowspan="3">Three high</th></tr></thead>
<tbody><tr><td rowspan="2">Two high</td><td>Beside</td><td>After</td></tr><tr><TD>Under beside</TD><td>Last</td></tr>
<tr><td rowspan="x">Bad</td><td colspan="0">Nothing</td><td rowspan="300" colspan="+2">Held at 255</td></tr></tbody>
<tbody><tr><td>A new group</td><td>ends the spans</td></tr></tbody>
<tr><td><table><tr><td>Inner</td></tr></table>After the inner table</td><td>Outer again</td></tr>
<tr><td>A cell <td>in a cell</td> is part of it</td></tr></table>
<table><tr><td>Depth 1<table><tr><td>Depth 2<table><tr><td>Depth 3<table><tr><td>Depth 4<table><tr><td>Depth 5</td></tr></table></td></tr></table></td></tr></table></td></tr></table></td></tr></table>
<table><tr><td colspan="64">Wide</td><td rowspan="2">Past the columns</td></tr><tr><td>Below</td></tr></table>
<hr/><hr class="gone"/><p>After the rules.</p>
<pre>  kept
    as written
</pre><p><br/>After an empty line.</p><p>One<br/><br/>Two</p><div><br/></div>
<p>A picture <img src="a.png" alt=""/> in a line.</p><div><img src="b.png" alt=""/></div>
<p><span class="drop"><img src="c.png" alt=""/></span>A picture as the first letter.</p>
<p>Of SVG <svg><image href="d.png"/></svg> in a line.</p><div><svg:image/></div><div><IMAGE/></div>
<p>A drawing <svg><desc>What it shows</desc><text x="1">A label <tspan>and more</tspan></text><g><image href="f.png"/>
</g></svg> and after it.</p><div><svg:svg><svg:path d="M 0 0 L 1 1"/></svg:svg></div>
<p>Another <SVG>with <br/>a line end and <hr/> a rule</SVG> in it.</p><svg class="gone"><text>Hidden</text></svg>
<div><svg> <svg><image href="g.png"/></svg> </svg></div>
<p><h:img src="e.png"/>No picture, with a prefix.</p>
<p class="rtl" dir="rtl">Right to left.</p><p align="center">Centred by its attribute.</p>
<p>   </p><p> <span> </span> </p><p class="gone">Nothing <b>here</b></p><p hidden="">Nor here</p>
<p>Before <span class="gone">hidden <br/></span>after.</p><div class="first">A division with a first letter.</div>
<div class="first"><div class="first"></div>The inner one closed.</div><p class="first"><b>B</b>old first.</p>
<section><p>In a section.</p></section><i>Text in no block of its own.</i> <b>More of it.</b>
<p>A reference<a epub:type="noteref" href="#n1">1</a>.</p><aside epub:type="footnote" id="n1"><p>A note.</p><p>Its
second paragraph.</p><hr/></aside><section epub:type="endnotes"><h2>Notes</h2><ol><li epub:type="endnote footnote">
<p>An endnote.</p></li></ol></section><div role="doc-footnote">A note by its role, <br/>with a line end.</div>
<p>Text <span epub:type="footnote">inside a paragraph</span> is no note's own block.</p><span epub:type="rearnote">A
note in no block of its own.</span><div x:type=" endnote	">By another prefix.</div><div epub:type="note">A callout, no note.</div><div epub:type="Footnote noteref"
role="note doc-endnotes">Not a note.</div><ol type="note"><li>Nor this.</li></ol><div role="doc-endnote"><p
class="gone">Hidden.</p></div>
<p class="unseen">Hidden</p><p>Before <i class="unseen">hidden<br/></i> after <b class="clear">clear<wbr/></b>.</p>
<div class="unseen note">Not shown <p class="seen">but this</p> nor <br/> this <img src="h.png" alt=""/><hr/><p>or <i class="seen">this
</i> is.</p></div><div class="clear"><p class="seen">Nothing of this.</p><hr class="seen"/><img src="h.png" alt=""/></div>
<ol><li>One</li><li class="unseen">Two</li><li class="unseen"/><li class="small0">Four <b class="px">b</b></li><li><i class="unseen">Five</i></li>
<li class="unseen"><ul><li class="seen">Six</li></ul></li><li><ul><li class="clear">x</li></ul></li><li><hr class="unseen"/></li></ol>
<table><tr><td class="unseen">Hidden</td><td>Second</td></tr><tr class="clear"><td>Clear</td></tr><tr><td>Third</td></tr></table>
<div class="small0">No size<p>nor this</p><p class="px">but this</p><img src="i.png" alt=""/><span class="px">and <i>this</i></span>
<hr/></div><p class="unseen break">A page ends.</p><p class="first"><span class="unseen drop">H</span>idden first.</p>
<div><svg class="unseen"><path d="M 0 0"/></svg><svg><image href="j.png"/><text class="clear">x</text><br class="unseen"/></svg></div>
<div class="unseen"><svg><text class="seen">Shown in a drawing</text></svg></div><p class="unseen"><br/></p><p><br class="unseen"/>x</p>
<h4>A <small>small</small> heading</h4><H5>Capitals</H5><h6 class="inl">In line</h6> beside it.
</body></html>
"""
# DocumentBlocks counts the items of only the first MOST_COUNTED_LISTS reversed
# lists without a `start`. It numbers the items of later ones up from 1.
DOCUMENT = DOCUMENT.replace(b"</body>", b'<ol reversed=""><li>Two</li><li>One</li></ol>' * (MOST_COUNTED_LISTS - 1) +
                            b"</body>")


def random_document(rng: random.Random) -> bytes:
    names = ["div", "p", "span", "h1", "h3", "ul", "ol", "li", "blockquote", "i", "b", "sup", "small", "u", "code",
             "pre", "table", "tr", "td", "th", "center", "dl", "dd", "hr", "br", "wbr", "img", "a", "DIV", "menu",
             "rt", "option",
             "section", "nobody", "caption", "BR", "IMG", "H2", "tbody", "thead", "tfoot", "TABLE", "td", "tr",
             "svg", "svg:svg", "image"]
    words = ["", "", " ", "\n", " words ", "x", " and more\tof them ", "&#160;", "&amp;", "\n  \n"]

    def element(depth: int) -> str:
        name = rng.choice(names)
        text = "<" + name
        if rng.random() < 0.5:
            text += " class='" + rng.choice(["a", "b", "c", "a b", "c a", ""]) + "'"
        if rng.random() < 0.08:
            text += " lang='" + rng.choice(["en", "fr", "de", ""]) + "'"
        if rng.random() < 0.06:
            text += " align='" + rng.choice(["left", "right", "center", "justify"]) + "'"
        if rng.random() < 0.12:
            text += " " + rng.choice(["start", "value"]) + "='" + rng.choice(["3", "-1", "007", "+4", "x", "",
                                                                             "1234567890", "999999999"]) + "'"
        if rng.random() < 0.08:
            text += " type='" + rng.choice(["1", "a", "I", "disc", "square"]) + "'"
        if rng.random() < 0.1:
            text += " reversed=''"
        if rng.random() < 0.08:
            text += " " + rng.choice(["epub:type", "role", "x:type"]) + "='" + rng.choice(
                ["footnote", "endnote footnote", "rearnote", "note", "noteref", "footnotes", "doc-footnote",
                 "doc-endnote", "doc-endnotes", "Footnote", " note\t", ""]) + "'"
        if rng.random() < 0.15:
            text += " " + rng.choice(["rowspan", "colspan"]) + "='" + rng.choice(["2", "3", "0", "x", "70", "300",
                                                                                "+2", " 2"]) + "'"
        if rng.random() < 0.03:
            text += " hidden=''"
        if rng.random() < 0.04:
            text += " dir='" + rng.choice(["rtl", "ltr"]) + "'"
        if rng.random() < 0.12:
            text += " style='" + rng.choice(["font-size: 2em; margin: 1em", "display: block", "float: left",
                                             "display: inline", "height: 1em", "margin: -1em 0 2px",
                                             "padding: 3px 0", "width: 10em; margin: 0 auto",
                                             "page-break-after: always", "display: list-item",
                                             "list-style-type: none", "padding-right: 1em",
                                             "page-break-after: avoid", "page-break-before: avoid",
                                             "page-break-inside: avoid", "width: 60%; margin: 0 auto",
                                             "width: 50%; margin: 0 auto; padding: 2px 5%", "height: 40%",
                                             "visibility: hidden", "visibility: visible", "opacity: 0",
                                             "font-size: 0", "font-size: 12px; visibility: visible",
                                             "/* a; */ margin: 1em 0; page-break-/**/inside: avoid"]) + "'"
        text += ">" + rng.choice(words)
        for _ in range(rng.choice([0, 0, 1, 2, 3]) if depth < 7 else 0):
            text += element(depth + 1) + rng.choice(words)
        return text + "</" + name + ">"

    return ("<html" + rng.choice(["", " lang='en'"]) + "><head><title>t</title></head><body class='" +
            rng.choice(["", "a", "b"]) + "'>" + rng.choice(words) +
            "".join(element(2) + rng.choice(words) for _ in range(rng.randrange(1, 7))) + "</body></html>").encode()


def compare(tool: str, work: Path, sheets: list[bytes], document: bytes, what: str, known: list) -> tuple[int, dict]:
    """Compares `bn-css cascade --blocks` on the document and the sheets with
    the second implementation. Returns the number of lines, and the counts of
    each kind of block."""
    names = []
    for index, sheet in enumerate(sheets):
        names.append(str(work / f"sheet-{index}.css"))
        Path(names[-1]).write_bytes(sheet)
    (work / "document.xhtml").write_bytes(document)
    result = subprocess.run([tool, "cascade", "--blocks", str(work / "document.xhtml")] + names, capture_output=True,
                            check=False)
    expect(result.returncode == 0, f"{what}: bn-css exited with {result.returncode}: {result.stderr!r}")
    got = result.stdout.split(b"\n")
    expect(got[-1] == b"", f"{what}: bn-css does not end its last line with a newline")
    got.pop()
    expected, elements, counts, left_out, languages = blocks_lines(sheets, document, known)
    for number, (mine, theirs) in enumerate(zip(got, expected)):
        if mine != theirs:
            raise Failure(f"{what}: bn-css prints line {number + 1} as {mine!r}, "
                          f"the second computation has {theirs!r}; "
                          f"the lines before it are {got[max(0, number - 12):number]!r}")
    expect(len(got) == len(expected),
           f"{what}: bn-css prints {len(got)} lines, the second computation has {len(expected)}; "
           f"bn-css continues {got[len(expected):][:6]!r} and the second computation "
           f"{expected[len(got):][:6]!r}")

    # The summary line must have the same checksum and counts, and report no
    # call that did too much work.
    result = subprocess.run([tool, "cascade", "--blocks", "--sum", str(work / "document.xhtml")] + names,
                            capture_output=True, check=False)
    said = result.stdout.decode().split()
    expect(result.returncode == 0 and said[:4] == ["blocks", f"{checksum(expected):08x}",
                                                   f"elements={elements}", f"lines={len(expected)}"],
           f"{what}: bn-css --sum prints {result.stdout!r}; the second computation has "
           f"{checksum(expected):08x}, {elements} elements, {len(expected)} lines")
    figures = {key: int(value) for key, value in (item.split("=") for item in said[4:])}
    theirs = dict(counts, **left_out, languages=languages, work_over=0)
    expect({key: figures.get(key) for key in theirs} == theirs,
           f"{what}: bn-css --sum reports {figures}; the second computation has {theirs}")
    return len(got), counts


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    tool = str(Path(sys.argv[1]).resolve())
    work = Path(sys.argv[2]).resolve()
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)

    try:
        known = known_families(tool)
        lines, counts = compare(tool, work, [SHEET], DOCUMENT, "the document written for it", known)
        expect(lines > 500, f"only {lines} lines: too few to test much")
        expect(all(counts.values()), f"the document written for it lacks some kind of block: {counts}")
        lines += compare(tool, work, [], DOCUMENT, "the document with no sheet", known)[0]
        # Checks a few known records, in case both implementations have the same
        # fault.
        text = b"\n".join(blocks_lines([SHEET], DOCUMENT, known)[0]).decode("latin-1")
        expect(text.count("R keep-with-previous\n") == 1 and text.count("R keep-with-previous book\n") >= 9 and
               text.count("R keep-together\n") >= 7,
               f"the document written for the test has too few blocks that are kept with others: "
               f"{text.count('R keep-with-previous')} with the block before, {text.count('R keep-together')} together")

        rng = random.Random(20261230)
        rounds = 0
        seen = {key: 0 for key in counts}
        while rounds < 200:
            sheets = [styles_tool.random_sheet(rng) for _ in range(rng.randrange(0, 3))]
            count, counted = compare(tool, work, sheets, random_document(rng), f"made at random (round {rounds})", known)
            lines += count
            rounds += 1
            for key, value in counted.items():
                seen[key] += value
        # Random documents may lack tables or items nested five deep, a rowspan
        # past column 64, or more reversed lists than DocumentBlocks counts. The
        # written document has them all.
        expect(all(value for key, value in seen.items()
                   if key not in ("tables_left_out", "lists_left_out", "markers_left_out")),
               f"the random documents lack some kind of block: {seen}")

        expect(subprocess.run([tool, "cascade", "--blocks", str(work / "no-such-file.xhtml")], capture_output=True,
                              check=False).returncode == 1, "a missing file should be rejected")
    except Failure as failure:
        print(f"FAILED: {failure}", file=sys.stderr)
        return 1
    print(f"bn-css cascade --blocks agrees with the second computation: {lines} lines, of a document written for "
          f"it and {rounds} made at random")
    return 0


if __name__ == "__main__":
    sys.exit(main())
