#!/usr/bin/env python3
"""Tests `bn-css cascade --styles`, and through it the computed styles of
elements (epub/style_stack.h). CTest runs it.

The test compares, line for line, what the tool reports for every element of a
document with what a second implementation computes (`styles_lines` in
reference/styles.py), which shares no code with the tool. It compares them on a
style sheet and a document written to exercise every rule, and on random ones.
tools/check-books.py compares them on real books.

usage: styles_tool.py BN_CSS WORK_DIR
"""

from __future__ import annotations

import random
import shutil
import subprocess
import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
from reference.css import checksum, known_families  # noqa: E402
from reference.styles import styles_lines  # noqa: E402
from support import Failure, expect  # noqa: E402

# ---- The style sheet and the document.

SHEET = rb"""html { font-size: 110%; margin: 1em; padding: 0 } body { margin: 0 5% 2em; padding: 1px; line-height: 1.4 }
h1 { font-size: 2.5rem; margin: 2em 0 1em; text-align: center; page-break-before: always; page-break-after: auto }
h2 { font-weight: normal; font-style: italic; break-after: avoid } h3 { font-size: larger; break-after: always }
p { text-indent: 1.5em; margin: 0; text-align: justify; line-height: 120% } p.first { text-indent: 0 }
p.first::first-letter { float: left; font-size: 3em; font-weight: bold; font-family: Georgia; line-height: 1 }
p.plain::first-letter { font-variant: small-caps }
.small { font-size: small } .big { font-size: 18px } .tiny { font-size: 50% } .none { font-size: 0 }
.rem { font-size: 1.2rem; margin-left: 2rem; line-height: 1.5rem } .px { line-height: 20px; margin: 10px 2.5% -0.5em 1in }
.sans { font-family: "Trade Gothic", sans-serif } .mono { font-family: monospace } .face { font-family: inherit }
.unset { font-family: initial; font-weight: initial; font-style: initial; text-align: initial; line-height: normal }
.b6 { font-weight: 600 } .b5 { font-weight: 500 } .bolder { font-weight: bolder } .lighter { font-weight: lighter }
.upright { font-style: normal } .oblique { font-style: oblique } .caps { font-variant: small-caps }
.osf { font-variant-numeric: oldstyle-nums } .lining { font-variant-numeric: lining-nums tabular-nums }
.figures { font-variant-numeric: inherit }
.u { text-decoration: underline } .s { text-decoration: line-through } .o { text-decoration: overline }
.nou { text-decoration: none } .same { font-weight: inherit; font-style: inherit; font-variant: inherit;
  font-size: inherit; text-align: inherit; text-indent: inherit; line-height: inherit; list-style-type: inherit;
  vertical-align: inherit; text-decoration: inherit }
.up { vertical-align: super } .top { vertical-align: text-top } .down { vertical-align: -0.2em }
.raise { vertical-align: 30% } .base { vertical-align: baseline } .mid { vertical-align: middle }
sub.n, sup.n { vertical-align: baseline; position: relative } sup.n { top: -0.5em } sub.n { bottom: -0.25em }
.nudge { position: relative; top: -2px } .sink { position: relative; bottom: -0.25em } .pct { top: -50% }
.both { position: relative; top: 0.2em; bottom: 1em } .static { position: static; top: -1em }
.rel { position: relative }
.zero { position: relative; top: 0; bottom: 1em } .pos { position: inherit; top: inherit; bottom: inherit }
.block { display: block } .inline { display: inline } .item { display: list-item } .gone { display: none }
.ib { display: inline-block } .own { margin: inherit; padding-left: inherit; width: inherit; float: inherit;
  display: inherit; break-before: inherit; break-after: inherit; break-inside: inherit; height: inherit }
.auto { margin: 0 auto; width: 75% } .autoleft { margin-left: auto; width: 20em; height: 2em } .w { width: auto }
.left { float: left } .right { float: right; break-inside: avoid; break-before: avoid }
.center { text-align: center } .end { text-align: end } .hang { text-indent: -2em; padding-left: 2em }
ol.toc { list-style-type: none } ul.sq { list-style: square inside } .roman { list-style-type: upper-roman }
.reset { list-style: initial; margin: initial; text-indent: initial } .keep { break-after: avoid }
.nq { quotes: none } .aq { quotes: auto } .iq { quotes: initial } q.plain::before, q.plain::after { content: '' }
.say::before { content: open-quote } .say::after { content: close-quote } q.inh::after { content: inherit }
q.no::before { content: no-open-quote } q.no::after { content: normal; content: no-close-quote }
.pw { white-space: pre-wrap } .pl { white-space: PRE-LINE } .nw { white-space: nowrap } .wsn { white-space: normal }
.wsi { white-space: inherit } .wsx { white-space: initial } .bs { white-space: break-spaces }
.tu { text-transform: uppercase } .tl { text-transform: Lowercase } .tc { text-transform: capitalize }
.tn { text-transform: none } .ti { text-transform: inherit } .tx { text-transform: initial }
.tc::first-letter { text-transform: lowercase }
.ls { letter-spacing: 0.12em } .lsb { font-size: 2em; letter-spacing: 0.1em } .lsp { letter-spacing: -1.5px }
.lsr { letter-spacing: .25rem } .lsn { letter-spacing: normal } .lsi { letter-spacing: inherit; font-size: 50% }
.lsx { letter-spacing: initial } .lsh { letter-spacing: 999999em } .lst { letter-spacing: -99999px }
.ls::first-letter { letter-spacing: 3pt; font-size: 3em } .lsb::first-letter { font-size: 2em }
.unseen { visibility: hidden } .fold { visibility: collapse } .seen { visibility: visible } .asis { visibility: inherit }
.vis { visibility: initial } .clear { opacity: 0 } .solid { opacity: 1 } .half { opacity: 50% } .opi { opacity: inherit }
hr.unseen { border: 1px solid } .unseen::before { content: open-quote } .none2 { font-size: 0; margin: 1em }
.join { page-break-before: avoid } .indented { text-indent: 3em } .start { text-align: start } .r { text-align: right }
"""

DOCUMENT = """<?xml version="1.0" encoding="utf-8"?>
<html xmlns="http://www.w3.org/1999/xhtml" xml:lang="en-GB" lang="fr">
<head><title>Styles</title><style>p { color: red }</style></head>
<body>
<h1>One <small>small</small> <big class="same">big</big></h1><h2>Two <b>bold</b></h2><h3 class="keep">Three</h3>
<h4>Four</h4><h5 class="rem">Five</h5><h6 align="RIGHT">Six</h6>
<p class="first">A <i>slanted <b>and bold <sup>raised <em class="upright">not</em></sup></b></i> start.</p>
<p class="plain small">Small <span class="big">big <span class="tiny">tiny <span class="none">nothing</span></span></span></p>
<div class="px sans"><p class="rem face">In. <code>code <span class="unset">unset</span></code> <kbd class="sans">k</kbd></p>
<pre class="mono">  as
written <span>inside</span></pre><pre class="wsn">collapsed <span class="wsi">inherited</span></pre>
<p class="pw">kept <span class="pl">line ends <i class="nw">no wrap <b class="wsi">inherited</b></i></span>
<span class="wsx">initial</span> <span class="bs">break spaces</span></p>
<p class="tu">upper <span class="tl">lower <i class="ti">inherited</i> <b class="tn">none</b></span>
<span class="tx">initial</span></p><p class="tc">capitalized</p>
<p class="ls">spaced <b class="big">inherits <i class="lsi">inherit</i> <i class="lsn">normal</i></b> <i class="lsb">of its own
size <b class="lsx">initial</b></i> <i class="lsp">closer</i> <i class="lsr">rem</i></p>
<p class="lsh">widest</p><p class="lst">closest</p><p class="lsb">A letter larger</p><p><tt>tt</tt><samp>s</samp><var>v</var><cite>c</cite><dfn>d</dfn></p></div>
<p class="b6">six <span class="b5">five <span class="bolder">er <span class="lighter">light <strong>strong</strong>
</span></span></span><span class="oblique caps">oc</span></p>
<div class="osf"><p>78 <span class="lining">12 <span class="figures">34</span></span> <span class="caps">56</span></p></div>
<p class="u">under <s>struck <u class="nou">both <ins>still</ins></u></s><del class="o">del</del><strike>x</strike>
<span class="s">through</span><span class="nou">none takes nothing away</span></p>
<p>e=mc<sup>2</sup> H<sub>2</sub>O <span class="up">up <span>still <i class="base">base</i></span></span>
<span class="top">top</span><span class="down">down</span><span class="raise">raise</span><span class="mid">mid</span>
<sup class="base">not raised</sup><sub class="up">raised sub</sub><span class="up block">a block is not raised</span>
x<sup class="n">2</sup> x<sub class="n">2</sub>
<span class="nudge">up <span class="sink">back <i class="sink">down</i></span></span>
<sub class="nudge">sub up</sub> <span class="both">down</span> <span class="rel pct">percent</span>
<span class="static">static</span> <span class="zero">zero</span> <span class="rel pos">own</span>
<span class="nudge block">a block is not moved</span></p>
<p style="position: absolute; left: -999em">title <i>and author</i></p>
<p style="position: absolute; left: -2px">a small offset</p>
<div class="unseen">hidden <i>inside <b class="seen">shown <u class="asis">too</u> <u class="fold">not</u></b></i>
<p class="vis">shown</p><hr/><hr class="seen"/></div><p class="fold">folded</p><hr class="unseen"/>
<div class="clear">clear <p class="solid seen">all of it <span class="unseen">and hidden</span></p><hr/></div>
<p class="half">half</p><p class="opi">its own</p><p class="none2">nothing <b>of <i class="px">12 px</i></b></p><hr class="none2"/>
<blockquote class="center"><p>Quoted.</p><p class="end same">End.</p><address>An address</address></blockquote>
<ul><li>disc<ul><li>circle<ul><li>square<ul><li>square still</li></ul></li></ul></li></ul></li>
<li type="CIRCLE">typed</li></ul>
<ol class="toc"><li>none</li><li class="roman">roman</li><li class="reset">disc</li></ol>
<ol type="a" start="3"><li>a</li><li type="I" value="7">I</li><li type="x">unknown</li></ol>
<ol type="A"><li>A<ol><li>decimal<ul class="sq"><li>square</li></ul></li></ol></li></ol>
<menu><li>menu</li></menu><dir type="square"><li>dir</li></dir><dl><dt>term</dt><dd>said</dd></dl>
<figure class="hang"><figcaption>Caption</figcaption></figure><hr/><hr align="center"/>
<table align="center"><caption align="bottom">Cap</caption><thead><tr><th>h</th></tr></thead>
<tbody><tr align="right"><td align="center">c</td><td class="left">l</td></tr></tbody></table>
<center>centred <p>and inside</p></center>
<div class="indented r"><table><tr><th>h</th><td><i>c</i></td></tr><tr class="start"><th>h</th><th class="end">h</th></tr>
<tr class="unset"><th>h</th><th class="same">h</th></tr></table><table class="same"><tr><td>c</td></tr></table>
<table class="hang"><tr><td>c</td></tr></table></div>
<p class="join">joined <sup>up <span class="base">base</span> <span class="mid">mid</span> <span class="down">down</span></sup>
<sub>down <span class="base">base <i>in it</i></span> <span class="up">up</span></sub></p>
<div class="auto">auto</div><div class="autoleft">auto left</div><div class="w right">right</div>
<span class="left">floated span</span><span class="block">a span that is a block</span>
<div class="inline">a div in a line <p class="inline">and a p</p></div><span class="item">an item</span>
<div class="gone">gone <p>and all inside</p></div><p hidden="hidden">hidden <b>too</b></p>
<div class="ib">inline-block is as it was</div><span class="ib">here too</span><p class="own">its own</p>
<div dir="rtl">right to left <p>inside <span dir="LTR">left again</span><span dir="up">as it was</span></p></div>
<p lang="de">German <span xml:lang="de-CH" lang="it">Swiss</span><span lang="">none</span><span lang="DE">de again</span>
<span lang="a-tag-that-is-longer-than-a-tag-may-be">too long</span></p>
<p style="font-size: 2em; margin-top: 1em; text-indent: 1em; line-height: 2">Twice the size, and its ems.</p>
<math><mi>x</mi></math><ruby>base<rt>note</rt><rp>(</rp></ruby><unknown>an element nothing knows</unknown>
<DIV CLASS="center"><P>In capitals.</P></DIV><svg><title>t</title></svg>
<p class="nq">She said <q>yes <q class="aq">and</q></q> <span class="say iq">this</span> <q class="plain">plain</q>
<q class="unseen">hidden <q class="seen">not</q> <q class="none2">no size</q></q> <q class="inh no">x</q><Q>capital</Q><q class="gone">gone</q><q hidden="">hidden</q></p>
</body>
</html>
""".encode()


def random_sheet(rng: random.Random) -> bytes:
    values = {
        "font-size": ["1.5em", "80%", "12px", "0.9rem", "small", "x-large", "smaller", "larger", "inherit", "0",
                      "initial", "99999em"],
        "font-weight": ["bold", "normal", "bolder", "lighter", "600", "500", "inherit", "initial"],
        "font-style": ["italic", "normal", "oblique", "inherit"], "font-variant": ["small-caps", "normal", "inherit"],
        "font-family": ["Georgia", "sans-serif", "monospace", "\"No Such Face\"", "inherit", "initial", "Zapfino"],
        "line-height": ["1.2", "150%", "1.4em", "18px", "2rem", "normal", "inherit", "0", "initial"],
        "text-align": ["left", "right", "center", "justify", "start", "end", "inherit", "initial"],
        "text-indent": ["1.5em", "-2em", "5%", "10px", "0", "inherit", "initial", "1rem"],
        "text-decoration": ["underline", "line-through", "none", "overline", "inherit"],
        "vertical-align": ["super", "sub", "top", "bottom", "text-top", "text-bottom", "baseline", "middle", "0.3em",
                           "-2px", "50%", "inherit", "0"],
        "margin": ["0", "1em", "1em 2px", "0 auto", "5% 1em 2px", "-1em 0 0 3%", "inherit", "initial", "auto"],
        "margin-left": ["auto", "2em", "-10px", "inherit"], "margin-top": ["3rem", "0", "inherit"],
        "padding": ["0", "1em", "2px 5%", "inherit", "initial"], "padding-left": ["40px", "1.5em", "inherit"],
        "display": ["block", "inline", "list-item", "none", "inline-block", "inherit", "initial"],
        "float": ["left", "right", "none", "inherit"], "width": ["50%", "20em", "auto", "inherit", "100px"],
        "height": ["2em", "auto", "inherit", "10px", "50%"],
        "page-break-before": ["always", "avoid", "auto", "inherit"],
        "page-break-after": ["always", "avoid", "auto", "inherit"], "break-inside": ["avoid", "auto", "inherit"],
        "list-style-type": ["none", "disc", "circle", "square", "decimal", "lower-roman", "upper-alpha", "inherit",
                            "initial", "decimal-leading-zero"],
        "list-style": ["none", "square inside", "inherit"],
        "border": ["none", "0", "1px solid", "solid", "thin dotted #000", "inherit", "initial", "hidden 2px"],
        "border-top": ["none", "1px solid black", "0 solid", "inherit"], "border-bottom": ["2px inset", "none"],
        "border-style": ["none", "solid none", "none none solid", "inherit"], "border-width": ["0", "1px 0 3px"],
        "border-top-style": ["solid", "none", "hidden", "inherit", "initial"],
        "border-bottom-width": ["0", "1px", "inherit", "initial", "0.1em"],
        "quotes": ["none", "auto", "inherit", "initial"],
        "white-space": ["normal", "nowrap", "pre", "pre-wrap", "pre-line", "break-spaces", "inherit", "initial"],
        "position": ["relative", "relative", "static", "absolute", "sticky", "inherit", "initial"],
        "text-transform": ["uppercase", "lowercase", "capitalize", "none", "inherit", "initial", "full-width"],
        "letter-spacing": ["0.12em", "2px", "-0.05em", "0.1rem", "normal", "0", "inherit", "initial", "10%", "-0.5pt"],
        "top": ["-0.5em", "0.3em", "-2px", "0", "auto", "-10%", "inherit", "initial"],
        "bottom": ["-0.25em", "0.4em", "1px", "0", "auto", "50%", "inherit"],
        "left": ["-999em", "-100rem", "-2048px", "-2px", "0", "auto", "-100%", "inherit"],
        "visibility": ["hidden", "collapse", "visible", "inherit", "initial", "none"],
        "opacity": ["0", "1", "0.5", "0%", "-1", "0e2", "inherit", "initial", "0px"],
        "content": ["open-quote", "close-quote", "no-open-quote", "no-close-quote", "none", "''", "inherit", "normal"],
    }
    selectors = ["html", "body", "p", "div", "span", "h1", "h3", "li", "ul", "ol", "i", "b", "sup", "td", "pre", "u",
                 ".a", ".b", ".c", "p.a", "div .b", "li > .c", "*", "p::first-letter", ".a::first-letter", "blockquote",
                 "hr", "hr.a", "q::before", "q::after", ".b::after", "p:before", "q",
                 "p:first-child", ".a > :first-child", "li:first-child", "table", "sup .a", "sub i"]
    lines = []
    for _ in range(rng.randrange(2, 16)):
        chosen = ", ".join(rng.sample(selectors, rng.randrange(1, 3)))
        declarations = []
        for _ in range(rng.randrange(1, 5)):
            name = rng.choice(sorted(values))
            declarations.append(f"{name}: {rng.choice(values[name])}" + (" !important" if rng.random() < 0.1 else ""))
        lines.append(f"{chosen} {{ {'; '.join(declarations)} }}")
    return "\n".join(lines).encode()


def random_document(rng: random.Random, deep: bool = False) -> bytes:
    names = ["div", "p", "span", "h1", "h3", "h6", "ul", "ol", "li", "blockquote", "i", "b", "em", "strong", "sup",
             "sub", "small", "big", "u", "s", "code", "pre", "table", "tr", "td", "th", "center", "dl", "dd", "figure",
             "hr", "a", "q", "DIV", "menu", "head", "rt", "nobody", "address", "caption", "tt", "ins", "del"]
    languages = ["en", "en-GB", "fr", "de", "", "EN", "x-" + "y" * 30] + [f"l{n}" for n in range(20)]

    def element(depth: int) -> str:
        name = rng.choice(names)
        text = "<" + name
        if rng.random() < 0.5:
            text += " class='" + rng.choice(["a", "b", "c", "a b", "c a", ""]) + "'"
        which = rng.random()
        if which < 0.12:
            text += " " + rng.choice(["lang", "xml:lang"]) + "='" + rng.choice(languages) + "'"
        elif which < 0.2:
            text += " lang='" + rng.choice(languages[:4]) + "' xml:lang='" + rng.choice(languages[:4]) + "'"
        if rng.random() < 0.08:
            text += " dir='" + rng.choice(["rtl", "ltr", "RTL", "auto"]) + "'"
        if rng.random() < 0.1:
            text += " align='" + rng.choice(["left", "right", "center", "justify", "CENTER", "middle", ""]) + "'"
        if rng.random() < 0.1:
            text += " type='" + rng.choice(["1", "a", "A", "i", "I", "disc", "Circle", "square", "x"]) + "'"
        if rng.random() < 0.04:
            text += " hidden=''"
        if rng.random() < 0.12:
            text += " style='" + rng.choice(["font-size: 2em; margin: 1em", "display: block", "float: left",
                                             "text-indent: inherit", "font-weight: 700 !important",
                                             "list-style: none", "vertical-align: super; font-size: smaller",
                                             "font-variant-numeric: oldstyle-nums",
                                             "position: relative; top: -0.4em", "bottom: 1px",
                                             "/* a; */ text-indent: 2em; text-align/**/: right",
                                             "vertical-align: baseline", "page-break-before: avoid"]) + "'"
        text += ">"
        for _ in range((1 if deep else rng.choice([0, 0, 1, 2, 3])) if depth < (40 if deep else 6) else 0):
            text += element(depth + 1) + rng.choice(["", "", " words "])
        return text + "</" + name + ">"

    return ("<html" + rng.choice(["", " lang='en'", " xml:lang='sv' dir='rtl'"]) + "><head><title>t</title></head>"
            "<body class='" + rng.choice(["", "a", "b"]) + "'>" +
            "".join(element(2) for _ in range(rng.randrange(1, 6))) + "</body></html>").encode()


def compare(tool: str, work: Path, sheets: list[bytes], document: bytes, what: str, known: list) -> tuple[int, dict]:
    """Compares the two implementations on a document and its sheets. Returns
    how many lines agreed, and what was left out.
    """
    names = []
    for index, sheet in enumerate(sheets):
        names.append(str(work / f"sheet-{index}.css"))
        Path(names[-1]).write_bytes(sheet)
    (work / "document.xhtml").write_bytes(document)
    result = subprocess.run([tool, "cascade", "--styles", str(work / "document.xhtml")] + names, capture_output=True,
                            check=False)
    expect(result.returncode == 0, f"{what}: bn-css exited with {result.returncode}: {result.stderr!r}")
    got = result.stdout.split(b"\n")
    expect(got[-1] == b"", f"{what}: bn-css does not end its last line with a newline")
    got.pop()
    expected, elements, left_out, languages = styles_lines(sheets, document, known)
    for number, (mine, theirs) in enumerate(zip(got, expected)):
        if mine != theirs:
            raise Failure(f"{what}: bn-css prints line {number + 1} as {mine!r}, "
                          f"the second computation has {theirs!r}; "
                          f"the element is {[line for line in got[:number + 1] if line.startswith(b'<')][-1:]!r}, "
                          f"and the lines before it are {got[max(0, number - 6):number]!r}")
    expect(len(got) == len(expected),
           f"{what}: bn-css prints {len(got)} lines, the second computation has {len(expected)}")

    # The summary line must have the same checksum, and report the same things
    # left out.
    result = subprocess.run([tool, "cascade", "--styles", "--sum", str(work / "document.xhtml")] + names,
                            capture_output=True, check=False)
    said = result.stdout.decode().split()
    expect(result.returncode == 0 and said[:4] == ["styles", f"{checksum(expected):08x}",
                                                   f"elements={elements}", f"lines={len(expected)}"],
           f"{what}: bn-css --sum prints {result.stdout!r}; the second computation has "
           f"{checksum(expected):08x}, {elements} elements, {len(expected)} lines")
    figures = {key: int(value) for key, value in (item.split("=") for item in said[4:])}
    theirs = dict(left_out, languages=languages)
    expect({key: figures.get(key) for key in theirs} == theirs,
           f"{what}: bn-css --sum reports {figures} left out; the second computation has {theirs}")
    return len(got), left_out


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
        lines, left_out = compare(tool, work, [SHEET], DOCUMENT, "the document written for it", known)
        expected, elements, _, languages = styles_lines([SHEET], DOCUMENT, known)
        text = b"\n".join(expected).decode("latin-1")
        expect(elements > 140 and lines > 900, f"only {elements} elements and {lines} lines: too few to test much")
        # Also check the styles of a few elements against known values, because
        # both implementations could make the same mistake.
        expect("< h1\nC display: block\nC size: 2750 book\nC text: bold\nC language: en-GB\n"
               "C align: center book\nC line-height: x1400 book\nC margin-top: 5.5em book\nC margin-right: 0 book\n"
               "C margin-bottom: 2.75em book\nC margin-left: 0 book\nC break-before\nC keep-with-next: no book\n" in text,
               "the first heading does not have the expected styles")
        # `pre-line` keeps line ends. `nowrap` collapses them, also for an
        # element that inherits it, and so does a `pre` for which the book sets
        # `normal`.
        expect("C line-ends-as-written\n< i\nC size: 1100 book\nC text: italic\nC family: sans book\n"
               "C language: en-GB\nC align: justify book\nC indent: 1.65625em book\nC line-height: x1200 book\n"
               "< b\n" in text and "C line-height: 20px book\nC margin-top: 1.09375em\n" in text,
               "white-space did not apply as expected")
        # normalize.css puts `sup` and `sub` on the baseline and moves them with `position: relative`.
        expect("< sup\nC size: 917 book\nC text: raised\nC text-book: raised lowered\n" in text and
               "< sub\nC size: 917 book\nC text: lowered\nC text-book: raised lowered\n" in text,
               "position: relative did not raise or lower the text as expected")
        # Inside raised or lowered text, text with a `vertical-align` of
        # `baseline` or `middle` is at the height of the text around it.
        expect(text.count("< span\nC size: 917 book\nC text: raised\nC text-book: raised lowered\n") == 3 and
               text.count("< span\nC size: 917 book\nC text: lowered\nC text-book: raised lowered\n") == 2,
               "text on the baseline of raised or lowered text does not stand where that text stands")
        # A header cell is centered only if its row has the initial alignment,
        # and a table does not pass an indent on to its cells.
        cell = "< th\nC display: block\nC size: 1100 book\nC text: bold\nC language: en-GB\nC align: "
        expect(cell + "right book\nC line-height: x1400 book\n>" in text and
               cell + "center\nC line-height: x1400 book\n>" in text and
               "< td\nC display: block\nC size: 1100 book\nC language: en-GB\nC align: right book\n"
               "C line-height: x1400 book\n< i\n" in text and "C keep-with-previous\n" in text,
               "the cells of a table do not have the expected styles")
        expect("< small\nC size: 2292 book\nC text: bold\n" in text and
               "< dd\nC display: block\nC size: 1100 book\nC language: en-GB\nC line-height: x1400 book\n"
               "C margin-left: 40px\n>" in text, "the small or the dd does not have the expected styles")
        expect(left_out == {"styles_too_deep": 0, "page_margins": 11, "inherits_of_own": 16, "languages_left_out": 1,
                            "not_shown": 2, "nowraps_wrapped": 1} and languages == 3,
               f"the second computation leaves out {left_out} of the document written for it, "
               f"with {languages} languages")
        lines += compare(tool, work, [], DOCUMENT, "the document with no sheet", known)[0]

        # Compare random style sheets and documents. Some documents nest deeper
        # than the tool keeps, and have more languages than it has room for.
        rng = random.Random(20261125)
        rounds = 0
        seen = {key: 0 for key in left_out}
        for round_ in range(160):
            sheets = [random_sheet(rng) for _ in range(rng.randrange(0, 3))]
            count, left = compare(tool, work, sheets, random_document(rng, deep=round_ % 8 == 7),
                                  f"made at random (round {rounds})", known)
            lines += count
            rounds += 1
            for key, value in left.items():
                seen[key] += value
        expect(all(seen.values()), f"the random documents leave out {seen}: some kind never occurs")

        # The tool rejects a file that it cannot read.
        expect(subprocess.run([tool, "cascade", "--styles", str(work / "no-such-file.xhtml")], capture_output=True,
                              check=False).returncode == 1, "a missing file should be rejected")
    except Failure as failure:
        print(f"FAILED: {failure}", file=sys.stderr)
        return 1
    print(f"bn-css cascade --styles agrees with the second computation: {lines} lines, of a document written for "
          f"it and {rounds} made at random")
    return 0


if __name__ == "__main__":
    sys.exit(main())
