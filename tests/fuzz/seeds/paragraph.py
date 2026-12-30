"""The seeds of the fuzz target paragraph (tests/fuzz/paragraph_fuzz.cpp).

Its input: bytes 0 and 1 (the lines, the memory, the measure), then text.
"""

from __future__ import annotations

from .registry import TEXT, write


def make() -> None:
    text = TEXT.encode()

    def seed(
        name: str,
        width: int,
        written: bytes,
        *,
        first: bool = False,
        at_a_time: int = 0,
        least: bool = False,
        hyphenator: bool = True,
        cost: int = 2,
        face: int = 1,
        by_place: bool = False,
        pictures: bool = False,
    ) -> None:
        """`width` selects one of the target's eight line widths; `at_a_time`, one of its four ways of
        passing text; `cost`, one of its four costs for a hyphen; `face`, the measure; `by_place`, whether a
        line's end is wider the further into the measured text it comes; `pictures`, whether the styles 5, 6 and
        7 stand for pictures."""
        choices = width | (0x08 if first else 0) | (at_a_time << 4) | (0x40 if least else 0)
        choices |= 0x80 if hyphenator else 0
        more = cost | (face << 2) | (0x40 if by_place else 0) | (0x80 if pictures else 0)
        write("paragraph", name, bytes([choices, more]) + written)

    seed("a-paragraph", 5, text)
    seed("narrow-lines", 3, text, cost=0)
    seed("no-hyphenator", 4, text, hyphenator=False)
    seed("first-lines-narrower", 4, text, first=True)
    seed("a-byte-at-a-time", 4, text[:300], at_a_time=1)
    seed("seven-bytes-at-a-time-and-little-memory", 3, text, at_a_time=2, least=True)
    seed("every-character-as-wide", 3, text[:300], face=0)
    # Lines that hold a letter or two, and lines that hold none.
    seed("lines-narrower-than-a-word", 2, text[:300])
    seed("lines-narrower-than-a-letter", 1, text[:200], least=True)
    seed("lines-of-no-width-to-speak-of", 0, text[:120], face=0, first=True)
    # Lines that begin with spaces and tabs, in one style and in several, after
    # a line feed and after a line end requested, with a word that is long for
    # the line, a word that is too long, and spaces enough for several lines.
    listing = (
        b"  def f(x):\n    if x:\n\treturn 1\n  \t  return x\n    \n\n \x02 \x03\tstyles\x01\n" + b" " * 90
        + b"far in\n      immeasurably\n          " + b"wide" * 12 + b"\x00   after a line end\n    well-known, "
        b"and hy\xc2\xadphen\xc2\xadated\n   http://example.com/a/b\n  \xc2\xad  marks\n   "
    )
    seed("lines-that-begin-with-spaces", 4, listing)
    seed("lines-that-begin-with-spaces-on-narrow-lines", 3, listing, first=True, face=2)
    seed("lines-that-begin-with-spaces-a-byte-at-a-time", 2, listing, at_a_time=1, least=True, by_place=True)
    # A byte with no width, and then, in another style, a character wider
    # than the line: the two share one line, which is too wide because of
    # that one character.
    seed("a-byte-of-no-width-beside-a-character-too-wide", 0, b"\xb3\x06\xc3", face=0, first=True, cost=3)

    # A byte from 1 to 7 switches what follows to that style, and a byte of
    # 0 requests a line end: here in the middle of words as well as between
    # them.
    seed(
        "styles",
        4,
        b"The \x01lamp\x02 was l\x03i\x01t bef\x02ore any\x03one had \x04asked\x01 for it, \x05and \x06the "
        b"\x07harbour\x01 went on with its evening.",
        face=2,
    )
    seed("a-word-in-many-styles", 3, b"".join(bytes([1 + n % 7]) + b"ab" for n in range(60)) + b" and on", face=2)
    # A word joiner or U+FEFF after a dash, where no line may end: after a
    # dash between words, on either side of the dash between two years,
    # between two dashes, in a different style from the dash, and beside a
    # space.
    seed(
        "a-joiner-after-a-dash",
        3,
        "The lamp was lit—⁠before anyone asked, in 1914⁠–⁠1918, and so—﻿—it went "
        "on-﻿and on, the harbour—\x02⁠with\x01 its evening—⁠ and its lamp ⁠lit.".encode(),
        face=0,
    )
    seed(
        "a-joiner-after-a-dash-on-narrow-lines",
        7,
        "lit—⁠before 1914⁠–⁠1918 so—﻿—it on-﻿and".encode(),
        at_a_time=1,
    )
    # Punctuation that no line may begin with, after a dash: a question
    # mark, the quotation mark that closes interrupted speech, a bracket
    # that closes after a hyphen, the mark in a different style from the
    # dash, and an address, where a line may still end before a question
    # mark.
    seed(
        "closing-punctuation-after-a-dash",
        3,
        "“But what if—?” asked the keeper. “I was only going to—” and the lamp (half-) went—, "
        "and so—! it went, the harbour—\x02”\x01 lit, at http://example.com/lamp—?on=1 and on.".encode(),
        face=0,
    )
    seed(
        "closing-punctuation-after-a-dash-on-narrow-lines",
        7,
        "if—? to—” (half-) went—, so—! lit—\x02”\x01".encode(),
        at_a_time=1,
    )
    # A line end requested among a joiner's bytes, after a dash at the end
    # of a line of twenty characters: the word ends there, so there is no
    # joiner, and the line ends after the dash.
    seed(
        "a-line-end-asked-for-inside-a-joiner",
        3,
        "aaaaaaaaaa bbbbbbbb—".encode() + b"\xe2\x81\x00\xa0cccc dddd, and on\xe2\x80\x93\xef\x00\xbb\xbf it goes",
        face=0,
    )
    # Characters whose bytes are split across two styles, a soft hyphen
    # among them: each takes the style of its first byte. The second seed
    # has a word in which the second byte of a soft hyphen would be in a
    # ninth style.
    seed(
        "characters-in-two-styles",
        3,
        b"a caf\xc3\x03\xa9 r\x01\xc3\x04\xa9sum\xc3\x02\xa9, the lamp\xc2\x05\xadlighter\xe2\x06\x80\x8b "
        b"na\xc3\x07\xafve",
        face=2,
    )
    seed(
        "a-soft-hyphen-in-a-words-eighth-style-and-a-ninth",
        4,
        b"a\x01b\x02a\x03b\x04a\x05b\x06a\x07\xc2\x01\xad\x03ab\x04ab and on",
        face=2,
    )
    seed("line-ends", 4, b"The lamp was lit\nbefore anyone  \n  had asked\n\nfor it,\x00and the har\x00bour went\n", cost=1)

    # Places where a line may end that the text marks itself: hyphens and
    # dashes (and hyphens and dashes that are not such places), soft
    # hyphens, zero width spaces.
    seed(
        "hyphens-and-dashes",
        3,
        "a well-known lamp—lit by ten-twelve– not -ish nor 10-12, a--b, non‑breaking, self-\n".encode(),
    )
    seed(
        "soft-hyphens-and-zero-width-spaces",
        3,
        "the lamp­lighter of the har­bour​side, ­ and ​ un­happy­ one​­two".encode(),
    )
    seed("words-the-hyphenator-breaks", 3, b"hyphenation unhappy lamp cabbage abba Unhappy HYPHENATION abab " * 3)
    # Web and e-mail addresses, which show no hyphen and may end a line
    # where the Chicago Manual of Style allows, with punctuation around
    # them; words that are nearly addresses; and an address longer than the
    # longest word that the setter accepts whole.
    addresses = (
        "Write to keeper@harbour.test, or mailto:the_keeper@harbour.test, or see "
        "http://www.harbour-lights.test/lamps/lighter.html?lamp=lit&quay=dark#evening "
        "(and HTTPS://Lamp.Test/evening//late/~keeper/). The quay is at “www.quay.test”; harbour.test/lamplighter "
        "is not far, nor e.g. this, and/or that, 1.5/2 of it, U.S.lamps, or the lamplighter’s www."
    ).encode()
    seed("addresses", 4, addresses)
    seed("addresses-on-narrow-lines", 3, addresses, at_a_time=2)
    seed("an-address-too-long-for-a-word", 4, b"see http://lamp.test/" + b"harbour/" * 50 + b"evening and on")

    # Runs of bytes with no space in them: one longer than the setter accepts
    # as a word, one of multibyte characters, and one with combining marks
    # over letters.
    seed("a-word-too-long", 4, b"see " + b"harbour" * 100 + b" and on")
    seed("a-long-word-of-wide-characters", 3, "é\U00010428中".encode() * 90, at_a_time=3)
    seed("marks-over-letters", 2, "éàố ".encode() * 20)
    seed(
        "not-utf-8",
        3,
        b"lamp\xc0\xaflight ev\x80ening harb\xed\xa0\x80our \xff\xfe \xc2 \xe2\x80 half\xe2\x80\xc2\xad a\xcc b\xcd\xff",
    )

    # Spaces: in runs, of several kinds, and at either end.
    seed("spaces", 3, b"   The  lamp\t was \r\n lit   before \t\t anyone" + b" " * 300 + b"had asked.   ")
    # A run of spaces longer than the bytes that one call may examine.
    seed("a-long-run-of-spaces", 4, b"lamp" + b" " * 2500 + b"lit" + b"\t" * 900)
    seed("nothing-has-any-width", 3, text, face=3, least=True)
    # Lines whose ends add to their width by where in the word they come: at
    # hyphens shown, at soft hyphens, after dashes, inside addresses, and at
    # changes of style.
    ends = ("hyphenation unhappy­ness lamp—lighter abba well-known www.quay.test/lamps/lit \x01hyphen\x02ation "
            "and \x03har­bour​\x04side–\x01evening ").encode()
    # On lines wide enough that each of them fits with what it adds, and on
    # lines too narrow for that.
    seed("line-ends-wider-by-their-place", 4, ends * 6, cost=0, by_place=True)
    seed("line-ends-wider-by-their-place-in-every-style", 4, ends * 4, cost=0, face=2, by_place=True, at_a_time=2)
    seed("line-ends-wider-by-their-place-on-narrow-lines", 3, ends * 2, cost=0, by_place=True)
    seed("line-ends-too-wide-by-their-place", 2, b"harbour" * 5 + b" lamplighter x-harbour", face=0, by_place=True)
    seed("line-ends-wider-by-their-place-in-words-too-long", 2, b"harbour" * 40 + ends, by_place=True, least=True)
    # Pictures among the words, which a byte in the styles 5 to 7 stands for:
    # between words, beside letters, beside a soft hyphen and a dash, alone on
    # a line, and one that is wider than any line.
    drawn = ("A lamp \x05*\x01 lit, \x06*\x01harbour-\x05*\x01light, un\x06*\x01­happy\x05*\x02—\x06**\x01 and "
             "\x06*\x01\n \x07*\x01 so it went hyphen\x05*\x01ation, \x05é ̀\x01 on.").encode()
    seed("pictures-among-the-words", 4, drawn * 2, pictures=True, by_place=True)
    seed("pictures-on-narrow-lines", 3, drawn, face=2, cost=0, pictures=True, at_a_time=1)
    # Marks, and bytes that are no character, in the styles of pictures and
    # straight after a picture.
    marks = "\x06e\u0301a\u0300 \x07o\u0302\u0301 ".encode() + b"\x82\xcc\x81 \x06*\x01\x82\xcc\x81 e\xcc\x81 on"
    seed("marks-beside-pictures", 2, marks, pictures=True)
    seed("no-words", 4, b"  \t \n \x00 \xc2\xad \xe2\x80\x8b ")
    write("paragraph", "nothing", b"")
