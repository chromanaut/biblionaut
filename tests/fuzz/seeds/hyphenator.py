"""The seeds of the fuzz target hyphenator (tests/fuzz/hyphenator_fuzz.cpp).

Its input: byte 0 (how the input supplies the language, room for places), a table or patterns, then
words.
"""

from __future__ import annotations

import struct

from .registry import write


# A language invented for the purpose: its patterns, in TeX's notation, and
# words for them to match.
PATTERNS = [
    "1a", "1e", "1i", "1o", "1u", "hy3ph", ".un1", "4m1p", "n2at", "he2n", "hena4", "1na", "2io", "o2n", "1tio",
    "2ph.", "a1b2c", "l1l", "t2h", ".ha2", "e4d.", "1b", "1d", "2bb", "r1b",
]


WORDS = ["hyphenation", "Unhappy", "lamp", "HARBOUR", "evening", "the", "nobody", "lighted", "a", "", "millennium"]


class HyphenTable:
    """A hyphenation table (layout/hyphenator.h) written in the simplest
    way: the patterns' tree as it is, a state for every node that has
    children, and no sharing of anything that occurs twice. A seed can
    change the table's pieces before `data()` assembles them, to make a
    table that is wrong somewhere.

    `alphabet` holds the language's lowercase letters. Each is a letter of
    the table, and so is its uppercase form where it has one."""

    def __init__(self, patterns: list[str], left: int, right: int, alphabet: str = "abcdefghijklmnopqrstuvwxyz") -> None:
        number = {letter: at + 1 for at, letter in enumerate(alphabet)}
        # The tree: the node that each letter leads to from each node, and
        # the numbers of the pattern that ends at a node, encoded as the
        # table stores them.
        children: list[dict[int, int]] = [{}]
        numbers_at = [b""]
        self.deepest = 1
        for text in patterns:
            letters: list[int] = []
            numbers = [0]
            for character in text:
                if character.isdigit():
                    numbers[-1] = int(character)
                else:
                    letters.append(0 if character == "." else number[character])
                    numbers.append(0)
            node = 0
            for letter in letters:
                if letter not in children[node]:
                    children[node][letter] = len(children)
                    children.append({})
                    numbers_at.append(b"")
                node = children[node][letter]
            # Each nonzero number, with its place counted back from the
            # pattern's end.
            pairs = sorted((len(letters) - place, value) for place, value in enumerate(numbers) if value)
            numbers_at[node] = bytes([len(pairs)]) + bytes(byte for pair in pairs for byte in pair) if pairs else b""
            self.deepest = max(self.deepest, len(letters))

        # Each node that has children is a state. This computes where each
        # state's edges begin, the root's first. (The loop appends to the
        # list that it iterates over.)
        start = {0: 0} if children[0] else {}
        order = list(start)
        count = len(children[0])
        for node in order:
            for letter in sorted(children[node]):
                child = children[node][letter]
                if children[child]:
                    start[child] = count
                    count += len(children[child])
                    order.append(child)
        self.edges: list[list[int]] = []  # Each: the letter, the next state, the value.
        self.values = b""
        for node in order:
            for letter in sorted(children[node]):
                child = children[node][letter]
                value = 0
                if numbers_at[child]:
                    value = len(self.values) + 1
                    self.values += numbers_at[child]
                if letter == max(children[node]):
                    value |= 0x8000
                self.edges.append([letter, start.get(child, 0xFFFF), value])

        listed = {}
        for letter, which in number.items():
            listed[ord(letter)] = which
            if len(letter.upper()) == 1:
                listed[ord(letter.upper())] = which
        self.listed = sorted(listed.items())  # Each: the code point, which letter.
        self.version = 2
        self.language = b"en-US"
        self.left = left
        self.right = right
        self.widest = max([len(leading) for leading in children if leading], default=1)

    def data(self) -> bytes:
        header = b"BNHY" + bytes([self.version, self.left, self.right, self.deepest])
        header += struct.pack("<HHH", len(self.listed), len(self.edges), len(self.values))
        header += bytes([self.widest, len(self.language)]) + self.language
        listed = b"".join(struct.pack("<I", code_point)[:3] + bytes([which]) for code_point, which in self.listed)
        edges = b"".join(struct.pack("<BHH", *edge) for edge in self.edges)
        return header + listed + edges + self.values


def make() -> None:
    words = "\n".join(WORDS).encode()

    def table(name: str, room: int, language: HyphenTable, asked: bytes = words) -> None:
        write("hyphenator", name, bytes([room << 1]) + language.data() + asked)

    def patterns(name: str, room: int, left: int, right: int, written: str, asked: bytes = words) -> None:
        fewest = (left - 1) | ((right - 1) << 3)
        write("hyphenator", name, bytes([1 | (room << 1), fewest]) + written.encode() + b"\n" + asked)

    table("a-language", 7, HyphenTable(PATTERNS, 2, 3))
    table("little-room-for-places", 1, HyphenTable(PATTERNS, 1, 1))
    table("no-patterns", 7, HyphenTable([], 2, 2))

    # Letters of two, three and four bytes, some with capitals, and one
    # (the sharp s) with none.
    wider = HyphenTable(["1é", "é1t", "λ1λ", "1𐐨", "s2ß", "д1д", "1a", ".r2", "ß1e"], 1, 1, "aeilmnrstéßλд𐐨")
    table("letters-of-several-bytes", 7, wider,
          "résumé\nÉTÉ\nλλλλ\nΛΛλλ\nStraße\n𐐨𐐨𐐨𐐀\nдддаДД\nété-λλλ".encode())

    # Characters beyond ASCII that the language has no letter for, each
    # with the same low seven bits as a letter that it has: é as i, ï as o,
    # ü as an uppercase letter of that kind, ā as a, and the long s as a
    # word's end would have. The patterns allow a break before every
    # letter, so a break would appear beside each of these characters if
    # the hyphenator mistook it for that letter.
    table("characters-past-the-plain-ones", 7, HyphenTable(["1a", "1e", "1i", "1o", "1u", "1n", "1v", "1r"], 1, 1),
          "aéa\nnaïve\nüber\nrāna\noſo\nné\néé\nvoilà\n".encode())

    # A first state that differs from a correct one: two of its edges on
    # one letter, of which the hyphenator follows the first; and no edge
    # marked last, or more edges than the table declares a state may have,
    # so that some of its letters cannot be reached.
    twice = HyphenTable(PATTERNS, 1, 1)
    twice.edges[3][0] = twice.edges[1][0]
    twice.edges[6][0] = twice.edges[2][0]
    table("two-edges-of-the-first-state-on-one-letter", 7, twice)
    narrow = HyphenTable(PATTERNS, 1, 1)
    narrow.widest = 4
    table("a-first-state-wider-than-the-table-says", 7, narrow)
    onward = HyphenTable(PATTERNS, 1, 1)
    first_state = next(at for at, edge in enumerate(onward.edges) if edge[2] & 0x8000)
    onward.edges[first_state][2] &= 0x7FFF
    onward.widest = first_state + 6
    table("a-first-state-that-runs-on-into-the-next", 7, onward)

    # Words that contain characters other than letters, and words with
    # bytes that are not valid UTF-8: a character encoded in more bytes than
    # it needs (a slash, and then a letter, where a break would otherwise
    # fall), a lone continuation byte, half of a surrogate pair, a byte that
    # can begin no character, a code point beyond the last, and a character
    # cut short by the word's end.
    table("words-with-other-things-in-them", 7, HyphenTable(PATTERNS, 2, 2),
          b"well-known\ndon't\ne-mail\n3rd\nhalf/way\nlamp.\n(harbour)\nna\xc3\xafve")
    table("words-that-are-not-utf-8", 7, HyphenTable(PATTERNS, 2, 2), b"\n".join([
        b"lamp\xc0\xaflight", b"ev\xc1\xa5ning", b"even\x80ing", b"harb\xed\xa0\x80our", b"hyph\xf5\x80\x80\x80enation", b"\xff",
        b"noth\xf4\x90\x80\x80ing", b"nob\xe0\x80\xafody", b"lighted\xe2\x82",
    ]))

    # As long as a word may be, one letter longer, and far longer.
    table("words-too-long", 7, HyphenTable(PATTERNS, 2, 2),
          ("ab" * 31 + "a" + "\n" + "ab" * 32 + "\n" + "hyphenation" * 30).encode())

    # Tables that open but are wrong further in. Numbers that do not fit
    # their pattern: a place further back than the pattern is long, more
    # numbers than there are bytes for, and an edge whose numbers start past
    # the end of all the numbers.
    wrong = HyphenTable(PATTERNS, 2, 2)
    values = bytearray(wrong.values)
    values[1] = 200
    values[3] = 0x40
    wrong.values = bytes(values)
    wrong.edges[4][2] |= 0x7FFF
    table("numbers-that-are-not-their-patterns", 7, wrong)

    # No edge is marked as the last of its state, and the table declares
    # that a state may have 255 edges: the hyphenator reads each state on
    # into the states after it, and the last state on to the end of the
    # edges.
    endless = HyphenTable(PATTERNS, 2, 2)
    for edge in endless.edges:
        edge[2] &= 0x7FFF
    endless.widest = 255
    table("states-with-no-last-edge", 7, endless)

    astray = HyphenTable(PATTERNS, 2, 2)
    astray.edges[0][1] = 0xFFFE
    astray.edges[2][1] = len(astray.edges)
    astray.edges[5][1] = len(astray.edges) - 1
    table("edges-that-lead-past-the-last", 7, astray)

    # A tree that is not a tree: each edge leads back to the first state,
    # so that every run of these two letters is a pattern, up to the
    # longest pattern that the table allows.
    around = HyphenTable(["a1", "1b"], 1, 1, "ab")
    for edge in around.edges:
        edge[1] = 0
    around.deepest = 65
    around.widest = 255
    table("a-table-that-goes-round", 7, around, ("a" * 63 + "\n" + "ab" * 31 + "\nABBA\n" + "b" * 64).encode())

    most = HyphenTable(PATTERNS, 2, 3)
    most.deepest = 65
    most.widest = 255
    table("as-much-work-as-a-table-may-ask-for", 7, most)

    # Words that each cost nearly as much as any word may: from each letter,
    # the longest pattern there may be, through a state of 255 edges with the
    # letter's own the last, and as many numbers at each step as a pattern may
    # have. The target stops after the first of them.
    costly = HyphenTable(["a1"], 1, 1, "a")
    costly.edges = [[1, 1, 0x8000]] + [[2, 0xFFFF, 0]] * 254 + [[1, 1, 0x8001]]
    costly.values = bytes([66]) + bytes([0, 2]) * 66
    costly.deepest = 65
    costly.widest = 255
    table("words-that-cost-the-most", 7, costly, b"\n".join([b"a" * 63] * 16))

    # Tables that hold more than they declare, where the work allowed for a
    # word is so small that work that follows what a table holds, and not
    # what it declares, exceeds the bound at once: patterns longer than the
    # declared longest, states with more edges than the declared widest,
    # and a pattern with more numbers than it has places.
    longer = HyphenTable(["a1", "1b"], 1, 1, "ab")
    for edge in longer.edges:
        edge[1] = 0
    longer.deepest = 2
    longer.widest = 1
    table("patterns-longer-than-the-table-says", 7, longer, ("a" * 63 + "\n" + "ab" * 20 + "\nabba").encode())
    wide = HyphenTable(PATTERNS, 2, 3)
    wide.deepest = 1
    wide.widest = 1
    table("states-wider-than-the-table-says", 7, wide)
    crowded = HyphenTable(["a1"], 1, 1, "ab")
    crowded.values = bytes([200]) + bytes([1, 1]) * 200
    table("more-numbers-than-a-pattern-has-places", 7, crowded, ("a" * 40 + "\nabab\na").encode())

    # Tables that the hyphenator rejects.
    unordered = HyphenTable(PATTERNS, 2, 3)
    unordered.listed[3], unordered.listed[4] = unordered.listed[4], unordered.listed[3]
    table("letters-out-of-order", 7, unordered)
    other = HyphenTable(PATTERNS, 2, 3)
    other.version = 1
    other.language = b""
    table("another-version", 7, other)
    unnamed = HyphenTable(PATTERNS, 2, 3)
    unnamed.language = b""
    table("a-language-that-names-none", 7, unnamed)
    odd = HyphenTable(PATTERNS, 2, 3)
    odd.language = bytes(range(0xFF, 0xFF - 32, -1))
    table("a-language-of-any-bytes-as-long-as-may-be", 7, odd)
    too_long = HyphenTable(PATTERNS, 2, 3)
    too_long.language = b"x" * 33
    table("a-language-longer-than-may-be", 7, too_long)
    none_before = HyphenTable(PATTERNS, 2, 3)
    none_before.left = 0
    table("no-letters-before-a-break", 7, none_before)
    end_listed = HyphenTable(PATTERNS, 2, 3)
    end_listed.listed[0] = (end_listed.listed[0][0], 0)
    table("a-letter-that-is-a-words-end", 7, end_listed)
    write("hyphenator", "cut-short", bytes([7 << 1]) + HyphenTable(PATTERNS, 2, 3).data()[:-7])
    write("hyphenator", "nothing", b"")

    patterns("patterns", 7, 2, 3, " ".join(PATTERNS))
    patterns("patterns-and-little-room", 2, 1, 1, " ".join(PATTERNS))
    patterns("patterns-that-disagree", 7, 1, 1, "1a 2a a1 a2 1a1 3a4 a3b b4a .a5 5a. .1b b1. 1ab1 a6b",
             b"abba\nbaobab\nAb\nba\na\nabababababab\nbbbbaaaa")
    patterns("no-patterns-in-text", 7, 2, 2, "")
    patterns("patterns-that-are-not", 7, 2, 2, "123 . .. a..b 4 hy3phenationally9longer {}~ 1é",
             b"hyphenationally\nlonger\nab\n" + b"a" * 70)
