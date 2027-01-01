#!/usr/bin/env python3
"""Tests bn-css, and with it the CSS reader and the classification of font
families. CTest runs it.

This script compares the tool's output, line by line, with that of a second CSS
reader in Python (`read_css` in reference/css.py), which shares no code with the
tool. It uses sheets written here, damaged copies of them, and the sheets of a
book. It compares the kind of face that a font-family value resolves to with
`class_of_families` in the same module. tools/check-books.py compares the sheets
of real books.

usage: css_tool.py BN_CSS WORK_DIR
"""

from __future__ import annotations

import os
import random
import shutil
import subprocess
import sys
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.dont_write_bytecode = True  # Keeps Python from writing compiled copies of the tests' modules.

from reference.css import (  # noqa: E402
    ESCAPES, FAMILY_KEYWORDS, MOST_FAMILY_NAME, checksum, class_of_families, class_of_family, families, family_list,
    known_families, read_css, read_style)
from support import Failure, expect  # noqa: E402

# ---- The style sheets.


def sheets() -> dict[str, bytes]:
    rng = random.Random(20261115)
    made: dict[str, bytes] = {}
    made["plain.css"] = b"""@charset "utf-8";
@import url("more.css");
@import 'screen.css' screen;
@import "print.css" print;
/* The body, and what is in it. */
body { margin: 0 5%; font: 1em/1.4 Georgia, "Times New Roman", serif; text-align: justify }
h1, h2, h3.sub { font-weight: bold; text-align: center; page-break-before: always; margin: 2em 0 1em }
p { text-indent: 1.5em; margin: 0; widows: 2; orphans: 2 }
p.first, h1 + p, blockquote > p:first-child { text-indent: 0 }
p.first::first-letter { float: left; font-size: 3em; line-height: 1; padding: 0 0.1em 0 0 }
div#cover img, .full { width: 100%; height: auto; max-width: 100% }
a:link, a:visited { text-decoration: none; color: #036 }
.sc { font-variant: small-caps } .i { font-style: italic } sup { vertical-align: super; font-size: 75% }
html { font-variant-numeric: oldstyle-nums } td { font-variant-numeric: tabular-nums lining-nums }
table td[colspan], li::before, q:lang(fr) { display: none }
q::before, Q:BEFORE { content: open-quote } q::after { content: "" } q.n::after { content: '' ; content: none }
blockquote { quotes: none } p::before { content: '(' } p::after { content: open-quote "x" } q.x { quotes: auto }
h1::after { content: no-close-quote !important; content: attr(title) } span::before { content: NO-OPEN-QUOTE }
i::before { quotes: "<" ">"; content: close-quote } li::after::before, q::before.x, q::after span { margin: 0 }
"""
    made["media.css"] = b"""@media not amzn-mobi { .k { margin-left: 12pt } }
@media amzn-kf8 { .k { margin-left: 0 } }
@media screen and (max-width: 420px) { body { margin: 0 } }
@media all { @media print { p { display: none } } i { font-style: normal !important } }
@font-face { font-family: "A Face"; src: url(data:font/ttf;base64,AAAA;BBBB) }
@page { margin: 1em; @bottom-center { content: counter(page) } }
@supports (display: grid) { div { display: grid } }
.after { float: right; margin: 1px 2px 3px 4px }
"""
    made["mistakes.css"] = (b"\xef\xbb\xbf<!--\n} p { margin-top: 1em margin-bottom: 2em; text-indent: 0 }\n"
                            b"p { b { margin: 0 } float: left } i { width: calc(1em; float: left }\n"
                            b"@import url(a.css; q { } u { font-family: \"open;\n margin: 1 em; margin-top: 1em }\n"
                            b"s, , t,, { padding: 1px -1px; padding: 1px 2px 3px 4px 5px; height: 5vh }\n"
                            b".\\31 0, .a\\:b, DIV.Up#Id, .\\0, .x\\0z, #a#b, p..q { line-height: 1.2.3; line-height: 120% }\n"
                            b"p::first-letter::first-letter, p::first-letter.x, p:first-letter, :first-letter { float: left }\n"
                            b"-->\n.end { font: bold 2em; font: caption; font: italic 700 x-large/normal a , \"B  c\" ")
    # Attribute tests, the next-sibling combinator, and `:first-child` in every
    # form, mixed with input that resembles them but is invalid.
    made["selectors.css"] = rb"""@namespace epub "http://www.idpf.org/2007/ops";
h2 + p, h1+p.first, div > h2 + p i, a + b + c { text-indent: 0 }
section[epub|type~="chapter"] > p, [hidden], a[href], td[colspan="2"] p, li[class] + li { margin: 0 }
[lang|=en], [class^='x y'], [title$="say \"hi\""], [data-x*=q i], [ *|type = "a" S ], [|title] { margin: 0 }
[EPUB|Type~="Note"], [\65 pub|t\79pe], [e\70 ub\:type], [a="1\
2"], [a='\41 b\0 c'], [a=\31 0], [a="]{,;"], a.x[href]#y[rel=""]:link, [a|b|=c], [*|a|=c] { margin: 0 }
[], [ ], [a=], [a=1], [=b], [a b], [a=b c], [a=b ii], [a=b i i], [a==b], [a~b], [a!=b], [1a] { margin: 0 }
[a|], [a|b|c], [|a|b], [*|], [*a], [a='b'x], [a='b''c'], p[a][], [Epub|TYPE="x" y], h|p, *|p { margin: 0 }
p[a][b][c][d][e][f][g][h], p[a][b][c][d][e][f][g][h][i], p[a] q[b] r[c] s[d] t[e] u[f] v[g] w[h] { margin: 0 }
+ p, p +, p + + q, p + > q, p > + q, a ~ b, a+b~c, li:nth-child(2n+1) + li, [title="a+b~c>d"] + p { margin: 0 }
p::first-letter[x], p[x]::first-letter, h1 + p::first-letter { float: left }
[a , b { margin: 0 }
p[a=b, b { margin: 0 }
p:first-child, :FIRST-CHILD, div > p.x:first-child[y]#z + :first-child, a:link:first-child:first-child { margin: 0 }
*:first-child i, p:first-child::before, p:first\\-child, p:f\\69rst-child { margin: 0 }
p::first-child, p:first-child(1), p:first-child (1), p:first-child(, p: first-child, p:not(:first-child) { margin: 0 }
p:last-child, p:first-of-type, p:first-childs, p:first-line:first-child, p::before:first-child, :first-child* { margin: 0 }
[a="b
], b { margin: 0 }
.end[x] { float: left }
"""
    long_selectors = ", ".join(f"p.class-number-{n}" for n in range(80))
    made["long.css"] = (long_selectors + " { margin: 0 }\nq { font-family: " + "x" * 600 + "; float: left }\n" +
                        "p" + " " * 1022 + "{ float: none }\n" + " > ".join("a" * 3 for _ in range(9)) + " {}\n" +
                        "p" + ".c" * 13 + ", p" + ".c" * 12 + " { margin: 99999999999999999999px -0.0005em }\n").encode()
    properties = ["margin", "margin-top", "padding", "padding-left", "font-size", "line-height", "text-indent", "width",
                  "height", "vertical-align", "font-weight", "font-style", "font-variant", "font-variant-numeric",
                  "font-family", "font",
                  "text-align", "text-decoration", "display", "float", "page-break-before", "break-inside", "color",
                  "text-transform", "letter-spacing", "list-style-type", "list-style", "list-style-position", "border", "border-top",
                  "border-bottom", "border-style", "border-width", "border-top-style", "border-bottom-width",
                  "border-left", "border-color", "content", "quotes", "white-space", "position", "top", "bottom", "left",
                  "right", "visibility", "opacity"]
    values = ["0", "1em", "-1.5em", "12pt", "2.54cm", "150%", "1.2", "auto", "inherit", "normal", "bold", "italic",
              "small-caps", "none", "left", "always", "avoid", "center", "underline", "700", "x-large", "1e3px",
              "3 em", "5vh", "calc(1px + 2px)", "Georgia, serif", "\"Gill Sans\"", "+.5in", "10mm", "1q", "2ex",
              "red", "1px 2px", "1px 2px 3px", "bold 1em/1.5 serif", "super", "0.0004px", "999999999999px",
              "disc", "square inside", "lower-latin", "upper-roman", "none inside url(a.png)", "url(a b.png) circle",
              "disc circle", "lower-greek", "none disc", "outside", "url(x", "decimal-leading-zero",
              "1px solid", "solid 1px #000", "thin dotted red", "medium", "thick double", "hidden", "inset",
              "solid solid", "1px 2px solid", "rgb(0, 0, 0) dashed", "#abcd 0", "#ab 1px solid", "red blue solid",
              "solid inherit", "groove ridge outset", "none 3px", "1px solid currentColor", "solid 10%",
              "1px 2px 3px 4px", "solid none dotted", "rgba(0,0,0,.5) 1px", "transparent", "oldstyle-nums",
              "tabular-nums OldStyle-Nums", "lining-nums oldstyle-nums", "normal oldstyle-nums", "ordinal",
              "open-quote", "Close-Quote", "no-open-quote", "no-close-quote", "\"\"", "''", "\"x\"", "' '",
              "open-quote close-quote", "\"«\" \"»\"", "pre", "Pre-Wrap", "pre-line", "nowrap", "break-spaces",
              "-moz-pre-wrap", "pre nowrap", "relative", "Static", "absolute", "fixed", "sticky", "-webkit-sticky",
              "relative absolute", "-0.5em", "-25%", "uppercase", "Lowercase", "capitalize", "full-width",
              "uppercase full-width", "full-size-kana", "visible", "Collapse", "0.0", ".0%", "-0.5", "0e9", "1E-9",
              "1.", "0px"]
    lines = []
    for _ in range(400):
        selector = rng.choice(["p", "div.a", ".b > i", "h1, h2", "a:link", "p::first-letter", "td[x]", "u + s", "*",
                               "[epub|type~=\"z\"] q", "a[href^='#']", "u ~ s", "i[x=]", "q::before", "p:after",
                               "q::after, q", "p:first-child", "li:first-child > :first-child"])
        declarations = "; ".join(f"{rng.choice(properties)}: {rng.choice(values)}" +
                                 (" !important" if rng.random() < 0.1 else "") for _ in range(rng.randrange(1, 5)))
        lines.append(f"{selector} {{ {declarations} }}")
    made["every-value.css"] = "\n".join(lines).encode()
    # Font families that the classifier recognizes by a keyword, by a known name
    # in various spellings, or by a short name that must be a whole word. Others
    # contain a known name that must not match, or have no known name.
    made["faces.css"] = rb"""body { font-family: "AGaramondPro-Italic-0855", Georgia, serif }
h1 { font-family: 'Trade Gothic LT Std', Arial-R, sans-serif; font: italic bold 1.5em/1.2 "Helvetica Neue", Arial }
pre, code { font-family: "Letter Gothic", Ubuntu Mono, "Courier New", monospace }
kbd { font-family: monospace } samp { font-family: Foo, ui-monospace }
.hand { font-family: Monotype Corsiva, "Bradley Hand", cursive }
.icon { font-family: "Material Icons", FontAwesome, fantasy } .show { font-family: fantasy }
.odd { font-family: Monotype Sorts, Handel, "Shift Light", "No Such Face" }
.free { font-family: "Hand of Handel", Georgia } .freer { font-family: Mono Monotype Monotype, serif }
.odder { font-family: "No Such Face" } .oddest { font-family: Monotype Sorts, Handel, "Shift Light", "No Such Face" }
.words { font-family: Aerial, Sometimes, Latona, Times_New_Roman, TIMES, lato-light }
.far { font-family: \65 b garamond, "caf\e9  sans", ui-monospace, system-ui, math, "", ,, }
.none { font-family: "", ,, } .tab { font-family: "a	b\\c" }
.end { font-family: inherit; font: 12px x }
.slash { font: bold 1em / 1.2 serif; font: 1em /1.2 a; font: 1em/ normal b; font: 1em / c; font: 1em /; font: 1em / 2 }
"""
    made["empty.css"] = b""
    made["no-rules.css"] = b"/* nothing but a comment */\n\n"
    return made


def damaged(rng: random.Random, sheet: bytes) -> bytes:
    """Returns a copy of `sheet` with a few bytes changed, removed, or inserted.
    """
    marks = b"{}()[];:,\"'\\/*@!.#> \n-=~|^$+"
    data = bytearray(sheet)
    for _ in range(rng.randrange(1, 9)):
        if not data:
            break
        at = rng.randrange(len(data))
        choice = rng.randrange(4)
        if choice == 0:
            data[at] = rng.randrange(256)
        elif choice == 1:
            data[at] = rng.choice(marks)
        elif choice == 2:
            del data[at:at + rng.randrange(1, 30)]
        else:
            data[at:at] = bytes(rng.choice(marks) for _ in range(rng.randrange(1, 4)))
    return bytes(data)


def compare(tool: str, path: Path, data: bytes, what: str) -> int:
    """Writes `data` to `path`, runs bn-css on it, and returns the number of
    lines. Fails if a line differs from the second reader's.
    """
    path.write_bytes(data)
    result = subprocess.run([tool, "rules", str(path)], capture_output=True, check=False)
    expect(result.returncode == 0, f"{what}: bn-css exited with {result.returncode}: {result.stderr!r}")
    got = result.stdout.split(b"\n")
    expect(got[-1] == b"", f"{what}: bn-css does not end its last line with a newline")
    got.pop()
    expected = read_css(data)
    for number, (mine, theirs) in enumerate(zip(got, expected)):
        expect(mine == theirs,
               f"{what}: bn-css prints line {number + 1} as {mine!r}, the second reading has {theirs!r}")
    if len(got) != len(expected):
        longer = got if len(got) > len(expected) else expected
        raise Failure(f"{what}: bn-css prints {len(got)} lines, the second reading has {len(expected)}; "
                      f"the first line that only one of them has is {longer[min(len(got), len(expected))]!r}")
    return len(got)


def family_lines(text: str, known: list[tuple[str, str, bool]]) -> list[bytes]:
    """Returns the lines that `bn-css family` must print for a font-family
    value.
    """
    out = []
    for name in family_list(text, MOST_FAMILY_NAME):
        kind, how = class_of_family(name, known)
        out.append(f"N {name}: " + (f"{kind} {how}" if kind is not None else "-"))
    out.append("class " + class_of_families(text, known)[0])
    return [line.translate(ESCAPES).encode("latin-1") for line in out]


def is_utf8(value: bytes) -> bool:
    try:
        value.decode("utf-8")
    except UnicodeDecodeError:
        return False
    return True


def random_families(rng: random.Random, known: list[tuple[str, str, bool]]) -> bytes:
    """Returns a font-family value with known names in various spellings,
    unknown names, and invalid text, in random order.
    """

    def dressed(name: str) -> str:
        # Returns a known name as a book might write it: in capitals, split in
        # two, or with a foundry's letters and a weight.
        if rng.randrange(3) == 0:
            name = name.upper() if rng.randrange(2) else name.capitalize()
        if rng.randrange(4) == 0:
            cut = rng.randrange(len(name) + 1)
            name = name[:cut] + rng.choice([" ", "-", "_", "1", "  ", "\xe9"]) + name[cut:]
        before = rng.choice(["", "", "", "a", "itc ", "ms ", "Adobe ", "x", "Monotype ", "mono", "@"])
        after = rng.choice(["", "", "", " LT Std", "Pro", "-Bold-0656", " mt", "s", "ish", " 55 Roman", "MT"])
        return before + name + after

    def one() -> str:
        choice = rng.randrange(12)
        if choice < 5:
            name = dressed(rng.choice(known)[0])
        elif choice < 7:
            name = rng.choice(sorted(FAMILY_KEYWORDS) + ["emoji", "inherit", "Serif", "SANS-SERIF", "sans serif"])
        elif choice < 9:
            name = "".join(rng.choice("abcdefghijklmnopqrstuvwxyz -_0123456789") for _ in range(rng.randrange(1, 20)))
        elif choice == 9:
            name = " ".join(dressed(rng.choice(known)[0]) for _ in range(rng.randrange(2, 5)))
        elif choice == 10:
            # A long name, which exceeds the letters that the classifier
            # examines, the words that it distinguishes, or the bytes that it
            # keeps.
            name = rng.choice(["q" * rng.randrange(50, 70), "w " * rng.randrange(10, 80), "1 2 " * rng.randrange(20, 40),
                               "zz" * rng.randrange(20, 80) + " "]) + dressed(rng.choice(known)[0])
        else:
            name = rng.choice(["", " ", "\t", "\\", "a\\\"b", "\xff\xfe", "(", "!important"])
        quote = rng.choice(["", "", "\"", "'"])
        return quote + name + (quote if rng.randrange(20) else "")

    return rng.choice([", ", ",", " ,\n"]).join(one() for _ in range(rng.randrange(0, 6))).encode("latin-1")


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    tool = str(Path(sys.argv[1]).resolve())
    work = Path(sys.argv[2]).resolve()
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)

    try:
        made = sheets()
        lines = 0
        for name, data in made.items():
            lines += compare(tool, work / name, data, name)
        expect(lines > 2000, f"bn-css prints only {lines} lines for the sheets, too few to test much")

        # The two readers must agree on a damaged sheet too.
        rng = random.Random(1115)
        rounds = 0
        for name in ("plain.css", "media.css", "mistakes.css", "selectors.css"):
            for _ in range(150):
                compare(tool, work / "damaged.css", damaged(rng, made[name]), f"{name}, damaged (round {rounds})")
                rounds += 1

        # `style` attributes. The test states what the second reader must return
        # for the first two. The random ones have comments, and parts of
        # comments, in every position.
        styles = [b"margin-left: 2em; font-weight: 700 !important; color: red; font-family: \"a;b\"; width: calc(1px; x",
                  b"/* a; b */ margin-left: 1em; /* c */ text-ind/**/ent: /* d: */ 0 /* ; */; float: left /* e; width: 0"]
        expect([read_style(style) for style in styles] ==
               [[b"D margin-left: 2em", b"D font-weight: 700 !important", b"X property: color", b"D font-family: a;b",
                 b"X value: width: calc(1px; x"],
                [b"D margin-left: 1em", b"D text-indent: 0px", b"D float: left"]],
               f"the second reading reads the style attributes written for the test as {[read_style(s) for s in styles]}")
        rng = random.Random(1223)
        pieces = ["margin-left: 1em", "text-indent: 0", "float: left", "font-family: \"a/*b\", 'c*/d'", "color: red",
                  "margin: 1px 2px", ";", ";", ";", "; ", "/* a */", "/**/", "/* b; c: d */", "/*/", "*/", "/*", "/ *",
                  "/", "*", "\\", "\\/*", "\\;", "\"", "'", "(", ")", "width", ":", " 2em", "!important", " ",
                  "x" * 300, "/* " + "y" * 600 + " */"]
        for _ in range(1500):
            made_up = "".join(rng.choice(pieces) for _ in range(rng.randrange(1, 14)))
            styles.append(made_up.encode())
        too_long = 0
        for style in styles:
            result = subprocess.run([tool, "style", style.decode()], capture_output=True, check=False)
            expect(result.returncode == 0 and result.stdout.split(b"\n")[:-1] == read_style(style),
                   f"the style attribute {style!r}: bn-css prints {result.stdout!r}, and the second reading has "
                   f"{read_style(style)!r}")
            too_long += result.stdout.count(b"X too long: ")
        expect(too_long > 0, "no style attribute has a declaration that is too long with a comment inside it")

        # The kind of face that a font-family value resolves to. The test first
        # checks the second implementation on values whose kind is known, and
        # then compares the tool with it on random values.
        known = known_families(tool)
        for value, kind in (("Georgia, serif", "serif"), ("\"Helvetica Neue\", Arial", "sans"),
                            ("\"Courier New\", serif", "mono"), ("cursive", "script"), ("\"No Such Face\"", "other"),
                            ("\"No Such Face\", sans-serif", "sans"), ("Monotype Corsiva", "script"),
                            ("Monotype Sorts", "other"), ("AGaramondPro-Italic-0855", "serif"), ("Aerial", "other")):
            expect(class_of_families(value, known)[0] == kind,
                   f"the second computation classes {value!r} as {class_of_families(value, known)[0]}, not {kind}")
        rng = random.Random(1125)
        family_rounds = 0
        kinds_seen: dict[bytes, int] = {}
        for _ in range(1500):
            value = random_families(rng, known)
            if b"\0" in value or value.startswith(b"--"):
                continue
            if os.name == "nt" and not is_utf8(value):
                continue  # Windows passes a program its arguments as text, which cannot hold these bytes.
            result = subprocess.run([tool.encode(), b"family", value], capture_output=True, check=False)
            expected = family_lines(value.decode("latin-1"), known)
            got = result.stdout.split(b"\n")[:-1]
            expect(result.returncode == 0 and got == expected,
                   f"family {value!r}: bn-css prints {got!r}, the second computation {expected!r}")
            kinds_seen[got[-1]] = kinds_seen.get(got[-1], 0) + 1
            family_rounds += 1
        expect(len(kinds_seen) == 5 and min(kinds_seen.values()) >= 20,
               f"the random values resolve to {kinds_seen}: a kind of face is missing, or has too few values")

        # The tool reads each sheet of a book from the ZIP file, and inflates
        # and parses it in one pass.
        book = work / "book.epub"
        with zipfile.ZipFile(book, "w") as archive:
            archive.writestr(zipfile.ZipInfo("mimetype"), "application/epub+zip")
            for name, data in made.items():
                archive.writestr("OEBPS/css/" + name, data, zipfile.ZIP_DEFLATED if len(name) % 2 else zipfile.ZIP_STORED)
            archive.writestr("OEBPS/Capitals.CSS", b"P { MARGIN: 0 }", zipfile.ZIP_DEFLATED)
            archive.writestr("OEBPS/chapter.xhtml", "<html><body><p style='margin: 0'>Not a sheet.</p></body></html>")
        result = subprocess.run([tool, "book", str(book), "--dropped"], capture_output=True, check=False)
        expect(result.returncode == 0, f"book.epub: bn-css exited with {result.returncode}: {result.stderr!r}")
        said = {}
        totals = b""
        table: dict[str, int] = {}
        faces_said: dict[str, int] = {}
        dropped: dict[bytes, int] = {}
        unclassed: dict[bytes, int] = {}
        for line in result.stdout.split(b"\n")[:-1]:
            if line.startswith(b"css_sheets="):
                totals = line
            elif line.startswith(b"css_table_bytes="):
                table = {key: int(value) for key, value in (item.split("=") for item in line.decode().split())}
            elif line.startswith(b"css_families="):
                faces_said = {key: int(value) for key, value in (item.split("=") for item in line.decode().split())}
            elif line.startswith(b"dropped "):
                _, count, what = line.split(b" ", 2)
                dropped[what] = int(count)
            elif line.startswith(b"unclassed "):
                _, count, _, what = line.split(b" ", 3)
                unclassed[what] = int(count)
            else:
                how, crc, rules, declarations, passed, name = line.split(None, 5)
                said[name.decode()] = (how, int(crc, 16), int(rules), int(declarations), int(passed))
        expect(set(said) == {"OEBPS/css/" + name for name in made} | {"OEBPS/Capitals.CSS"},
               f"book.epub: bn-css reads the sheets {sorted(said)}")
        all_rules = all_declarations = all_dropped = 0
        expected_dropped: dict[bytes, int] = {}
        faces: list[str] = []
        for name, data in list(made.items()) + [("../Capitals.CSS", b"P { MARGIN: 0 }")]:
            expected = read_css(data, faces=faces)
            rules = sum(1 for line in expected if line == b"}")
            declarations = sum(1 for line in expected if line.startswith(b"D "))
            passed = sum(1 for line in expected if line.startswith(b"X "))
            for line in expected:
                if line.startswith(b"X "):
                    expected_dropped[line[2:]] = expected_dropped.get(line[2:], 0) + 1
            entry = "OEBPS/Capitals.CSS" if name.startswith("..") else "OEBPS/css/" + name
            expect(said[entry] == ("ok".encode(), checksum(expected), rules, declarations, passed),
                   f"book.epub: {entry}: bn-css reports {said[entry]}; the second reading has checksum "
                   f"{checksum(expected):08x}, {rules} rules, {declarations} declarations, {passed} dropped")
            all_rules += rules
            all_declarations += declarations
            all_dropped += passed
        expect(totals.startswith(f"css_sheets={len(made) + 1} css_failed=0 ".encode()) and
               totals.endswith(f" css_rules={all_rules} css_declarations={all_declarations} "
                               f"css_dropped={all_dropped}".encode()),
               f"book.epub: the totals are {totals!r}")
        expect(dropped == expected_dropped,
               "book.epub: what bn-css drops, by kind and text, differs from what the second reading drops: "
               f"{sorted(set(dropped.items()) ^ set(expected_dropped.items()))[:6]}")
        # The tool also counts the book's font-family values, by how it
        # classified them and by kind of face.
        faces_expected = {key: 0 for key in ("css_families", "css_families_keyword", "css_families_name",
                                              "css_families_unclassed", "css_families_serif", "css_families_sans",
                                              "css_families_mono", "css_families_script", "css_families_other")}
        unclassed_expected: dict[bytes, int] = {}
        for written in faces:
            kind, how = class_of_families(written, known)
            faces_expected["css_families"] += 1
            faces_expected["css_families_" + kind] += 1
            faces_expected["css_families_" + {"keyword": "keyword", "name": "name", "-": "unclassed"}[how]] += 1
            if how == "-":
                names = families(written).translate(ESCAPES).encode("latin-1")
                unclassed_expected[names] = unclassed_expected.get(names, 0) + 1
        expect(faces_said == faces_expected and unclassed == unclassed_expected,
               f"book.epub: of its font-family values bn-css reports {faces_said}, unclassed {unclassed}; the second "
               f"computation has {faces_expected}, {unclassed_expected}")
        expect(faces_expected["css_families"] >= 12 and faces_expected["css_families_unclassed"] >= 2 and
               all(faces_expected["css_families_" + kind] for kind in ("serif", "sans", "mono", "script", "other")),
               f"book.epub: its sheets have too few kinds of font-family to test much: {faces_expected}")
        # The rule table keeps each rule that has a selector and a declaration
        # that the cascade reads for it. For a selector of `::before` or
        # `::after`, the cascade reads only `content`. For any other selector,
        # it reads every other property.
        kept_rules = kept_selectors = 0
        for name, data in list(made.items()) + [("../Capitals.CSS", b"P { MARGIN: 0 }")]:
            rules: list[dict] = []
            read_css(data, rules)
            for rule in rules:
                generates = any(selector["pseudo"] in ("before", "after") for selector in rule["selectors"])
                styles = any(selector["pseudo"] not in ("before", "after") for selector in rule["selectors"])
                if any(generates if declared == "content" else styles for declared, _, _ in rule["declarations"]):
                    kept_rules += 1
                    kept_selectors += len(rule["selectors"])
        expect(table.get("css_table_rules") == kept_rules and table.get("css_table_selectors") == kept_selectors and
               table.get("css_table_left_out") == 0 and table.get("css_table_sheets_left_out") == 0 and
               0 < table.get("css_table_names", 0) < kept_selectors * 3 and table.get("css_table_bytes", 0) > kept_rules * 8,
               f"book.epub: bn-css reports the table {table}; the second reading keeps {kept_rules} rules and "
               f"{kept_selectors} selectors")

        expect(subprocess.run([tool, "rules", str(work / "no-such-file.css")], capture_output=True,
                              check=False).returncode == 1, "a missing file should be rejected")
        expect(subprocess.run([tool], capture_output=True, check=False).returncode == 2,
               "no arguments should be rejected")
    except Failure as failure:
        print(f"FAILED: {failure}", file=sys.stderr)
        return 1
    print(f"bn-css agrees with the second reading: {lines} lines of {len(made)} sheets, {rounds} damaged sheets, "
          f"a style attribute, {family_rounds} font-family values and a book")
    return 0


if __name__ == "__main__":
    sys.exit(main())
