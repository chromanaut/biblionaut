"""Documents that the seeds of more than one target contain: a page of a book, a
book's container and navigation documents, and a drawing."""

from __future__ import annotations


XHTML = b"""<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE html PUBLIC "-//W3C//DTD XHTML 1.1//EN" "http://www.w3.org/TR/xhtml11/DTD/xhtml11.dtd">
<html xmlns="http://www.w3.org/1999/xhtml" xmlns:epub="http://www.idpf.org/2007/ops" xml:lang="en">
<head><title>The Lamp</title><link rel="stylesheet" type="text/css" href="../style.css"/></head>
<body>
<h1 id="start" class="chapter">One</h1>
<p class="first">The lamp was lit before anyone had asked for it,&nbsp;and the harbour went on &amp; on.</p>
<!-- a remark that is not part of the text -->
<p>Caf&#233; &#x2014; <em>nobody</em> <span epub:type="noteref">looked</span> up.<br/><img src="lamp.jpg" alt="A lamp"/></p>
<?page 2?><![CDATA[text that is <not> markup]]>
</body>
</html>
"""


CONTAINER = (
    b'<?xml version="1.0"?>\n<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container">'
    b'<rootfiles><rootfile full-path="%s" media-type="application/oebps-package+xml"/></rootfiles></container>\n'
)


NAV = b"""<?xml version="1.0" encoding="UTF-8"?>
<html xmlns="http://www.w3.org/1999/xhtml" xmlns:epub="http://www.idpf.org/2007/ops">
<head><title>Contents</title></head>
<body>
<nav epub:type="toc" id="toc"><h1>Contents</h1>
<ol>
<li><a href="ch1.xhtml">One</a></li>
<li><span>Part  the
 Second</span>
<ol>
<li><a href="text/ch2.xhtml#start">Two</a></li>
<li><a href="ch%203.xhtml#a-place">Three &amp; <em>a half</em></a><ol><li><a href="ch%203.xhtml#deeper">Deeper</a></li></ol></li>
</ol></li>
<li><a href="notes.xhtml">Notes</a></li>
<li><a href="nowhere.xhtml#x">Nowhere</a></li>
<li><a href="#toc">Here</a></li>
</ol></nav>
<nav epub:type="landmarks"><ol><li><a epub:type="bodymatter" href="ch1.xhtml">Start</a></li></ol></nav>
</body>
</html>
"""


DRAWING = b"""<?xml version="1.0" encoding="UTF-8"?>
<!-- A drawing with something of everything the renderer draws. -->
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 80 48" width="160" height="96">
  <title>Shapes</title>
  <rect width="100%" height="100%" fill="#eee"/>
  <g transform="translate(4 4)" fill="#444">
    <rect x="0" y="0" width="24" height="16" rx="3"/>
    <circle cx="40" cy="8" r="8" fill="black"/>
    <ellipse cx="60" cy="8" rx="10" ry="5" style="fill: rgb(50%, 50%, 50%); fill-opacity: .5"/>
    <g transform="rotate(15 16 30)">
      <polygon points="4,24 28,24 28,44 16,36 4,44" fill="#888" fill-rule="evenodd"/>
      <polyline points="8 28 24 28 16 34" fill="white"/>
    </g>
  </g>
  <path fill-rule="evenodd" d="M44 28h28v16h-28z M50 32v8h16v-8z" opacity="0.8"/>
  <path d="M46 30c2-4 5 4 8 0s4 5 1 6z" transform="translate(1)" fill="#222"/>
  <svg x="48" y="33" width="20" height="6" viewBox="0 0 100 100" preserveAspectRatio="none">
    <circle cx="50" cy="50" r="50" fill="&#35;222"/>
  </svg>
  <g display="none"><rect width="80" height="48"/></g>
</svg>
"""


LONG_DATA = b"M2 20" + b"l.3-.1 .05.2" * 120 + b"L38 22 2 22z"
