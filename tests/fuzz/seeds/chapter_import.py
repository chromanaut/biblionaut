"""The seeds of the fuzz target chapter_import
(tests/fuzz/chapter_import_fuzz.cpp).

Its input: byte 0 (the bytes per read, the memory for the parser and for the
rule table, and the book's language), byte 1 (where reading the document fails,
and which write to storage fails), then the book's files, separated by zero
bytes. A file is its path, a line feed, and its contents.
"""

from __future__ import annotations

from .registry import write


def import_page(body: str, html: str = "") -> str:
    return (f"<!DOCTYPE html PUBLIC '-//W3C//DTD XHTML 1.1//EN' 'xhtml11.dtd'>\n<html{html}><head><title>A page</title>"
            f"<link rel='stylesheet' href='book.css'/></head><body>{body}</body></html>")


def make() -> None:
    sheet = ("p { margin: 0; text-indent: 1em } .f::first-letter { float: left; font-size: 3em; font-weight: bold }\n"
             ".r::first-letter { font-size: 2em } .d { float: left; font-size: 3em } .gone { display: none }\n"
             ".in { display: inline } .sc { font-variant: small-caps } .big { font-size: 1.5em }\n"
             "code { font-family: monospace } .c { text-align: center; width: 60%; margin: 1em auto }\n"
             ".pb { page-break-before: always }\n")

    def seed(name: str, body: str, choices: int = 0, failing: int = 0, html: str = " xml:lang='en'",
             sheets: str = sheet, document: str | None = None, other: str | None = None) -> None:
        files = {"text/chapter.xhtml": import_page(body, html) if document is None else document,
                 "text/book.css": sheets}
        if other is not None:
            files["text/other.xhtml"] = other
        book = b"\0".join(path.encode() + b"\n" + contents.encode() for path, contents in files.items())
        write("chapter_import", name, bytes([choices, failing]) + book)

    space = ("<p>  Runs  of \t white\n   space are <b>  one </b> space,<i> </i>set as <u>the first </u> <b>of them</b> "
             "is. </p><p>None<span> </span>at a line's end <br/>  or its start, <b> </b> nor at the block's <i>end </i> "
             "</p><p><br/>After an empty line.<br/><br/>Two line ends.<br/></p><div><br/></div><div> <br/> </div>"
             "<p>A soft hy&#173;phen, a no-break&#160;space and&nbsp;a named one, and&#32;a numbered space.</p>"
             "<p>&nbsp;</p><p>caf&eacute; &mdash; &ldquo;quoted&rdquo; &hellip; &amp; &lt;tag&gt; &nosuchname; &Eacute;</p>")
    written = ("<pre>\n  first line, indented\n    second\tline\n\n  after an empty one\n</pre><pre>one line</pre>"
               "<pre>  </pre><pre>\n\n</pre><pre>   <b>bold after held white space</b>  <i>and</i>\n</pre>"
               "<div><pre class='in'>  inline, as written  </pre> then  combined  <pre class='in'>  and  again</pre></div>"
               "<p>Before <pre class='in'>   x   </pre>   after, <pre class='in'>y</pre>   <pre class='in'>  z</pre></p>"
               "<pre>" + " " * 70 + "more than is held</pre><pre><br/>  after a line end</pre>"
               "<pre>  <img src='a.png' alt='p'/>  </pre><pre>a<span id='in-pre'>  </span>b</pre>"
               "<pre>   <div>in a block</div>   </pre>")
    ids = ("<h2 id='one'>Ids</h2><p id='p2'>An id <a id='a1'/>in a line, <span id='s1'>on a span</span>, "
           "<a name='named'>by a name</a>, <a id='both' name='not-this'>both</a>, <a id=''>none</a>, at the end"
           "<a id='at-end'/></p><a id='between'/><p class='gone' id='hidden'>Not shown <span id='in-hidden'>at all"
           "</span></p><p>After white space <b id='after-space'>here</b> and <span id='x1'/><span id='x2'/>two together."
           "</p><p id='" + "i" * 255 + "'>A long id.</p><p id='" + "j" * 256 + "'>One too long.</p>"
           "<p>A picture <img src='a.png' alt='a small picture'/> in a line, <img src='b.png'/> one with nothing said, "
           "<img class='gone' src='d.png' alt='hidden'/> one hidden.</p><div><img src='e.png' alt='ab" + "é" * 127 +
           "'/></div><div> <img src='f.png' alt='alone'/> </div><hr id='rule'/><i>Text in no block</i><a id='last'/>")
    set_as = ("<p>English, <span xml:lang='fr'>fran&ccedil;ais, <i xml:lang='la'>lingua latina</i>, encore</span>, "
              "<span lang='EN'>the book's own</span>, <span xml:lang='de'> </span>and "
              "<span xml:lang='el'>&epsilon;&lambda;&lambda;&eta;&nu;&iota;&kappa;&#940;</span>.</p>"
              "<p xml:lang='fr'>Tout en fran&ccedil;ais.</p><p>Plain, <b>bold, <i>bold italic,</i></b> "
              "<span class='sc'>small capitals</span>, x<sup>2</sup>, H<sub>2</sub>O, <span class='big'>bigger</span>, "
              "<code>code</code>, <u>under<b>lined</b></u>.</p><h2 class='big'>A <small>heading</small></h2>")
    capitals = ("<p class='f'>The first letter.</p><p class='f'>&ldquo;Quoted.</p><p class='f'>&ldquo;&lsquo;Two marks.</p>"
                "<p class='f'>&ldquo;&lsquo;&rsquo;Three.</p><p class='f'>1900.</p><p class='f'>&hellip;neither.</p>"
                "<p class='f'> <b> W</b>hite space.</p><p class='f'>&ldquo;<b>M</b>ark apart.</p>"
                "<p class='f'><img src='i.png' alt='I'/>A picture.</p><p class='f'><br/>A line end.</p>"
                "<p class='f' id='l'><a id='il'/>&ldquo;<a id='am'/>An id.</p><p class='f'>&Eacute;cole, &Omega;.</p>"
                "<p class='f'>&#1046;ivago.</p><p class='f'>&times; no.</p><p class='f'>I</p><p class='r'>Raised.</p>"
                "<div class='f'><p>The first block inside.</p><p>Not the second.</p></div>"
                "<p><span class='d'>T</span>he letter.</p><p><span class='d'>&ldquo;T</span>he mark.</p>"
                "<p><span class='d'>T </span>he space.</p><p><span class='d'>Th</span>e two.</p>"
                "<p><span class='d'>7</span> no.</p><p><span class='d'>&ldquo;</span>A mark.</p>"
                "<p><span class='d'></span>Nothing.</p><p><span class='d'><img src='j.png' alt='J'/></span>ust.</p>"
                "<p><img class='d' src='k.png' alt='K'/>Itself.</p><p><span class='d'><img src='l.png' alt='L'/>x</span>"
                "More.</p><p><span class='d'><img alt='" + "a" * 70 + "'/></span>Long.</p>"
                "<p><span class='d' id='od'>D<a id='id'/></span>ropped.</p><p><span class='d'>E<br/></span>Line end.</p>"
                "<p><span class='d'><b>&ldquo;</b>G</span>Apart.</p><div><span class='d'>H<p>A block inside.</p></span>"
                "</div><p><span class='d'>&#7842;</span> and <span class='d'>&#7944;</span>.</p>"
                # Floated blocks that hold one picture: some before a paragraph
                # that takes the picture as its drop cap, and others before
                # blocks that do not.
                "<div class='d' id='fb'><img src='a.png' alt='A' id='fp'/></div><a id='be'/><p id='ta'>LICE.</p>"
                "<div class='d'> <img alt='&#8220;C'/> </div> <div>URIOUSER.</div>"
                "<div class='d'><img alt='&#8220;&#8216;&#8217;T'/></div><p>Three marks.</p>"
                "<div class='d'><img alt='Gryphon'/></div><p>A word.</p><div class='d'><img alt='B'/></div>"
                "<h3 id='ha'>A heading.</h3><div class='d'><img alt='E'/></div><p><img alt='x'/>A picture.</p>"
                "<div class='d'><img alt='G'/></div><p class='f'>A first letter.</p><div class='d'><img alt='I'/>"
                "</div><p class='d'>Floated.</p><div class='d'><img alt='J'/></div><table><tr><td>A cell.</td></tr>"
                "</table><div class='d'><a href='#l'><img alt='L'/></a></div><p>A link.</p>"
                "<div class='d'><img alt='O'/></div><div class='d'><img alt='P'/></div><p>NLY the second.</p>"
                "<div class='d'><img alt='R'/>x</div><p>Text beside it.</p><div class='d'><img alt='Z'/></div>")
    blocks = ("<h1>Heading</h1><p class='c'>Centred</p><ol start='4'><li>Four</li><li><p>Five</p><p>Again</p></li></ol>"
              "<ul><li>One<ul><li>Inside</li></ul></li></ul><blockquote><p>Quoted</p></blockquote><hr/>"
              "<table><tr><th>Head</th><td>Cell <p>and a paragraph</p></td></tr></table><p dir='rtl'>Right to left</p>"
              "<div class='pb'><p>On a new page</p></div><div style='float: right'>Floated</div>"
              "<h3>Kept with the next</h3><p class='gone'>Nothing</p><p hidden=''>Nor this</p>"
              "<p>Before <span class='gone'> hidden </span> after.</p>"
              "<hr>Inside <b id='in-rule'>a rule</b><br/><img alt='r'/> </hr>")

    # A sheet that removes styles: from every paragraph, where that changes
    # nothing, and from text that an element made bold, italic, or raised.
    is_not = ("<p>Plain, <b class='n'>not bold</b>, <i class='n'>not italic</i>, x<sup class='l'>2</sup>, "
              "<b>and bold all the same</b>.</p><h2 class='n'>Nor a heading</h2><p class='f n'>Nor a first letter.</p>"
              "<p style='font-weight: 400'>Nor by <b style='font-style: inherit'>its own</b> style.</p>")
    not_sheet = (sheet + "p, .n { font-weight: normal; font-style: normal; font-variant: normal }\n"
                 ".l { vertical-align: baseline } .n::first-letter { font-weight: 300 }\n")

    pictures = ("<p>x<img src='a.png'/><img src='../pictures/b.jpg'/><img src='/c%20d.svg#part'/><img src='e.gif?x'/>"
                "<img src='https://example.com/a.png'/><img src='data:image/png;base64,AA'/><img src=''/><img/></p>"
                "<p>x<img width='300' height='200.5'/><img width='50%' height=' 12px '/><img width='12PX' height='.25'/>"
                "<img width='auto' height='1e3'/><img width='99999999' height='2.0625%'/><img class='c' width='7'/>"
                "<img style='width: 10em; height: 3em' width='1' height='2'/></p>"
                "<p>x<svg><image href='a.png'/><image xlink:href='b.png' width='600' height='800'/>"
                "<svg:image svg:href='a.png'/><IMAGE href='a.png'/><image/></svg></p>"
                "<div><img src='a.png' alt='alone'/></div><div> <a id='b'/> <b><img src='a.png'/></b> <a id='a'/> </div>"
                "<figure><img src='a.png'/><figcaption>A caption</figcaption></figure><pre><img src='a.png'/></pre>"
                "<p><img src='a.png'/>, text</p><p><img src='a.png'/><a id='m'/>g</p><p><img src='a.png'/><br/></p>"
                "<p><img src='a.png'/><img src='a.png'/></p><h2><img src='a.png'/></h2><ul><li><img src='a.png'/></li></ul>"
                "<pre>  <img src='a.png'/></pre><p class='f'><img src='a.png'/></p>"
                "<p><span class='d'><img src='a.png'/></span></p><div><img src='a.png'/><span class='gone'>x</span></div>")

    # The importer puts a picture that is alone on a line of a paragraph or a
    # heading into a separate block. Here are such pictures on the first line,
    # between lines, and on the last line, with ids and links around them. Other
    # pictures stay in their lines, because they share the line, or because the
    # block is of another kind.
    on_lines = ("<h2 class='pb' id='h'><a id='i'/><img src='a.png' alt='a headpiece'/><br/><br/>A TITLE</h2>"
                "<h3><img src='a.png'/> A caption<br/>NOT ALONE</h3><h3> <img src='a.png'/> <br/> </h3>"
                "<p class='c'>Before.<br/><a id='j'/> <img src='a.png'/> <a id='k'/> <br/><a id='l'/>After.</p>"
                "<p>Text, then<br/><img src='a.png'/></p><p><img src='a.png'/><br/><img/><br/><img src='a.png'/><br/>"
                "<a id='m'/></p><p><br/><img src='a.png'/><br/>x</p><p class='pl'>One\n<img src='a.png'/>\nTwo</p>"
                "<p>One<br/><img src='a.png'/> and text<br/><img src='a.png'/><img src='a.png'/><br/>x <img/><br/>x"
                "<br/><i><img src='a.png'/></i></p><p>In a link<br/><a href='#h'><img src='a.png'/></a><br/>stays.</p>"
                "<p><a href='#h'><img src='a.png'/></a><br/>After.</p><p><a href='#h'><img src='a.png'/><br/>On.</a></p>"
                "<p>Opens after<br/><img src='a.png'/><a href='#h'><br/>and holds this.</a></p>"
                "<p><img src='a.png'/><br/><a href='#h'></a><a id='n'/></p><p class='f'>First<br/><img/><br/>x</p>"
                "<p><span class='d'>F</span>loated<br/><img src='a.png'/><br/>on.</p><p class='f'><img/><br/>x</p>"
                "<ul><li>An item<br/><img src='a.png'/><br/>stays.</li></ul><table><tr><td><p>A cell<br/><img/><br/>"
                "stays.</p></td></tr></table><pre>As written\n<img src='a.png'/>\nstays.<br/><img/><br/>  goes.</pre>"
                "<div class='d'><img src='a.png' alt='A'/></div><p>FTER a capital<br/><img src='a.png'/><br/>on.</p>"
                "<div class='d'><img src='a.png' alt='S'/><br/></div><p>A line end beside it.</p>")

    links = ("<p>See <a href='notes.xhtml#n1'>a note</a>, <a href='#one'>this one</a>, <a href='https://example.com/'>"
             "out</a>, <a href='../other.xhtml'>another</a>, <a href=''>none</a>, <a href=' #x '>spaced</a>.</p>"
             "<p>a<a epub:type='noteref' href='#n1'>1</a> b<a role='doc-noteref' href='#n2'>2</a> c<sup><a href='#n3'>"
             "3</a></sup> <a href='#x'>outer <a href='#y'>inner</a> on</a> <a href='#x'></a></p>"
             "<a href='#one'><p>Around blocks.</p><p>The second.</p></a>"
             "<div><a href='#p'><img src='a.png' alt='alone'/></a></div><p>In a line <a href='#q'><img src='a.png'/>"
             "</a>.</p><p class='f'><a href='#c'>The</a> letter.</p><p class='f'>&ldquo;<a href='#c'>T</a>he mark.</p>"
             "<p class='f'><a href='#c'>&ldquo;</a><a href='#d'>A</a>nother.</p><p><span class='d'><a href='#e'>A</a>"
             "</span>nd.</p><p><a href='#" + "p" * 256 + "'>too long</a> <a href='#" + "p" * 255 + "'>kept</a></p>"
             "<aside epub:type='footnote' id='n1'><p>The note.</p><p>Its second paragraph.</p></aside>"
             "<ol epub:type='endnotes'><li epub:type='endnote footnote' id='n2'><p>An endnote.</p></li></ol>"
             "<div role='doc-footnote' id='n3'>A note by its role.</div>")

    seed("white-space-and-names", space)
    seed("links", links)
    seed("a-link-around-many-blocks", "<a href='#" + "n" * 255 + "'>" + "<hr/>a" * 1200 + "</a>")
    seed("pictures", pictures)
    seed("pictures-a-byte-at-a-time", pictures, choices=3)
    seed("pictures-alone-on-a-line", on_lines, sheets=sheet + ".pl { white-space: pre-line }\n")
    seed("pictures-alone-on-a-line-a-byte-at-a-time", on_lines, choices=3,
         sheets=sheet + ".pl { white-space: pre-line }\n")
    seed("as-written", written)
    seed("as-css-says", "<p class='pw'>  kept  as\nwritten  </p><pre class='n'>  collapsed\n  again </pre>"
         "<p class='nw'>no  wrap\nhere</p><address>\n\n  Line  one, \n  line two.\n\n  After an empty line.\n"
         "</address><p class='pl'>a <i>\n</i> b<span class='n'>\nc</span>\n<b class='pw'> d </b><br/>\ne</p>"
         "<div class='pl'>\n<p>\ninside\n</p>\n</div>",
         sheets=sheet + ".pw { white-space: pre-wrap } .pl { white-space: pre-line } .n { white-space: normal }\n"
         ".nw { white-space: nowrap } address { white-space: pre-line }\n")
    seed("moved-up-and-down", "<p>x<sup>2</sup> H<sub>2</sub>O<sup><a href='#n1'>1</a></sup> <span class='u'>up "
         "<span class='d'>back <i class='d'>down</i></span></span> <sub class='u'>back</sub></p>"
         "<p class='u'><span class='u'>a block is not moved</span></p>",
         sheets=sheet + "sub, sup { vertical-align: baseline; position: relative } sup { top: -0.5em }\n"
         "sub { bottom: -0.25em } .u { position: relative; top: -2px } .d { position: relative; bottom: -10% ; "
         "top: 0.2em }\n")
    seed("cased", "<p class='u'>stra\u00dfe <span class='n'>as written</span> \u01c6 \u0390</p>"
         "<p class='l'>\u0391\u03a3 HELLO \u0130</p><p class='c'>don't jean-paul 3rd (hello) <i>wor</i>ld two<br/>"
         "lines <span class='g'>hidden </span>x<span class='n'> no</span>t</p><p class='c f'>first letter</p>",
         sheets=sheet + ".u { text-transform: uppercase } .l { text-transform: lowercase } .g { display: none }\n"
         ".c { text-transform: capitalize } .n { text-transform: none } .f::first-letter { float: left }\n")
    seed("letters-apart", "<p class='s'>one <i>two</i> <span class='n'>three</span> <span class='t'>four</span></p>"
         "<h1>A heading</h1><p class='s f'>first letter</p><p class='w'>thought</p>"
         "<p class='s'>* &#160; * <i>&#8226;</i><br/>&#8212; * word *</p><h1>&#10086; I &#10086;</h1>"
         "<p class='s'>&#8220;* quoted</p><p class='s'><a href='#n1'>* note</a></p><pre class='s'>* *\n - a</pre><p class='s'>#1</p>",
         sheets=sheet + ".s { letter-spacing: 0.2em } .n { letter-spacing: normal } .t { letter-spacing: -1px }\n"
         "h1 { font-size: 2em; letter-spacing: 0.12em } .w { letter-spacing: 4em }\n"
         ".f::first-letter { float: left; font-size: 3em; letter-spacing: 0.1em }\n")
    seed("ids-and-pictures", ids)
    seed("how-text-is-set", set_as, choices=1 << 6)
    seed("what-text-is-not", is_not, sheets=not_sheet)
    seed("capitals", capitals)
    # Combining marks on a first letter, on a floated letter, and in a long
    # paragraph without spaces. Each mark directly follows its letter, so the
    # target can check where the importer cuts (MarksFollowLetters()). The "xx"
    # shifts the long paragraph, so that a mark is at the first place where the
    # importer may cut between two characters.
    marked = ("\u1ecc\u0301l\u00e1.", "\u201c\u0410\u0301.", "\u201c\u2018\u0410\u0301.", "Q\u0323\u0301\u0302.", "\u0410\u0301")
    seed("letters-with-marks", "".join(f"<p class='{name}'>{text}</p>" for name in ("f", "r") for text in marked) +
         "<p><span class='d'>\u0410\u0301</span>.</p><p><span class='d'>\u201cQ\u0323\u0301</span>.</p><p>xx" +
         "q\u0323\u0301" * 1700 + "</p>")
    seed("blocks", blocks)
    seed("nested-and-empty-items-and-places-to-break",
         "<ol><li><ul><li><ol><li><ul><li><ol><li>Five deep</li></ol></li></ul></li></ol></li></ul></li><li></li>"
         "<li> <span></span> </li><li><hr/></li><hr style='display: list-item'/><li style='list-style-type: none'/>"
         "</ol><div dir='rtl'><ul><li><ol><li>Right to left</li></ol></li></ul></div>"
         "<p>A long<wbr/>word<wbr/>with places<wbr>to</wbr> break.</p><p>Pick <select><option>one</option>"
         "<optgroup label='more'><option>two</option></optgroup></select> now.</p>")
    seed("tables", "<table><td>Outside a row</td><thead><tr><th colspan='2'>Two wide</th><th rowspan='3'>High</th></tr>"
         "</thead><tbody><tr><td rowspan='2'>Two high<p>A paragraph</p></td><td>Beside</td></tr><tr><td colspan='x'>"
         "No number<td>in a cell</td></td></tr></tbody><tr><td><table><tr><td>Inner</td></tr></table>After</td></tr>"
         "</table>" + "<table><tr><td>Deep" * 6 + "</td></tr></table>" * 6 +
         "<table><tr><td colspan='64'>Wide</td><td rowspan='2'>Past</td></tr><tr><td>Below</td></tr></table>")
    rules_sheet = ("hr.space { border: none; height: 2em } hr.break { border: none; border-top: 1px solid; width: 25%; "
                   "margin: 1em auto } hr.under { border-style: none none solid } hr.zero { border-width: 0 } "
                   "hr.same { border: inherit } .boxed { border-bottom: 2px dotted } HR.caps { border-top: thick }\n")
    rules = ("<p>Before.</p><hr/><hr class='space'/><hr class='break'/><hr class='under'/><hr class='zero'/>"
             "<hr class='same'/><p class='boxed'>A box.</p><HR class='caps'/><div class='boxed'><hr/></div><p>After.</p>")
    seed("rules-as-lines-and-as-space", rules, sheets=rules_sheet)
    keeping = (".t { page-break-inside: avoid } .j { page-break-before: avoid } .l { display: block } .d { float: left } "
               ".m { width: 60%; margin: 0 auto } p:first-child { text-indent: 0 }\n")
    seed("blocks-kept-with-the-one-before",
         "<h2><span class='l'>Two</span><span class='l'>lines</span></h2><div class='d'><img alt='K'/></div><p>ept.</p>"
         "<div class='t'><p>One</p><p>two<br/><img alt='alone'/><br/>three</p></div><p class='j'>Four</p>"
         "<div class='m'>Centered<p style='/* a; */ margin-left: 1em; text-/**/align: right'>and in it</p></div>"
         "<section class='t'><p>Before.</p><p class='j'>" + "Long. " * 200 + "</p></section>", sheets=keeping)
    # Quotations: in several languages, nested, opened and closed in different
    # blocks, emptied, without marks, and around a first letter, a picture, and
    # a line end.
    quoting = (sheet + ".o::before { content: open-quote } .c::after { content: close-quote } .n { quotes: none }\n"
               ".a { quotes: auto } .e q::before, .e q::after { content: '' } q.no::before { content: no-open-quote }\n")
    quotations = ("<p>He said <q>go <q>now</q></q>.</p><p xml:lang='fr'><q>Oui <q lang='de-CH'>ja <q>nein</q></q></q></p>"
                  "<p xml:lang='ja'><q>A</q></p><div class='o'><p>Opens</p></div><p class='c'>closes</p>"
                  "<p class='c'>closes nothing</p><p class='n'><q>none <span class='a'><q>auto</q></span></q></p>"
                  "<p class='e'>&ldquo;<q>emptied</q>&rdquo;</p><p class='f'><q>Quoted first letter.</q></p>"
                  "<p><q><img src='a.png'/><br/></q><q/><q class='gone'>x</q><q class='no'>y</q></p>"
                  "<p>" + "<q>" * 40 + "deep" + "</q>" * 40 + "</p>")
    seed("quotations", quotations, sheets=quoting)
    seed("quotations-a-byte-at-a-time", quotations, choices=3, sheets=quoting)
    seed("empty-quotations-as-close-as-they-come", "<p>" + "<q/>" * 600 + "</p>", sheets=quoting)
    seed("a-byte-at-a-time", space + capitals[:1200], choices=3)
    seed("seven-bytes-at-a-time", written + set_as, choices=2 | (2 << 6))
    seed("three-hundred-bytes-at-a-time", ids, choices=1 | (3 << 6))
    seed("a-parser-with-little-memory", ids, choices=3 << 2)
    seed("a-table-with-room-for-little", capitals, choices=2 << 4)
    seed("a-table-with-room-for-next-to-nothing", capitals, choices=3 << 4)
    seed("a-document-that-fails-in-its-head", space, failing=4)
    seed("a-document-that-fails-part-way", space, failing=30)
    seed("storage-that-fails-at-once", blocks, failing=1 << 6)
    seed("storage-that-fails-at-its-third-write", "<p>Words of a paragraph, and more of them.</p>" * 200, failing=2 << 6)
    seed("storage-that-fails-at-its-ninth-write", "<hr/>a" * 1500, failing=3 << 6)
    seed("blocks-as-close-as-they-come", "<div class='c pb'>" + "<hr/>a" * 1200 + "</div>")
    seed("a-long-paragraph", "<p>" + "words and more words — " * 300 + "</p><pre>" + "as written  \n" * 300 + "</pre>")
    seed("deeper-than-is-kept", "<p>" + "<span>" * 40 + "deep" + "</span>" * 40 + "</p>")
    seed("many-languages", "".join(f"<p xml:lang='l{n}'>Language {n}.</p>" for n in range(20)))
    seed("not-xml-part-way", "<p id='a'>The first.</p><p>The second, <b>and  <<< no more")
    # Reversed lists. For one without a `start`, the importer reads the document
    # twice. The last seed has such a list in a document that stops being XML.
    reversed_list = ("<p id='a'>Before <a href='#a'>a link</a> and <img src='a.png' alt='a picture'/>.</p>"
                     "<ol reversed=''><li>Three</li><li value='7'>Seven</li><li>Six<ol reversed=''><li>Own</li></ol>"
                     "</li></ol><ol reversed='reversed' start='1'><li>One</li><li>Zero</li></ol><p>After</p>")
    seed("a-reversed-list", reversed_list)
    seed("a-reversed-list-seven-bytes-at-a-time", reversed_list, choices=2)
    seed("a-reversed-list-and-not-xml-part-way", "<ol reversed=''><li>Two</li><li>One</li></ol><p>And <<< no more")
    # Drawings, of which the importer writes only the pictures.
    seed("drawings", "<p>Before <svg><desc>What it shows</desc><text>A <tspan>label</tspan></text><g>"
                     "<image href='a.png' alt='a'/></g></svg> after.</p><div><svg><path d='M 0 0 L 1 1'/></svg></div>"
                     "<div><svg>\n<image xlink:href='b.png'/>\n</svg></div><pre><svg>  <text>t</text><br/><hr/></svg>"
                     "as written</pre>")
    # A table with room for the rules that the document can use, but not for all
    # of the rules.
    unused = "".join(f".u{n}, div > #v{n} {{ margin-left: {n}px; width: 2em }}\n" for n in range(60))
    seed("more-rules-than-the-table-has-room-for",
         "<h2>One</h2><p class='f'>After it, <b class='big'>big</b>.</p><p class='gone u7'>Hidden.</p>"
         "<div><p id='last'>The last, <code>as code</code>.</p></div>",
         choices=0x10, sheets=unused + sheet + "#last { text-align: right } h2 + p { text-indent: 0 }\n")
    # Even the largest table runs out of nodes at the 256th distinct ancestor.
    ancestors = "".join(f"a{n} p {{ margin-top: 1px }}\n" for n in range(256))
    seed("more-than-255-nodes", "<p>Text.</p>", choices=0x10, sheets=ancestors)
    # Each paragraph has long attributes from the document type, and the rules
    # search them for so long that a paragraph ends a step.
    long = "a" * 900
    seed("elements-that-are-each-a-steps-work", "",
         document=f"<!DOCTYPE html [<!ATTLIST p a:t CDATA '{long}' b:t CDATA '{long}' c:t CDATA '{long}b'>]>"
                  "<html><head><link rel='stylesheet' href='book.css'/></head><body>"
                  "<p>One <i>and</i><p/><p>two<p>three<br/></p></p></p></body></html>",
         sheets=("[*|t*=" + "a" * 100 + "b]") * 8 + "{ margin-top: 1em }\n" + (("[*|t*=" + "a" * 100 + "b]") * 8 + "{}\n") * 4 +
                (("[*|t*=" + "a" * 100 + "b]") * 8 + "{ text-indent: 0 }\n") * 5)
    # A paragraph that needs more tests of its attributes than the cascade
    # makes. In the first book, nearly all of these tests are for rules that the
    # document cannot use, and the table has no room for every rule. The cascade
    # then makes other tests with only the usable rules than with all of them.
    attributes = (f"<!DOCTYPE html [<!ATTLIST p a:t CDATA '{long}' b:t CDATA '{long}' c:t CDATA '{long}b'>]>"
                  "<html><head><link rel='stylesheet' href='book.css'/></head><body>"
                  "<p>One <q>and</q></p><div>two</div></body></html>")
    seed("more-tests-of-an-element-than-are-made-for-rules-it-cannot-use", "", choices=0x10, document=attributes,
         sheets="[*|t] q { font-style: italic }\n" + unused +
                "".join("[*|t*=aab]" * 7 + f"[*|t^={'a' * (n + 1)}] .u{n} {{ margin-top: 1em }}\n" for n in range(60)))
    seed("more-tests-of-an-element-than-are-made", "", document=attributes,
         sheets="[*|t] { text-indent: 0 } p { text-align: center }\n" + ("[*|t*=aab]" * 8 + "{ margin-top: 1em }\n") * 60 +
                ("[*|t*=aab]" * 8 + " q { font-style: italic }\n") * 2)
    seed("not-xml-at-all", "", document="This is not XML at all. <")
    seed("nothing-in-it", " <div> <p></p> </div> ")
    seed("no-sheet", "", document="<html><body><p>Text <b>here</b>.</p></body></html>")
    seed("its-own-style", "", document="<html><head><style>p { text-align: center } b { display: block }</style></head>"
                                       "<body><p>One <b>two</b> three</p></body></html>")
    # A second chapter, which the target imports before the first with the same
    # importer. In three books, it stops being XML inside open elements: a list
    # with a heading, a hidden element, or a table with a drawing. The last two
    # are nested deeper than the first chapter goes, because its elements would
    # otherwise close them. In the other books, the second chapter has its own
    # sheet, more rules than the table has room for, or reversed lists.
    #
    # `stop` has an attribute twice, a mistake that the parser does not repair.
    stop = "<i lang='' lang=''>"
    after = ("<p>One <b>two</b> <i lang='la'>tres</i>.</p><ol><li>Four</li></ol><p class='f'><img src='a.png'/>Five.</p>"
             "<table><tr><td>Six</td><td>Seven</td></tr></table>")
    seed("after-a-chapter-that-is-not-xml-part-way", after,
         other=import_page("<ol start='7'><li><h1 class='f' xml:lang='fr'><b><a href='#x' id='x'>Un " + stop))
    seed("after-a-chapter-that-stops-in-a-hidden-element", after,
         other=import_page("<p>Shown.</p>" + "<div>" * 9 + "<div class='gone'><p>Hidden, " + stop))
    seed("after-a-chapter-that-stops-in-a-table-and-a-drawing", after,
         other=import_page("<div>" * 9 + "<table><tr><td>One</td></tr><tr><td><p>Two <svg><g><text>three " + stop))
    seed("after-a-chapter-with-a-sheet-of-its-own", after,
         other="<html><head><style>p, li { text-align: right; font-style: italic } b { display: none }</style>"
               "<link rel='stylesheet' href='book.css'/></head><body><pre>As written</pre><p>One <b>two</b></p></body></html>")
    seed("after-a-chapter-that-filled-the-table", after, choices=0x10, sheets=unused + sheet,
         other=import_page("<p class='u1 f'>One.</p><div><p id='v3'>Two.</p></div>", " xml:lang='de'"))
    seed("after-a-chapter-with-lists-that-count-down", "<ol reversed=''><li>Two</li><li>One</li></ol>" + after,
         other=import_page("<ol reversed=''><li>Three</li><li>Two</li><li>One</li></ol>" * 2))
    # Pictures whose sizes the chapter records: enough to include every kind of
    # size, and some shown twice.
    sizes = "".join(f"<p>x<img src='p{n}.png'/><img src='p{n // 3}.png' alt='again'/></p>" for n in range(48))
    seed("pictures-of-many-sizes", sizes)
    seed("pictures-of-many-sizes-after-another-chapter", sizes, other=import_page("<img src='p1.png'/><img src='q.png'/>"))
    seed("more-pictures-than-have-sizes", "".join(f"<img src='{n}'/>" for n in range(700)))
    write("chapter_import", "nothing", b"")
    write("chapter_import", "no-document", bytes([0, 0]) + b"book.css\np { margin: 0 }")
