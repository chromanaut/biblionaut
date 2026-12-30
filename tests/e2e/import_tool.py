#!/usr/bin/env python3
"""End-to-end test of `bn-bundle import`, and so of the chapter importer
(epub/chapter_import.h).

The tool imports the chapters of a book with the firmware's code, and `bn-bundle
chapter` prints each chapter's segment. The test compares that output, line for
line, with a second implementation in Python (`Chapter` in
reference/chapter.py), which shares no code with the firmware. The second
implementation gets only the list of known font names from `bn-css`.

The book has a document that exercises every rule of importing, the document of
blocks_tool.py, and random documents with random style sheets. It also has
documents that become invalid partway, a file that is not XML, a picture in the
spine, and a chapter whose file is missing.

usage: import_tool.py BN_BUNDLE BN_CSS WORK_DIR
"""

from __future__ import annotations

import random
import re
import shutil
import sys
import xml.parsers.expat
from pathlib import Path
from urllib.parse import quote

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.dont_write_bytecode = True  # Or Python leaves compiled copies of the tests' scripts beside them.

import blocks_tool  # noqa: E402
import jpeg_tool  # noqa: E402
import png_tool  # noqa: E402
import sheets_tool  # noqa: E402
import styles_tool  # noqa: E402
from reference.chapter import NO_PICTURE, PICTURE_TYPES, REASONS, Chapter, picture_size  # noqa: E402
from reference.css import known_families  # noqa: E402
from reference.sheets import OWN_STYLE, Book  # noqa: E402
from support import Failure, expect, run  # noqa: E402

# ---- The documents and the style sheet.

SHEET = b"""p { margin: 0; text-indent: 1em } .first::first-letter { float: left; font-size: 3em; font-weight: bold }
.raised::first-letter { font-size: 2em; font-style: italic } .drop { float: left; font-size: 3em }
.gone { display: none } .inl { display: inline } .sc { font-variant: small-caps } .big { font-size: 1.5em }
code { font-family: monospace } h2 { font-size: 2em } .u { text-decoration: underline }
.not { font-weight: normal; font-style: normal; font-variant: normal } .level { vertical-align: baseline }
.sized { width: 20px; height: 50% } .half { height: 3em } .up { vertical-align: super }
.plainq::before, .plainq::after { content: "" } .noq { quotes: none } .yesq { quotes: auto }
.opens::before { content: open-quote } .closes::after { content: close-quote } .deeper::before { content: no-open-quote }
.pw { white-space: pre-wrap } .pl { white-space: pre-line } .nw { white-space: nowrap } .norm { white-space: normal }
.bs { white-space: break-spaces } .inh { white-space: inherit } address { white-space: pre-line }
.spaced { margin-top: 2em; text-indent: 3em; page-break-before: always }
.tu { text-transform: uppercase } .tl { text-transform: lowercase } .tc { text-transform: capitalize }
.tn { text-transform: none }
.ls { letter-spacing: 0.12em } .lsb { letter-spacing: 2px; font-size: 1.5em } .lsn { letter-spacing: normal }
.lst { letter-spacing: -0.05em }
.unseen { visibility: hidden } .seen { visibility: visible } .clear { opacity: 0 } .small0 { font-size: 0 } .px { font-size: 16px }
.d { float: left } .line { display: block } .together { page-break-inside: avoid } .join { page-break-before: avoid }
"""

LONG_ID = "i" * 255
TOO_LONG_ID = "j" * 256
LONG_ALT = "ab" + ("é" * 127)   # 256 bytes, which the importer cuts to 254 at a character boundary.

DOCUMENT = (
    """<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE html PUBLIC "-//W3C//DTD XHTML 1.1//EN" "http://www.w3.org/TR/xhtml11/DTD/xhtml11.dtd">
<html xmlns="http://www.w3.org/1999/xhtml" xml:lang="EN-gb"><head><title id="title">A title</title>
<link rel="stylesheet" type="text/css" href="import.css"/></head><body id="body">
<h2 id="one">White   space</h2>
<p id="p1">  Runs  of \t white
   space   are <b>  one </b> space,<i> </i>set as <u>the first </u> <b>of them</b> is.  </p>
<p>None<span> </span>at a line's end <br/>  or its start, <b> </b> nor at the block's <i>end </i> </p>
<p><br/>After an empty line.<br/><br/>Two line ends.<br/></p><div><br/></div><div> <br/> </div>
<p>A soft hy&#173;phen stays, a no-break&#160;space and&nbsp;a named one are not white space,
and&#32;a numbered space is, a&#13;return &#13;&#13; and&#9;a tab.</p><p>&nbsp;</p><p>&#160; &#160;</p>
<h2>Names</h2>
<p>caf&eacute; &mdash; &ldquo;quoted&rdquo; &hellip; &amp; &lt;tag&gt; &nosuchname; &Eacute;&eacute;</p>
<p>&nosuchname;</p><div>&nbsp;<p>&copy; 1900</p>&euro;</div>
<p>Composed: cafe\u0301, a&#x301;, e&#x302;&#x323;, A&#x30a;&#x301;, q\u0301; not across a tag: o<i>&#x308;</i>;
one already: \u2329x\u232a \u1f77 \u00ea&#x323;; marks out of order, \u064a\u0651\u064b.</p>
<h2>Case</h2>
<p class="tu">stra\u00dfe <span class="tn">as written</span> \u01c6 \u0390</p><p class="tl">\u0391\u03a3 HELLO \u0130</p>
<p class="tc">don't jean-paul 3rd (hello) l\u00b7l\u00ed <i>wor</i>ld two<br/>lines <span class="gone">hidden </span>x<span
class="tn"> no</span>t, mid<span class="tu">dle</span></p><p class="first tc">first letter</p>
<h2 class="ls">Spaced <span class="lsb">more</span> <span class="lsn">not <i class="lst">less</i></span></h2>
<p class="lst">closer together<span class="lst"> and the same</span></p>
<p class="ls">*\u00a0 * <i>*</i><br/>\u2022 <span class="lsb">\u2014\u00b7</span></p><h3 class="ls">\u2766 II \u2766</h3>
<p class="ls"><a href="#one">* note</a> * two</p><p class="ls">\u201c* quoted</p><p class="lsb">\u00a7 * (3)</p>
<pre class="ls">  **  *
 - x - y</pre><p class="ls">#1 *</p><h3 class="ls">.x</h3><p class="ls"><img alt="first"/> * <b>\u2014\u5b57 *</b></p><p>plain <span class="ls">* * *</span></p>
<p class="ls">one<br/><img alt="alone"/><br/>* after it</p><p class="first ls">* not a letter</p>
<p class="first ls">A* b</p><p class="first ls">\u201c* c</p>
<h2>As written</h2>
<pre>
  first line, indented
    second\tline

  after an empty one
</pre>
<pre>one line</pre><pre>  </pre><pre>

</pre><pre>   <b>bold after held white space</b>  <i>and</i>
</pre><div><pre class="inl">  inline, as written  </pre> then  combined  <pre class="inl">  and  again</pre></div>
<p>Before <pre class="inl">   x   </pre>   after, <pre class="inl">y</pre>   <pre class="inl">  z</pre></p>
<pre>"""
    + " " * 70
    + """more white space than is held</pre><pre><br/>  after a line end</pre><pre>  <img src="a.png" alt="p"/>  </pre>
<pre>a<span id="in-pre">  </span>b</pre>
<h2>As CSS says</h2>
<p class="pw">  kept  as
written  </p><p class="bs">break  spaces</p><pre class="norm">  collapsed
  again  </pre><pre class="nw">no  wrap
here</pre>
<address>
  Line ends  kept,
  spaces  collapsed.

  After an empty line.
</address>
<p class="pl"><br/>
After a br, <span class="pw">  kept  </span> and <i class="norm">a
b</i> <b class="inh">c
d</b> then
 <span class="norm">collapsed
</span>
</p><div class="pl"><p>
inside
</p> between
<p class="norm">a
b</p></div>
<h2>Ids</h2>
<p id="p2">An id <a id="a1"/>in a line, <span id="s1">on a span</span>, <a name="named">by a name</a>, <A name="capital">in capitals</A>,
<a id="both" name="not-this">both</a>, <a id="">none</a>, at the end<a id="at-end"/></p>
<a id="between"/><p class="gone" id="hidden">Not shown <span id="in-hidden">at all</span></p>
<p>After white space <b id="after-space">here</b> and <span id="x1"/><span id="x2"/>two together.</p>
<p id=\""""
    + LONG_ID
    + """\">A long id.</p><p id=\""""
    + TOO_LONG_ID
    + """\">One too long.</p>
<h2>Pictures</h2>
<p>A picture <img src="a.png" alt="a small picture"/> in a line, <img src="b.png"/> one with nothing said,
<img src="c.png" alt=""/> and <img class="gone" src="d.png" alt="hidden"/> one hidden.</p>
<div><img src="e.png" alt=\""""
    + LONG_ALT
    + """\"/></div><div> <img src="f.png" alt="alone, with white space round it"/> </div>
<p>Text <img src="g.png" alt="g"/> <img src="h.png" alt="h"/> text.</p>
<h2>Kept with what is before</h2>
<h2><span class="line">A heading of</span><span class="line">two lines</span></h2><div class="d"><img alt="K"/></div><p>ept with
it, as its capital was.</p><p>Before.</p><div class="d"><img alt="N"/></div><p class="join">ot kept.</p>
<div class="together"><p>One</p><p>two<br/><img src="a.png" alt="alone"/><br/>three</p></div>
<p class="join">Four<br/><img src="a.png" alt="alone"/><br/>five</p>
<h2>Which pictures</h2>
<p>By paths: <img src="../pictures/in-spine.png"/> <img src="/pictures/b.jpg"/> <img src="pics%20x/c.svg"/>
<img src="../d.gif#part"/> <img src="a.png?x=1"/> <img src="./../text/a.png"/> <img src="../../../d.gif"/></p>
<p>None: <img src="e.webp"/> <img src="missing.png"/> <img src="absent.png"/> <img src="https://example.com/a.png"/>
<img src="data:image/png;base64,AAAA"/> <img src=""/> <img/> <img src="#only-a-part"/> <img src="//host/a.png"/></p>
<p>Sizes: <img src="a.png" width="300" height="200.5"/> <img src="a.png" width="50%" height=" 12px "/>
<img src="a.png" width="auto" height="1e3"/> <img src="a.png" width="12PX" height=".25"/> <img src="a.png" width="x"/>
<img src="a.png" width="99999999" height="2.0625%"/> <img class="sized" src="a.png" width="1" height="2"/>
<img src="a.png" style="width: 10em" height="40"/> <img class="half" src="a.png" width="7"/></p>
<p>Of SVG: <svg xmlns:xlink="http://www.w3.org/1999/xlink" width="100%"><image xlink:href="../pictures/in-spine.png"
width="600" height="800"/></svg> <svg><image href="a.png" xlink:href="b.png"/><image xlink:href="../d.gif"
href="pics%20x/c.svg"/></svg> <svg:image svg:href="c.png"/>
<IMAGE href="a.png"/> <svg><image/><image xlink:href="a.png" svg:href="d.gif"/></svg>
<h:img src="a.png"/></p>
<div><img src="a.png" alt="alone"/></div><div> <a id="before-alone"/> <img src="pics%20x/c.svg" alt="also"/>
<a id="after-alone"/> </div>
<figure><img src="/pictures/b.jpg" alt="figure"/><figcaption>A caption.</figcaption></figure>
<div><svg><image xlink:href="../d.gif"/></svg></div><pre><img src="a.png" alt="in pre"/></pre>
<h3><img src="a.png" alt="a heading"/></h3><ul><li><img src="a.png" alt="an item"/></li></ul>
<table><tr><td><img src="a.png" alt="a cell"/></td></tr></table>
<p><img src="a.png" alt="first"/><a id="between"/> and text.</p><p><img src="a.png"/><br/></p>
<p><img src="a.png"/><img src="d.gif"/></p><div><img src="a.png"/><span> </span></div>
<div><b><img src="missing.png" alt="unknown, alone"/></b></div><p class="gone"><img src="a.png"/></p>
<div><img class="gone" src="a.png"/>Text after a hidden picture.</div>
<div class="first"><img src="a.png" alt="where a first letter waits"/></div>
<div><span class="drop"><img src="a.png" alt="D"/></span></div>
<h2>Languages</h2>
<p>English, <span xml:lang="fr">fran&ccedil;ais, <i xml:lang="la">lingua latina</i>, encore</span>,
<span lang="en-GB">the book's own</span>, <span xml:lang="de"> </span><span xml:lang="it">  </span>and
<span xml:lang="el">&epsilon;&lambda;&lambda;&eta;&nu;&iota;&kappa;&#940;</span>.</p>
<p xml:lang="fr">Tout en fran&ccedil;ais.</p>
<h2>Quotations</h2>
<p>He said <q>go <q>now</q></q>, <q xml:lang="de">ja <q>nein</q></q>, <q xml:lang="ja">A</q><q/>.</p>
<p><q class="plainq">The book's own marks</q>; <span class="noq"><q>none <q class="yesq">inner</q></q></span>.</p>
<div class="opens"><p>Open before one paragraph</p><p class="closes">and closed after another.</p></div>
<p class="closes">Nothing to close.</p><p class="deeper"><q>Inner marks</q></p><p class="first"><q>Dropped.</q></p>
<p><q class="gone">hidden</q><a href="#n1"><q>in a link</q></a> <br class="opens"/><img class="opens" alt="i"/></p>
<h2>Hidden text</h2>
<p id="unseen-1" class="unseen">Hidden <a id="unseen-2"/><a href="#one">link</a></p><p>Before<span class="unseen" id="unseen-3">
hidden<br/></span> after<span class="clear"> clear <img src="a.png" alt="clear"/></span>, <span class="small0">12<img src="a.png"
alt="no size"/></span> and<wbr class="unseen"/> <q class="unseen">quoted <q class="seen">inside</q></q> <q>again</q>.</p>
<p class="tc">two wor<i class="unseen">d hidden</i>ds</p><p class="first"><i class="clear">A</i>Dropped.</p>
<div class="small0">none <p>of this</p> <p class="px">but <i>this</i></p> <b class="px">and <u class="big">this</u></b> <img src="a.png"
alt="alone"/></div><pre class="unseen">  held </pre><pre><i class="unseen">  not held</i>  held</pre>
<p><span class="drop unseen">N</span><span class="drop">O</span>ne.</p><div class="drop unseen"><img src="a.png" alt="P"/></div>
<p>No picture stood here.</p><h3><img src="a.png" alt="alone"/><i class="unseen"> beside</i></h3><p>x<br/><img src="a.png"
alt="on its line"/><i class="clear">x</i><br/>y</p><ol><li class="unseen" id="unseen-4">One</li><li>Two</li><li id="unseen-5"><i
class="unseen">Three</i></li><li class="unseen"><b class="seen">Four</b></li></ol><div class="unseen"><hr/><p class="spaced"/></div>
<table><tr><td class="unseen">Hidden</td><td>Second</td></tr></table><p id="unseen-6" class="clear">Hidden again.</p>
<h2>How text is set</h2>
<p>Plain, <b>bold, <i>bold italic,</i></b> <span class="sc">small capitals</span>, x<sup>2</sup>, H<sub>2</sub>O,
<span class="big">bigger</span>, <code>code</code>, <span class="u">under<b>lined</b></span>.</p>
<h2 class="big">A <small>heading</small></h2>
<p class="not">What a sheet says text is not: <b class="not">bold</b>, <i class="not">italic</i>,
x<sup class="level">2</sup>, <b>and bold all the same</b>.</p><h2 class="not">Nor a heading</h2>
<h2>Capitals</h2>
<p class="first">The first letter is dropped by its rule.</p>
<p class="first">&ldquo;Quoted,&rdquo; with the mark before it.</p>
<p class="first">&ldquo;&lsquo;Two marks.</p><p class="first">&ldquo;&lsquo;&rsquo;Three marks are too many.</p>
<p class="first">1900 began with a digit.</p><p class="first">&hellip;and this with neither.</p>
<p class="first"> <b> W</b>hite space before it, and bold.</p><p class="first">&ldquo;<b>M</b>ark and letter set apart.</p>
<p class="first"><img src="i.png" alt="I"/><a id="after-picture"/>A picture first.</p><p class="first"><br/>A line end first.</p>
<p class="first" id="lettered"><a id="in-letter"/>&ldquo;<a id="after-mark"/>An id before the letter.</p>
<p class="first">&Eacute;cole, <span xml:lang="el">&Omega;</span>.</p><p class="first">&Omega;&mu;&#941;&gamma;&alpha;.</p>
<p class="first">&#1046;ivago.</p><p class="first">&times; is no letter.</p><p class="first">I</p><p class="first">&ldquo;</p>
<p class="first">&laquo;Guillemets&raquo;.</p><p class="first">&iquest;Qu&eacute;?</p><p class="first">'Plain' marks.</p>
<p class="first">&mdash;A dash is no mark.</p><p class="first"><span class="drop">B</span>oth ways at once.</p>
<p class="raised">Raised: a first letter that is not floated.</p>
<p class="first">\u1ecc\u0301l\u00e1: a mark that composes with nothing.</p><p class="raised">\u0410\u0301: raised.</p>
<p class="first">&ldquo;\u0410\u0301: after a mark.</p><p class="first">&ldquo;&lsquo;\u0410\u0301: too many.</p>
<p class="first">Q\u0323\u0301: two of them.</p><p class="first">Q&#x323;&#x301;&#x301;: three.</p>
<p class="first">\u0410<a id="tag-before-mark"/>\u0301: a tag before it.</p><p class="first">\u0410\u0301<b id="tag-after-mark">b</b></p>
<p class="first">\u0410\u0301</p><p class="first">\u0410\u0301<br/>A line end after it.</p><p class="first">1\u0301: a digit.</p>
<p class="first">\u0301A mark on nothing.</p><p class="first"><a href="#one">\u0410\u0301</a>: in a link.</p>
<p class="first">Q""" + "\u0323" * 40 + """: more than it holds.</p><p class="first tu">\u0390, a letter that uppercase takes apart.</p>
<p><span class="drop">\u1ecc\u0301</span>l\u00e1: floated.</p><p><span class="drop">&ldquo;\u0410\u0301</span>: after a mark.</p>
<p><span class="drop">\u0410<a id="in-drop-mark"/>\u0301</span>: a tag between.</p><p><span class="drop">\u0410<b>\u0301</b></span>: bold.</p>
<p><span class="drop">\u0410\u0301b</span>: a second letter.</p><p><span class="drop">\u0410</span>\u0301: after it.</p>
<p><span class="drop">Q\u0323\u0301\u0301</span>: three.</p><p><span class="drop">Q""" + "\u0323" * 40 + """</span>: more.</p>
<div class="first"><p>The first block inside what has the rule.</p><p>Not the second.</p></div>
<p><span class="drop">T</span>he letter is in a floated element.</p>
<p><span class="drop">&ldquo;T</span>he mark is with it.</p><p><span class="drop">T </span>he white space is not.</p>
<p><span class="drop">Th</span>e two letters are not a capital.</p><p><span class="drop">7</span> is no letter.</p>
<p><span class="drop">&ldquo;</span>A mark alone.</p><p><span class="drop"></span>Nothing floated.</p>
<p><span class="drop"><img src="j.png" alt="J"/></span>ust a picture.</p>
<p><img class="drop" src="k.png" alt="K"/>A picture floated itself.</p>
<p><span class="drop"><img src="l.png" alt="L"/>x</span>A picture and more.</p>
<p><span class="drop"><img src="m.png" alt="a text of more than sixty-four bytes standing for a picture, which is not held"/>
</span>Too long.</p><p><span class="drop"><img src="n.png" alt="N"/><img src="o.png" alt="O"/></span>Two pictures.</p>
<p><span class="drop" id="on-drop">D<a id="in-drop"/></span>ropped, with ids.</p>
<p><span class="drop">E<br/></span>A line end in it.</p><p><span class="drop">F</span></p>
<p><span class="drop"><b>&ldquo;</b>G</span>Set apart.</p><div><span class="drop">H<p>A block inside.</p></span></div>
<p><span class="drop gone">X</span><span class="drop">Y</span>After something hidden.</p>
<p><span class="drop">&Auml;</span>hnlich, <span class="drop">Z</span> not at the start.</p>
<p><span class="drop">&#7842;</span> and <span class="drop">&#7944;</span>: further alphabets.</p>
<h2>Capitals that are floated pictures</h2>
<div class="drop"><img src="a.png" alt="A"/></div><p>LICE: the picture is the paragraph's capital.</p>
<div class="drop" id="floated-block"> <img src="a.png" alt="&#8220;C" id="floated-picture"/> <a id="in-floated"/></div>
<a id="between-blocks"/> <div id="takes-it"> URIOUSER: marks, white space and ids.</div>
<div class="drop"><img src="a.png" alt="&#8220;&#8216;T"/></div><p><b>HEY</b> were two marks.</p>
<div class="drop"><img src="a.png" alt="&#8220;&#8216;&#8217;T"/></div><p>Three marks are too many.</p>
<div class="drop"><img src="a.png" alt="Gryphon"/></div><p>A word is no letter.</p>
<div class="drop"><img src="a.png" alt="7"/></div><p>Nor is a digit.</p>
<div class="drop"><img src="a.png" alt="&#8220;\u0410\u0301"/></div><p>\u0420\u0418\u042f: a letter with its mark.</p>
<div class="drop"><img src="a.png" alt="\u0301\u0410"/></div><p>A mark before the letter.</p>
<div class="drop"><img src="a.png" alt="\u0410\u0301."/></div><p>More than the letter.</p>
<div class="drop"><img src="a.png" alt=""/></div><p>Nor nothing.</p><div class="drop"><img src="a.png"/></div><p>Nor none.</p>
<div class="drop"><img src="a.png" alt="B"/></div><h3 id="heading-after">A heading takes none.</h3>
<div class="drop"><img src="a.png" alt="D"/></div><ul><li>Nor a list item.</li></ul>
<div class="drop"><img src="a.png" alt="E"/></div><a id="before-picture"/><p><img src="b.png" alt="x"/>Nor what a picture begins.</p>
<div class="drop"><img src="a.png" alt="F"/></div><p><br/>Nor what a line end begins.</p>
<div class="drop"><img src="a.png" alt="G"/></div><p class="first">Nor what has a first letter.</p>
<div class="drop"><img src="a.png" alt="H"/></div><p><span class="drop">N</span>or what begins floated.</p>
<div class="drop"><img src="a.png" alt="I"/></div><p class="drop">Nor a floated paragraph.</p>
<div class="drop"><img src="a.png" alt="J"/></div><table><tr><td>Nor a cell.</td></tr></table>
<table><tr><td><div class="drop"><img src="a.png" alt="K"/></div><p>Nor in a cell.</p></td></tr></table>
<div class="drop"><a href="#one"><img src="a.png" alt="L"/></a></div><p>Nor a picture in a link.</p>
<a href="#one"><div class="drop"><img src="a.png" alt="M"/></div><p>Nor in a link around both.</p></a>
<div class="drop"><a id="anchor-only"><img src="a.png" alt="N"/></a></div><p>OT a link: an anchor.</p>
<div class="drop"><img src="a.png" alt="O"/></div><div class="drop"><img src="a.png" alt="P"/></div><p>NLY the second.</p>
<div class="drop"><img src="a.png" alt="Q"/></div><p></p><p class="gone">Hidden.</p><p>UIET blocks between.</p>
<div class="drop"><img src="a.png" alt="R"/>x</div><p>Text beside the picture.</p>
<div class="drop"><img src="a.png" alt="S"/><br/></div><p>A line end beside it.</p>
<div class="drop"><img src="a.png" alt="T"/><img src="a.png" alt="U"/></div><p>Two pictures.</p>
<div class="drop first"><img src="a.png" alt="V"/></div><p>A first letter of its own.</p>
<pre class="drop">  <img src="a.png" alt="W"/></pre><p>White space as written before it.</p>
<div class="drop"><img src="absent.png" alt="X"/></div><p>YLEM: a picture the book lacks.</p>
<div class="drop"><img src="a.png" alt="&#201;"/></div><p>COLE.</p><div class="drop"><img src="a.png" alt="Z"/></div>
<h2>Pictures alone on a line</h2>
<h3 id="headpiece" class="spaced"><a id="in-heading"/><img src="a.png" alt="a headpiece"/><br/><br/>A TITLE</h3>
<h3><img src="a.png" alt="with a caption"/> A caption<br/><br/>NOT ALONE</h3>
<h3><img src="a.png" alt="all of its heading"/></h3><h3> <img src="b.png" alt="and a line end"/> <br/> </h3>
<p class="spaced">Before.<br/><a id="before-it"/> <img src="a.png" alt="between two lines"/> <a id="after-it"/> <br/>
<a id="at-rest"/>After.</p>
<p>Text, then<br/><img src="a.png" alt="the last line"/></p>
<p><img src="a.png" alt="one"/><br/><img src="b.png" alt="two"/><br/><img src="a.png" alt="three"/><br/>
<a id="nothing-follows"/></p><p>The block after has that id.</p>
<p><br/><img src="a.png" alt="after an empty line"/><br/>x</p>
<p class="pl">One
<img src="a.png" alt="lines kept"/>
Two</p>
<p>One<br/><img src="a.png" alt="text beside"/> and text<br/><img src="a.png" alt="two"/><img src="a.png"
alt="together"/><br/>x <img src="a.png" alt="ends a line"/><br/>x<br/><i><img src="a.png" alt="in italic"/></i></p>
<p>In a link<br/><a href="#one"><img src="a.png" alt="linked"/></a><br/>stays in its line.</p>
<p><a href="#one"><img src="a.png" alt="begins its block in a link"/></a><br/>After the link.</p>
<p><a href="#one"><img src="a.png" alt="and the link goes on"/><br/>In the link no more.</a></p>
<p>A link opens after<br/><img src="a.png" alt="before a link"/><a href="#one"><br/>and holds this.</a></p>
<p><a href="#one"><img src="a.png" alt="one link"/></a><a href="#one"><br/>A second link settles it.</a></p>
<p><img src="a.png" alt="alone"/><br/><a href="#one"></a><a id="in-nothing"/></p><p>After a link that held nothing.</p>
<p class="first">First letter<br/><img src="a.png" alt="later, where a first letter is"/><br/>and none here.</p>
<p><span class="drop">F</span>loated start<br/><img src="a.png" alt="later"/><br/>goes on.</p>
<p class="first"><img src="a.png" alt="first where a first letter is"/><br/>x</p>
<ul><li>An item<br/><img src="a.png" alt="in an item"/><br/>stays.</li></ul>
<table><tr><td><p>A cell<br/><img src="a.png" alt="in a cell"/><br/>stays.</p></td></tr></table>
<pre>As written
<img src="a.png" alt="in a pre"/>
stays.<br/><img src="a.png" alt="after a br in a pre"/><br/>  goes.</pre>
<div class="drop"><img src="a.png" alt="A"/></div><p>FTER a capital<br/><img src="a.png" alt="later"/><br/>goes on.</p>
<blockquote><p class="spaced"><img src="a.png" alt="margins kept"/><br/>In a quotation.</p></blockquote>
<h2>Links</h2>
<p>To <a href="blocks.xhtml#b1">another chapter</a>, <a href="#one">this one</a>, <a href="written.xhtml">its start</a>,
<a href="?q=1">itself</a>, <a href="#">its start again</a>, <a href="../text/no-such-chapter.xhtml#x">a chapter the
book has not got</a>, <a href="%2E/blocks.xhtml#%62%3">escapes</a>, <a href=" #one ">white space round it</a>,
<a xlink:href="#one">a prefix</a>, <A HREF="#one">capitals</A>.</p>
<p>Out: <a href="https://example.com/#x">the web</a>, <a href="mailto:a@example.com">mail</a>, <a href="a.png">a
picture</a>, <a href="gone.xhtml#x">nothing</a>, <a href="//host/a">another host</a>.</p>
<aside role="doc-footnote"><p><sup><a role="doc-backlink" href="#one">1</a></sup> Text.</p>
<p id="more">More.</p></aside><aside epub:type="footnote"><p><a epub:type="backlink" href="#one">2</a></p></aside>
<p>Notes<a epub:type="noteref" href="#n1">1</a>, <sup><a href="#n2">2</a></sup>, <a href="#n3"><sup>3</sup></a>,
<a role="doc-noteref" href="#n4">4</a>, <a href="empty.xhtml#n5">5</a>, <a class="up" href="#n6">6</a>,
<a ops:type="biblioref noteref" href="#n7">7</a>; not: <a type="noteref" href="#x">no prefix</a>, <a href="#x">raised
<sup>later</sup></a>, <a epub:type="noterefs" href="#x">another word</a>.</p>
<p>Edges: <a href="#one">  spaced  </a>out, <a href="#one">outer <a href="#p1">inner</a> on</a>, <a href="#one"></a>
<a href="#one"> </a>, <a href="">none</a>, <a href="  ">blank</a>, <a name="named-link">named</a>,
<a class="gone" href="#one">hidden</a>, <a href="#one"><b>bold</b> first</a>, <a href="#one">a<br/>line end</a>,
<a href="#one"><br/>after a line end</a>.</p>
<a href="#one"><p>A link around blocks.</p><p>The second is none.</p></a>
<div><a href="#one"><img src="a.png" alt="a linked picture, alone"/></a></div>
<p><a href="#one"> <img src="a.png" alt="linked, with white space"/> </a> </p>
<p>In a line <a href="#one"><img src="a.png" alt="linked"/></a>.</p>
<p><a href="#one"><img src="a.png" alt="first"/></a><a href="#p1"> </a></p>
<p><a href="#one"><img src="a.png" alt="then"/></a><a href="#p1">text</a></p>
<p class="first"><a href="#one">The</a> letter in a link.</p>
<p class="first">&ldquo;<a href="#one">T</a>he mark before it.</p>
<p class="first"><a href="#one">&ldquo;</a>The mark alone in it.</p>
<p class="first"><a href="#one">&ldquo;</a><a href="#p1">A</a>nother link after.</p>
<p><span class="drop"><a href="#one">A</a></span>nd floated.</p>
<p><span class="drop"><a href="#one">&ldquo;</a>B</span>ut the mark alone.</p>
<p><span class="drop"><a href="#one"><img src="a.png" alt="P"/></a></span>icture.</p>
<pre>  <a href="#one">  in pre  </a>  </pre>
<h3><a href="blocks.xhtml">A heading</a></h3>
<p><a href="#"""
    + "p" * 255
    + """">the longest place kept</a>, <a href="#"""
    + "p" * 256
    + """">one too long</a>, <a href="https://example.com/#"""
    + "p" * 300
    + """">and out of the book</a>.</p>
<ol><li><ul><li>Nested, with the outer item's marker</li></ul></li><li></li><li/><li> <hr/> </li><li>After empty items</li></ol>
<h2>What is nothing</h2>
<p class="gone">Nothing <b>at all</b> &nosuchname; <img src="q.png" alt="q"/><br/></p><p hidden="">Nor this.</p>
<p>Before <span class="gone"> hidden </span> after.</p>
<hr id="rule"/><hr/><hr/>After <b id="after-rule">a rule</b><br/><img src="r.png" alt="r"/> <p>After the rules.</p><i>Text in no block of its own</i> <b>and more.</b><a id="last"/>
</body></html>
"""
).encode("utf-8")

CONTAINER = (b'<container><rootfiles><rootfile full-path="content.opf" media-type="application/oebps-package+xml"/>'
             b'</rootfiles></container>')


def random_document(rng: random.Random) -> bytes:
    """Returns a document for the sheets of styles_tool.random_sheet(), with
    text that exercises the importer's rules."""
    names = ["div", "p", "span", "h1", "h3", "ul", "ol", "li", "blockquote", "i", "b", "sup", "small", "u", "code",
             "pre", "pre", "td", "center", "dd", "hr", "br", "br", "wbr", "img", "img", "a", "DIV", "section", "BR",
             "IMG",
             "image", "table", "tr", "th", "tbody", "q", "q", "Q", "svg"]
    words = ["", "", " ", "\n", " words ", "x", " and more\tof them ", "&#160;", "&amp;", "\n  \n", "&nbsp;",
             "&ldquo;", "&ldquo;T", "A", " B", "&Eacute;", "9", "&nosuch;", "  indented\n   lines\n", "&mdash;",
             "&#937;", " \t ", "* * *", "&#8226;", "The quick brown fox", "caf&eacute;", "x" * 40, " " * 70 + "y",
             "e\u0301", "&#x301;", "\u0308", "o\u0308\u0323", "\u2329", "stra\u00dfe", " \u01c6", "don't ", "-x",
             "\u0130", "\u03a3", "\u00ad", "\u1ecc\u0301l", "&ldquo;\u0410\u0301", "Q\u0323\u0301\u0302"]
    count = 0

    def element(depth: int) -> str:
        nonlocal count
        if rng.random() < 0.06:
            # A picture with a line end before or after it, which may be alone
            # on its line.
            count += 1
            return (rng.choice(["<br/>", "<br/>", "", "x<br/>", "<br/> "]) +
                    rng.choice(["<img src='a.png' alt='A'/>", "<img alt='on a line'/>", f"<img id='line{count}'/>",
                                "<a href='#n1'><img src='a.png'/></a>", "<i><img alt=''/></i>"]) +
                    rng.choice(["<br/>", "<br/>", "", " <br/>x", f"<a id='after{count}'/><br/><br/>", " x"]))
        name = rng.choice(names)
        text = "<" + name
        if rng.random() < 0.5:
            text += " class='" + rng.choice(["a", "b", "c", "a b", "c a", ""]) + "'"
        if rng.random() < 0.15:
            text += " xml:lang='" + rng.choice(["en", "fr", "de", "EN", "en-gb", "", "ja", "de-CH", "sv", "fr-CA",
                                                "zh-TW", "zh-Hans-TW", "pt-PT", "pt-BR"]) + "'"
        if rng.random() < 0.25:
            count += 1
            text += f" id='{rng.choice(['n', 'id', '', 'a b'])}{count}'"
        if rng.random() < 0.1:
            text += " name='named'"
        if name == "a" and rng.random() < 0.7:
            text += " href='" + rng.choice(["#n1", "#", "", " ", "written.xhtml#one", "random-3.xhtml#x", "?q",
                                            "https://example.com/", "a.png", "gone.xhtml", "#%41b", "empty.xhtml",
                                            "blocks.xhtml#" + "q" * 256]) + "'"
        if name == "a" and rng.random() < 0.3:
            text += " " + rng.choice(["epub:type='noteref'", "role='doc-noteref'", "epub:type='other'",
                                      "type='noteref'"])
        if name != "a" and rng.random() < 0.08:
            text += " " + rng.choice(["epub:type='footnote'", "role='doc-endnote'", "epub:type='endnotes'",
                                      "epub:type='rearnote note'"])
        if name in ("td", "th") and rng.random() < 0.3:
            text += " " + rng.choice(["rowspan", "colspan"]) + "='" + rng.choice(["2", "3", "0", "x", "300"]) + "'"
        if name in ("img", "IMG") and rng.random() < 0.7:
            text += " alt='" + rng.choice(["", "A", "a picture", "&#201;", "x" * 70]) + "'"
        if name in ("img", "IMG", "image") and rng.random() < 0.8:
            text += (" src='" if name != "image" else " xlink:href='") + rng.choice(
                ["a.png", "../pictures/in-spine.png", "missing.png", "pics%20x/c.svg", "", "e.webp"]) + "'"
        if name in ("img", "IMG", "image") and rng.random() < 0.3:
            text += f" {rng.choice(['width', 'height'])}='" + rng.choice(["10", "5.5px", "25%", "x", " 3 "]) + "'"
        if rng.random() < 0.2:
            text += " style='" + rng.choice(["font-size: 2em; margin: 1em", "display: block", "float: left",
                                             "float: left", "display: inline", "display: none", "font-weight: bold",
                                             "page-break-after: always", "display: list-item",
                                             "page-break-after: avoid", "page-break-before: avoid",
                                             "page-break-inside: avoid", "width: 60%; margin: 0 auto",
                                             "/* a; */ font-style: italic; dis/**/play: block",
                                             "white-space: pre-line", "white-space: pre-wrap",
                                             "white-space: normal", "letter-spacing: 0.1em",
                                             "letter-spacing: -1px"]) + "'"
        # An empty element of HTML must have no content here, because the
        # importer's parser moves the content after the element (docs/xml.md,
        # Repairs).
        empty = name.lower() in ("hr", "br", "wbr", "img")
        text += ("/>" if empty else ">") + rng.choice(words)
        for _ in range(rng.choice([0, 0, 1, 2, 3]) if depth < 7 else 0):
            text += element(depth + 1) + rng.choice(words)
        return text + ("" if empty else "</" + name + ">")

    return ('<!DOCTYPE html PUBLIC "-//W3C//DTD XHTML 1.1//EN" "x.dtd">\n<html' +
            rng.choice(["", " lang='en'", " xml:lang='fr'"]) + "><head><title>t</title>" +
            "<link rel='stylesheet' href='random.css'/></head><body class='" + rng.choice(["", "a", "b"]) + "'>" +
            rng.choice(words) + "".join(element(2) + rng.choice(words) for _ in range(rng.randrange(1, 7))) +
            "</body></html>").encode()


# Closes the body and the html, the only elements that are open where
# cut_short() cuts a document.
CLOSING = b"</body></html>"


def cut_short(document: bytes, rng: random.Random) -> tuple[bytes, bytes, int]:
    """Cuts a document where a child of the body begins, in the second half of
    the document. Returns the document with an error at the cut, the document
    with its open elements closed at the cut, and the position at which a parser
    finds the error.

    Only the html and the body are open at the cut, so the blocks before it end
    in the same way in both documents.
    """
    open_elements: list[str] = []
    places: list[int] = []
    parser = xml.parsers.expat.ParserCreate()

    def start(name: str, _attributes: dict) -> None:
        if len(open_elements) == 2 and open_elements[1] == "body":
            places.append(parser.CurrentByteIndex)
        open_elements.append(name)

    parser.StartElementHandler = start
    parser.EndElementHandler = lambda _name: open_elements.pop()
    parser.Parse(document, True)
    expect(len(places) > 0, "a document with nothing in its body cannot be cut short")
    at = places[rng.randrange(len(places) // 2, len(places))]

    # The importer's parser does not repair an element with the same attribute
    # twice.
    wrong = document[:at] + b"<p a='1' a='2'/>"
    parser = xml.parsers.expat.ParserCreate()
    try:
        parser.Parse(wrong, True)
    except xml.parsers.expat.ExpatError:
        pass
    else:
        raise Failure("Python's expat reads a document that was cut short to its end")
    return wrong, document[:at] + CLOSING, parser.ErrorByteIndex


def bundle_lines(*command: object) -> list[str]:
    result = run(*command)
    expect(result.returncode == 0, f"{command[1:]} exited with {result.returncode}: {result.stderr[-300:]!r}")
    expect(result.stdout.endswith(b"\n"), f"{command[1:]}: the last line has no line end")
    return result.stdout.decode("latin-1").split("\n")[:-1]


def figures_of(line: str) -> tuple[int, str, dict]:
    """Parses a line of `bn-bundle import` into the chapter's number, its state, and the other figures by name."""
    head, _, path = line.partition(" path=")
    words = head.split(" ")
    expect(len(words) > 3 and words[0] == "chapter", "bn-bundle import printed a line that is not a chapter's: "
           f"{line!r}")
    said = dict(word.split("=", 1) for word in words[3:])
    said["path"] = path
    return int(words[1]), words[2], said


def main() -> int:
    if len(sys.argv) != 4:
        print(__doc__, file=sys.stderr)
        return 2
    tool, css = (str(Path(argument).resolve()) for argument in sys.argv[1:3])
    work = Path(sys.argv[3]).resolve()
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)

    try:
        known = known_families(css)
        rng = random.Random(20261127)

        # The files of the book. `whole` has the documents that are valid to
        # their end.
        files = {b"META-INF/container.xml": CONTAINER, b"text/import.css": SHEET,
                 b"text/blocks.css": blocks_tool.SHEET, b"pictures/in-spine.png": b"not looked at"}
        blocks_document = blocks_tool.DOCUMENT.replace(
            b"<head><title>A title</title>", b'<head><title>A title</title><link rel="stylesheet" href="blocks.css"/>')
        expect(blocks_document != blocks_tool.DOCUMENT, "the document written for the blocks test lacks the expected "
               "head")
        whole = {b"text/written.xhtml": DOCUMENT, b"text/blocks.xhtml": blocks_document,
                 b"text/empty.xhtml": b"<html><head><title>Nothing</title></head><body> <div> </div> </body></html>",
                 b"text/own-style.xhtml": (b"<html><head><style>p { text-align: center } b { display: block }</style>"
                                           b"</head><body><p>One <b>two</b> three</p></body></html>")}
        randoms = 60
        for number in range(randoms):
            whole[f"text/random-{number}.xhtml".encode()] = random_document(rng)
            files[f"text/random-{number}.css".encode()] = styles_tool.random_sheet(rng)
        for name in list(whole):
            if name.startswith(b"text/random-"):
                whole[name] = whole[name].replace(b"random.css", name[5:-6] + b".css")
        files.update(whole)

        # Documents that become invalid partway, made from the written document
        # and from some of the random ones.
        wrong: dict[bytes, tuple[bytes, int]] = {}
        for number, name in enumerate([b"text/written.xhtml"] + [f"text/random-{at}.xhtml".encode() for at in
                                                                 range(0, randoms, 5)]):
            files[f"text/cut-{number}.xhtml".encode()], closed, where = cut_short(whole[name], rng)
            wrong[f"text/cut-{number}.xhtml".encode()] = (closed, where)
        files[b"text/not-xml.xhtml"] = b"This is not XML at all. <"
        files[b"text/wrong-at-once.xhtml"] = b"<html><head><title>T</title></head><body><p a='1' a='2'>x</p></body></html>"

        documents = [name for name in files if name.endswith(b".xhtml")]
        rng.shuffle(documents)
        spine = documents[:]
        spine.insert(rng.randrange(len(spine)), b"text/no-such-chapter.xhtml")
        spine.insert(rng.randrange(len(spine)), b"pictures/in-spine.png")
        items = [(name, "image/png" if name.endswith(b".png") else "application/xhtml+xml") for name in spine]
        # Pictures other than the one in the spine: one of each kind, and one
        # that the book does not have. The manifest lists two of them twice, one
        # of these as another kind, and lists a file of a kind that is not a
        # picture to the importer.
        items[3:3] = [(b"text/a.png", "image/png"), (b"pictures/b.jpg", "image/jpeg")]
        items += [(b"text/pics x/c.svg", "image/svg+xml"), (b"d.gif", "image/gif"), (b"text/e.webp", "image/webp"),
                  (b"text/a.png", "image/png"), (b"text/absent.png", "image/png"), (b"d.gif", "image/jpeg")]
        for name, kind in items:
            if kind.startswith("image/") and name not in (b"text/absent.png", b"pictures/in-spine.png"):
                files[name] = b"not looked at"
        # The files of those pictures have sizes that the importer can read. The
        # one in the spine is not a valid picture.
        drawing_rng = random.Random(4)
        files[b"text/a.png"] = png_tool.made_up(drawing_rng)
        files[b"pictures/b.jpg"] = jpeg_tool.made_up(drawing_rng)
        files[b"text/pics x/c.svg"] = b'<svg xmlns="http://www.w3.org/2000/svg" width="45" height="12"><rect/></svg>'
        files[b"d.gif"] = b"GIF89a" + (300).to_bytes(2, "little") + (2).to_bytes(2, "little") + b"\x80\x00\x00"
        manifest = "".join(f'<item id="i{number}" href="{quote(name.decode())}" media-type="{kind}"/>'
                           for number, (name, kind) in enumerate(items))
        ids = {name: number for number, (name, _) in reversed(list(enumerate(items)))}
        # A picture's number is its index among the manifest's pictures. A file
        # listed twice has the first index.
        pictures: dict[bytes, int] = {}
        place = 0
        for name, kind in items:
            if kind in PICTURE_TYPES:
                pictures.setdefault(name, place)
                place += 1
        # The size of each picture, by its number. The importer reads the file
        # as the kind of the first item that lists it.
        sizes: dict[int, tuple[int, int]] = {}
        place = 0
        for name, kind in items:
            if kind in PICTURE_TYPES:
                if pictures[name] == place:
                    size = picture_size(files.get(name), kind)
                    if size is not None:
                        sizes[place] = size
                place += 1
        # The spine marks two documents as non-linear, so the importer treats a
        # link to either as a note reference. `chapters` has each chapter's
        # number, which a link records, and whether the chapter is linear.
        aside = {b"text/empty.xhtml", b"text/own-style.xhtml"}
        chapters: dict[bytes, tuple[int, bool]] = {}
        for number, name in enumerate(spine):
            chapters.setdefault(name, (number, name not in aside))
        files[b"content.opf"] = (
            '<package xmlns="http://www.idpf.org/2007/opf" version="3.0"><metadata '
            'xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:title>A book to import</dc:title>'
            '<dc:language>en-GB</dc:language></metadata><manifest>' + manifest + '</manifest><spine>' +
            "".join(f'<itemref idref="i{ids[name]}"' + (' linear="no"' if name in aside else '') + '/>'
                    for name in spine) + '</spine></package>').encode()
        book = work / "book.epub"
        sheets_tool.write_book(book, files, rng)

        bundle = work / "book.bundle"
        bundle_lines(tool, "make", book, bundle, "--written", 1_795_000_000)
        said = bundle_lines(tool, "import", book, bundle, "all")
        expect(len(said) == len(spine) + 1 and said[-1].startswith("memory "),
               f"bn-bundle import printed {len(said)} lines for {len(spine)} chapters")

        finder = Book(files, files.__getitem__)
        lines = dropped = left_out = 0
        states: dict[str, int] = {}
        on_lines = 0  # Pictures alone on their lines, in the random documents.
        for number, name in enumerate(spine):
            which, state, figures = figures_of(said[number])
            expect(which == number, f"chapter {number}: bn-bundle import printed the line for chapter {which}")
            states[state] = states.get(state, 0) + 1
            what = f"chapter {number} ({name.decode()})"
            if name == b"text/no-such-chapter.xhtml":
                expect((state, figures["reason"]) == ("refused", "no-file"), f"{what}: {said[number]!r}")
                continue
            if name.endswith(b".png"):
                expect((state, figures["reason"]) == ("no-document", "none"), f"{what}: {said[number]!r}")
                continue
            if name in (b"text/not-xml.xhtml", b"text/wrong-at-once.xhtml"):
                expect((state, figures["reason"]) == ("refused", "not-XML"), f"{what}: {said[number]!r}")
                continue
            expect(figures["path"] == name.decode(), f"{what}: bn-bundle import reports the path {figures['path']!r}")

            document, where = wrong.get(name, (files[name], None))
            listed, _, own = finder.sheets_of(name)
            sheets = [finder.contents(sheet) for sheet in listed if sheet != OWN_STYLE] + own
            # The EPUB's file ends at the cut, without the end tags in CLOSING,
            # so the elements that they close generate nothing after their
            # content.
            closed_at = None if where is None else len(document) - len(CLOSING)
            chapter = Chapter(sheets, document, known, b"en-GB", name, pictures, sizes, chapters, closed_at)
            on_lines += chapter.pictures_on_lines if name.startswith(b"text/random-") else 0
            expected = chapter.lines
            if where is not None and not chapter.made:
                # The importer failed before it wrote a block.
                expect((state, figures["reason"]) == ("refused", "not-XML"), f"{what}: {said[number]!r}")
                continue
            if where is not None:
                expected[0] = f"chapter cut-short {REASONS.index('not-XML')} {where}"
            expect((state, figures["reason"]) == (("whole", "none") if where is None else ("cut-short", "not-XML")),
                   f"{what}: {said[number]!r}")

            got = [line for line in bundle_lines(tool, "chapter", bundle, number) if not line.startswith("#")]
            for at, (mine, theirs) in enumerate(zip(got, expected)):
                if mine != theirs:
                    raise Failure(f"{what}: line {at + 1} is {mine!r}, and the second computation has {theirs!r}; "
                                  f"the lines before it are {got[max(0, at - 8):at]!r}")
            expect(len(got) == len(expected), f"{what}: bn-bundle prints {len(got)} lines, and the second "
                   f"computation has {len(expected)}; bn-bundle's continue with {got[len(expected):][:6]!r} and the "
                   f"second computation's with {expected[len(got):][:6]!r}")
            theirs = {key: str(value) for key, value in chapter.figures.items()}
            expect({key: figures.get(key) for key in theirs} == theirs,
                   f"{what}: bn-bundle import reports {figures}, and the second computation has {theirs}")
            expect(figures["cascade_too_deep"] == "0", f"{what}: the cascade left elements out")
            lines += len(got)
            dropped += chapter.figures["dropped"]
            left_out += chapter.figures["left_out"]
            if name == b"text/written.xhtml":
                expect(chapter.figures["dropped"] >= 24 and chapter.figures["entities_left_out"] == 3 and
                       chapter.figures["held_left_out"] == 6 and chapter.figures["languages"] >= 6 and
                       chapter.said_not >= 6 and chapter.ornaments_unspaced >= 30,
                       f"the document written for the test covers too few cases: {chapter.figures}, "
                       f"{chapter.said_not} runs of text for which a sheet stated what the text is not, "
                       f"{chapter.ornaments_unspaced} blanks and ornaments without the spacing of their text")
                # The written document shows every picture that the package
                # numbers, both in a line and alone, and declares sizes in many
                # ways.
                shown = [line.split(" ") for line in got if line.startswith("picture ")]
                declared = {" ".join(words[3:9]) for words in shown}
                expect({int(words[1]) for words in shown} - {NO_PICTURE} == set(pictures.values()) and
                       {words[2] for words in shown} == {"0", "1"} and len(declared) >= 9 and
                       chapter.figures["pictures_alone"] >= 7 and chapter.figures["pictures_unknown"] >= 20 and
                       chapter.figures["pictures_sized"] == len(sizes) == 4 and
                       chapter.pictures_carried >= 8 and chapter.pictures_not_carried >= 10 and
                       chapter.pictures_on_lines >= 20,
                       f"the document written for the test has too few pictures: {chapter.figures}, "
                       f"{chapter.pictures_on_lines} more blocks for pictures alone on their lines, "
                       f"{chapter.pictures_carried} floated pictures that are the next paragraph's drop cap and "
                       f"{chapter.pictures_not_carried} that could be and are not, it shows the "
                       f"numbers {sorted({int(words[1]) for words in shown})} of {sorted(pictures.values())}, "
                       f"{len(declared)} sizes declared")
                # It has links of every kind, and one link whose fragment is too
                # long to keep.
                linked = [line for line in got if line.startswith("link ")]
                expect(chapter.figures["links"] >= 40 and chapter.figures["links_to_notes"] >= 7 and
                       chapter.figures["links_outside"] >= 6 and chapter.places_left_out == 1 and
                       len({line.split(" ")[2] for line in linked}) >= 4 and
                       any(len(line.split(" ")) == 3 for line in linked),
                       f"the document written for the test has too few links: {chapter.figures}, "
                       f"{chapter.places_left_out} places whose names are too long")
                # It has nested quotations in English and German, and one in
                # Japanese.
                quoted = ("text He said “go ‘now’”, ", "text „ja ‚nein‘“",
                          "text 「A」")
                expect(all(any(line.startswith(text.encode("utf-8").decode("latin-1")) for line in got)
                           for text in quoted),
                       f"the document written for the test lacks the expected quotation marks: "
                       f"{[line for line in got if 'said' in line]!r}")
        expect(states.get("whole") == len(whole) and states.get("cut-short", 0) > len(wrong) // 2 and
               states.get("no-document") == 1 and sum(states.values()) == len(spine),
               f"the chapters' states differ from the expected ones: {states}")
        expect(dropped > 20 and left_out > 20, f"too few cases of text dropped or left out: {dropped} dropped, "
               f"{left_out} left out")

        expect(on_lines >= 40, f"the documents made at random have {on_lines} pictures alone on their lines")
        # A chapter imported alone, once or twice, must be the same as the
        # chapter imported among the others.
        alone = work / "alone.bundle"
        bundle_lines(tool, "make", book, alone, "--written", 1_795_000_000)
        number = spine.index(b"text/written.xhtml")
        # Leaves out the number of steps, which depends on how many of the
        # book's sheets the importer has already read.
        def but_steps(line: str) -> str:
            return " ".join(word for word in line.split(" ") if not word.startswith("steps="))

        for _ in range(2):
            again = bundle_lines(tool, "import", book, alone, number)
            expect(but_steps(again[0]) == but_steps(said[number]),
                   f"imported alone: {again[0]!r}; with the others: {said[number]!r}")
            expect(bundle_lines(tool, "chapter", alone, number) == bundle_lines(tool, "chapter", bundle, number),
                   "a chapter imported alone differs from the same chapter imported among the others")

        # If the table of rules is too small for the book's sheets, the importer
        # keeps only the rules that a chapter can use. The chapters must be the
        # same, except those that need more rules than the table holds, which
        # count the rules they lost.
        rules_used = int(re.search(r" rules_used=(\d+) ", said[-1]).group(1))
        few = work / "few-rules.bundle"
        for size, at_least in ((rules_used - 1, 1), (rules_used * 2 // 3, 20)):
            bundle_lines(tool, "make", book, few, "--written", 1_795_000_000)
            chosen = bundle_lines(tool, "import", book, few, "all", "--rules", size)
            counted = [figures_of(line)[2] for line in chosen[:-1]]
            lost = [at for at, figures in enumerate(counted) if figures["rules_left_out"] != "0"]
            chose = sum(figures["rules_chosen"] == "1" for figures in counted)
            expect(chose >= at_least and len(lost) * 4 <= chose,
                   f"with {size} bytes for the rules, {chose} chapters have only theirs, and {len(lost)} lost some")
            expect(lost or few.read_bytes() == bundle.read_bytes(),
                   f"with {size} bytes for the rules, and not {rules_used}, the bundle differs")
            imported = [at for at, line in enumerate(said[:-1]) if figures_of(line)[1] in ("whole", "cut-short")]
            for at in imported:
                expect(at in lost or
                       bundle_lines(tool, "chapter", few, at) == bundle_lines(tool, "chapter", bundle, at),
                       f"with {size} bytes for the rules, and not {rules_used}, chapter {at} differs")
        none = bundle_lines(tool, "import", book, few, number, "--rules", 40)
        expect(int(figures_of(none[0])[2]["rules_left_out"]) > 0, f"with 40 bytes for the rules: {none[0]!r}")
        for bad in ("0", "x", "65536", ""):
            expect(run(tool, "import", book, few, "all", "--rules", bad).returncode == 2,
                   f"bn-bundle import accepts --rules {bad!r}")
        for bad in ("9999", "x", "-1", ""):
            expect(run(tool, "import", book, alone, bad).returncode == 1,
                   f"bn-bundle import accepts the chapter {bad!r}")
        expect(run(tool, "import", work / "no-such.epub", alone, "all").returncode == 1,
               "bn-bundle import accepts a missing book")
    except Failure as failure:
        print(f"FAILED: {failure}", file=sys.stderr)
        return 1
    print(f"bn-bundle import agrees with the second computation: {lines} lines of {len(whole) + len(wrong)} "
          f"chapters, {randoms} of them made at random and {len(wrong)} cut short")
    return 0


if __name__ == "__main__":
    sys.exit(main())
