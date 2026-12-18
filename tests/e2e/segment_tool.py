#!/usr/bin/env python3
"""End-to-end check of the chapters `bn-bundle` writes and reads, run by CTest.

A book's bundle holds each chapter of the book as a segment
(epub/segment.h). `bn-bundle write-chapter` writes a segment from text,
with the code the firmware writes segments with; `bn-bundle chapter`
and `bn-bundle find` read a segment with the code the firmware reads
segments with. This script uses a second writer and a second reader,
written from the format and sharing none of that code
(reference/segment.py). It makes up chapters, and checks the work of each
side with the other:

  - this script reads what the tool writes: every block, with its
    style, its items and its characters; every id, both in its block and
    at the place where the chapter gave it; the index's record of each
    block; the pictures' sizes and the languages; and every checksum, of
    each block, each page and the directory. What it reads is the
    chapter that the text described. The chapter's record in the bundle
    agrees with what this script computes: its blocks, its characters,
    its text by class of font family, and the rows of characters it
    uses. Its page of characters holds the characters its text uses,
    except those of any row met after the 120th, which are left out and
    counted, and `bn-bundle chapter` prints them;
  - the tool reads what this script writes: `bn-bundle chapter` prints
    the chapter that the text described, line for line, and `bn-bundle
    find` reports where each block, count of characters, place in the
    source and id is, as this script computes it;
  - the tool writes what it prints of a chapter back as the same
    chapter;
  - the tool reports a segment with a byte changed as damaged.

usage: segment_tool.py BN_BUNDLE WORK_DIR
"""

from __future__ import annotations

import random
import shutil
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.dont_write_bytecode = True  # Or Python leaves compiled copies of the tests' scripts beside them.

import epub_tool  # noqa: E402  (found through the path set just above)
from reference.segment import (  # noqa: E402
    FIELDS, MOST_BLOCK, MOST_OUTER_MARKERS, MOST_ROWS, NO_PICTURE, commit, facts_of, printable, read_segment, record_of,
    runs_of, slots_of, to_text, write_segment)
from support import Failure, expect, run  # noqa: E402

WORDS = ["the ", "quick ", "brown ", "fox ", "café ", "naïve ", "— ", "漢字 ", "\U0001f600 ",
         "jumps ", "αβγ ", "over ", "back\\slash ", "a\ttab "]


# ---- A made-up chapter, in the form that reference/segment.py describes ----

def words(rng: random.Random, size: int) -> bytes:
    text = ""
    while len(text.encode()) < size:
        text += rng.choice(WORDS)
    return text.encode()


def length(rng: random.Random) -> tuple:
    return (rng.randrange(-100, 300), rng.randrange(0, 300), rng.randrange(0, 6400))


def style_of(rng: random.Random) -> dict:
    """Some of the fields a block may have, each with values chosen at random."""
    style = {}
    if rng.random() < 0.4:
        return style
    for name, packing in FIELDS:
        if rng.random() < 0.25:
            if name == "align":
                values = (rng.randrange(6),)
            elif name == "direction":
                values = (rng.randrange(2),)
            elif name == "line":
                values = (rng.choice([0, 1200, 1500]),) + length(rng)
            elif name == "marker":
                values = (rng.randrange(10), rng.randrange(1 << 32))
                # The outer markers come from a generator of their own, seeded from the marker's values, so that
                # every value drawn after them is the one it would be without them, and the chapters that other
                # tests generate keep the cases they were written to have.
                own = random.Random((values[0] << 32) | values[1])
                for _ in range(own.randrange(MOST_OUTER_MARKERS + 1)):
                    values += (own.randrange(10), own.randrange(1 << 32)) + length(own)
            elif name == "table":
                values = (rng.randrange(9), rng.randrange(700), rng.randrange(30), 1 + rng.randrange(3),
                          1 + rng.randrange(4), rng.randrange(2), 1 + rng.randrange(3))
            elif name == "starts":
                row = rng.randrange(40)
                table = row + rng.randrange(400)
                columns = rng.randrange(256)
                values = (row, table, columns)
            elif packing == "<hhh":
                values = length(rng)
            elif packing == "<H":
                values = (rng.randrange(65536),)
            else:
                values = (rng.randrange(4), rng.randrange(5))
            style[name] = (values, rng.random() < 0.5)
    return style


def with_starts(chapter: dict) -> dict:
    """Returns the chapter with each block in a cell recording how far back its row and its table begin, as the
    importer records it, and with no other block recording it. A row is a run of consecutive blocks in the same row
    of the same table, a table that is in no cell; a block in a table inside a cell belongs to the row it is in. A
    table is a run of consecutive rows. A block in no cell ends both."""
    things = chapter["things"]
    number = 0
    open_row, key, row_first, table_first, first_row = False, None, 0, 0, 0
    for index, thing in enumerate(things):
        if thing[0] != "block":
            continue
        style = dict(thing[4])
        style.pop("starts", None)
        table, row, _, _, _, _, depth = style["table"][0] if "table" in style else (0, 0, 0, 0, 0, 0, 0)
        if depth == 0:
            open_row = False
        else:
            if not open_row:
                open_row, key, row_first, table_first, first_row = True, None, number, number, 0
            elif depth == 1 and key is not None and key[0] != table:
                key, row_first, table_first, first_row = None, number, number, 0
            elif depth == 1 and key is not None and key[1] != row:
                row_first = number
            if depth == 1:
                key = (table, row)
            # A block after the table's first row records how far the first row's cells of the outermost table reach.
            if row_first == table_first and depth == 1:
                first_row = max(first_row, style["table"][0][2] + max(style["table"][0][4], 1))
            columns = 0 if row_first == table_first else min(first_row, 255)
            style["starts"] = ((min(number - row_first, 65535), min(number - table_first, 65535), columns), False)
        things[index] = thing[:4] + (style,)
        number += 1
    return chapter


def with_tables(chapter: dict, seed: int) -> dict:
    """Returns the chapter with runs of its blocks turned into the cells of tables, in rows of two to eighteen cells
    (now and then a cell that spans two columns, or a block one table deeper), and with its blocks then marked as the
    importer marks them."""
    rng = random.Random(seed)
    table = left = row = column = across = 0
    for index, thing in enumerate(chapter["things"]):
        if thing[0] != "block":
            continue
        style = dict(thing[4])
        style.pop("table", None)
        if left == 0 and rng.random() < 0.3:
            table, left, row, column, across = table + 1, 2 + rng.randrange(30), 0, 0, rng.choice([2, 2, 3, 4, 18])
        if left > 0:
            span = 2 if rng.random() < 0.1 else 1
            depth = 2 if rng.random() < 0.1 else 1
            style["table"] = ((table, row, column, 1, span, 0, depth), False)
            column += 1
            if column >= across:
                row, column = row + 1, 0
            left -= 1
        chapter["things"][index] = thing[:4] + (style,)
    return with_starts(chapter)


def make_chapter(seed: int, blocks: int, languages: list[bytes], long_text: bool) -> dict:
    """Makes a chapter of `blocks` blocks, the same for the same seed, in the form that bn-bundle prints: an id comes
    between two blocks or after text or a picture, and text never follows text directly."""
    rng = random.Random(seed)
    spacings = random.Random(seed)  # Draws the letter spacing, so that the rest of the chapter does not depend on it.
    things: list[tuple] = []
    shown: set[int] = set()
    source = 40
    ids = 0

    def an_id() -> None:
        nonlocal ids
        name = b"id-%d" % ids + (b"x" * rng.randrange(150) if rng.random() < 0.3 else b"")
        ids += 1
        things.append(("id", name))

    def some_text(size: int) -> int:
        added = words(rng, size)
        if things[-1][0] == "text":
            things[-1] = ("text", things[-1][1] + added)
        else:
            things.append(("text", added))
        return len(added)

    for _ in range(blocks):
        for _ in range(rng.choice([0, 0, 0, 0, 0, 1, 2])):
            an_id()
        kind = rng.choice([1] * 12 + [2, 2, 3, 3, 4, 5, 6, 6])
        source += rng.randrange(900)
        things.append(("block", kind, 1 + rng.randrange(6) if kind == 2 else 0, source, style_of(rng)))
        if kind == 4:
            number = rng.randrange(40)
            shown.add(number)
            things.append(("picture", number, 0, length(rng), length(rng), words(rng, rng.randrange(100))))
        elif kind != 5:
            room = MOST_BLOCK - 256  # Leaves room for the pictures, and for what words() adds past the size requested.
            for _ in range(1 + rng.randrange(4)):
                if rng.random() < 0.5:
                    things.append(("style", rng.randrange(128), rng.randrange(128), rng.randrange(6),
                                   rng.random() < 0.5, rng.randrange(len(languages) + 1), 600 + rng.randrange(900),
                                   spacings.choice((0, spacings.randrange(-32768, 32768)))))
                link = rng.random() < 0.2
                if link:
                    things.append(("link", rng.randrange(3), rng.randrange(60),
                                   b"" if rng.random() < 0.3 else b"to-%d" % rng.randrange(900)))
                size = rng.randrange(30) if long_text else 9
                size = 9000 + rng.randrange(9000) if size == 0 else 1500 + rng.randrange(3000) if size < 3 else \
                    1 + rng.randrange(300)
                room -= some_text(max(min(size, room), 1))
                if rng.random() < 0.3:
                    an_id()
                    if rng.random() < 0.5:
                        room -= some_text(max(min(1 + rng.randrange(40), room), 1))
                if rng.random() < 0.15:
                    number = NO_PICTURE if rng.random() < 0.2 else rng.randrange(40)
                    if number != NO_PICTURE:
                        shown.add(number)
                    things.append(("picture", number, 1, length(rng), length(rng), b"a picture"))
                    if rng.random() < 0.3:
                        an_id()
                if link:
                    things.append(("endlink",))
        # Now and then a block records that the next block carries it on, which changes only a byte of its end item.
        things.append(("end", "carried-on") if rng.random() < 0.1 else ("end",))
    if rng.random() < 0.6:
        an_id()
    sizes = {number: (100 + number, 200 + number) for number in sorted(shown) if number % 3 != 0}
    return {"state": rng.choice(["whole", "cut-short"]), "reason": rng.randrange(256),
            "source_bytes": source + rng.randrange(5000), "languages": list(languages), "sizes": sizes,
            "things": things}


# ---- The comparisons ----

def check_characters(tool: str, bundle: Path, number: int, facts: dict, read: dict, what: str) -> set[int]:
    """Checks that a chapter's page of characters, as this script reads it, holds the characters worked out from its
    text, and that bn-bundle chapter prints them; returns the characters."""
    wanted = set().union(*facts["kept"].values())
    expect(read["kept"] == wanted and read["whole"] == facts["whole"], f"{what}'s page of characters differs from the "
           "characters of its text")
    said = [line for line in run(tool, "chapter", bundle, number).stdout.decode().split("\n")
            if line.startswith("# characters:")]
    expect(said == [f"# characters: {len(wanted)} in {len(facts['kept'])} row{'' if len(facts['kept']) == 1 else 's'}"
                    f"{'' if facts['whole'] else ', and more with no room'}{': ' + runs_of(wanted) if wanted else ''}"],
           f"the characters bn-bundle prints of {what}: {said}")
    return wanted


def printed(tool: str, bundle: Path, number: int) -> bytes:
    """Returns what bn-bundle chapter prints, without the lines that describe the chapter and are not part of it."""
    ran = run(tool, "chapter", bundle, number)
    expect(ran.returncode == 0, f"bn-bundle chapter {number} exited with {ran.returncode}: {ran.stderr.decode()!r}")
    return b"".join(line + b"\n" for line in ran.stdout.split(b"\n")[:-1] if not line.startswith(b"#"))


def same_text(got: bytes, want: bytes, what: str) -> None:
    if got == want:
        return
    got_lines, want_lines = got.split(b"\n"), want.split(b"\n")
    for number, (one, other) in enumerate(zip(got_lines, want_lines)):
        if one != other:
            raise Failure(f"{what}: line {number + 1} is {one[:200]!r}, and the chapter has {other[:200]!r}")
    raise Failure(f"{what}: {len(got_lines)} lines, and the chapter has {len(want_lines)}")


def check_finds(tool: str, bundle: Path, number: int, chapter: dict, offsets: list[int], seed: int,
                many: bool) -> int:
    """Compares bn-bundle find with where each place is according to the chapter's things: at a few places, or at
    many if `many` is true. Returns how many places it looked for."""
    facts = facts_of(chapter)
    blocks = facts["blocks"]
    rng = random.Random(seed)

    def said(what: str, value) -> str:
        ran = run(tool, "find", bundle, number, what, value)
        expect(ran.returncode == 0, f"bn-bundle find {what} {value!r} exited with {ran.returncode}: "
               f"{ran.stderr.decode()!r}")
        return ran.stdout.decode().strip()

    def place(block: int, into: int) -> str:
        if block == len(blocks):
            return f"end block={block} before={facts['characters']}"
        found = blocks[block]
        return (f"block={block} offset={offsets[block]} before={found['before']} source={found['source']} "
                f"kind={found['kind']} breaking={found['breaking']} into={into}")

    looked = 0
    some = {0, len(blocks) - 1}
    if many:
        some |= {255, 256, 257} | {rng.randrange(len(blocks)) for _ in range(6)}
    for block in sorted(block for block in some if 0 <= block < len(blocks)):
        found = blocks[block]
        expect(said("block", block) == place(block, 0), f"find block {block}: {said('block', block)}")
        for into in {0, found["characters"] // 2, found["characters"] - 1}:
            got = said("characters", found["before"] + into)
            expect(got == place(block, into), f"find characters {found['before'] + into}: {got}")
        # The last block that began at or before the place.
        last = max(index for index, other in enumerate(blocks) if other["source"] <= found["source"])
        got = said("source", found["source"])
        expect(got == place(last, 0), f"find source {found['source']}: {got}, and block {last} is the last to begin "
               "at or before it")
        looked += 5
    expect(said("block", len(blocks)) == "none", "bn-bundle find finds a block that the chapter does not have")
    expect(said("characters", facts["characters"]) == place(len(blocks), 0), "bn-bundle find reports the wrong place "
           "after the last character")
    expect(said("source", 0) == place(max([0] + [index for index, other in enumerate(blocks) if other["source"] == 0]),
                                      0), "bn-bundle find reports the wrong place before every block")
    seen = set()
    for name, block, into in facts["ids"]:
        if name in seen or rng.random() < (0.9 if many else 0.98):
            continue
        seen.add(name)
        got = said("id", printable(name).decode())
        expect(got == place(block, into), f"find id {name[:40]!r}: {got}")
        looked += 1
    expect(said("id", "no-such-id") == "none", "bn-bundle find finds an id that the chapter does not have")
    return looked + 4


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    tool = sys.argv[1]
    work = Path(sys.argv[2])
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    try:
        book = epub_tool.books(work)[0]
        bundle = work / "book.bundle"
        ran = run(tool, "make", book, bundle, "--written", 1_795_000_000)
        expect(ran.returncode == 0, f"bn-bundle make exited with {ran.returncode}")
        documents = slots_of(bundle.read_bytes())["documents"]
        expect(documents >= 12, f"the book has only {documents} documents")

        chapters = [make_chapter(1, 40, [], True),
                    with_tables(make_chapter(2, 300, [b"fr", b"grc", b"en-GB"], False), 2),
                    make_chapter(3, 0, [], False), make_chapter(4, 120, [b"de"], True),
                    with_tables(make_chapter(5, 600, [], False), 5)]
        blocks = looked = 0
        for number, chapter in enumerate(chapters):
            text = to_text(chapter)
            facts = facts_of(chapter)
            blocks += len(facts["blocks"])

            # This script reads what the tool writes.
            described = work / f"chapter-{number}.txt"
            described.write_bytes(text)
            ran = run(tool, "write-chapter", bundle, 2 * number, described)
            expect(ran.returncode == 0, f"bn-bundle write-chapter {number} exited with {ran.returncode}: "
                   f"{ran.stderr.decode()!r}")
            data = bundle.read_bytes()
            record = record_of(data, 2 * number)
            read = read_segment(data, record)
            same_text(to_text(read), text, f"chapter {number} as the tool wrote it")
            tables = [{"first": table["first"], "columns": table["columns"]} for table in facts["tables"]]
            expect(read["tables"] == tables, f"chapter {number}'s tables as bn-bundle wrote them: "
                   f"{read['tables'][:3]}, and the chapter's are {tables[:3]}")
            expect((record["blocks"], record["characters"], record["left_out"]) ==
                   (len(facts["blocks"]), facts["characters"], facts["left_out"]), f"chapter {number}'s record: {record}")
            columns = [line for line in run(tool, "chapter", bundle, 2 * number).stdout.split(b"\n")
                       if line.startswith(b"# columns ")]
            expect(columns == [b"# columns of the table at block %d:" % table["first"]
                               + b"".join(b" %d/%d" % column for column in table["columns"]) for table in tables],
                   f"the columns bn-bundle prints of chapter {number}: {columns[:3]}")
            expect(record["classes"] == facts["classes"], f"chapter {number}'s record counts text by class as "
                   f"{record['classes']}, and the chapter has {facts['classes']}")
            expect(record["rows"] == facts["rows"], f"chapter {number}'s record has the wrong count of rows of "
                   "characters")
            wanted = check_characters(tool, bundle, 2 * number, facts, read, f"chapter {number}")
            expect(ran.stdout.decode().startswith(f"blocks={len(facts['blocks'])} characters={facts['characters']} "
                                                  f"bytes={record['segment_bytes']} "),
                   f"bn-bundle write-chapter prints a different summary: {ran.stdout!r}")
            # The tool writes text items of at most a kilobyte, however long the text it was given.
            same_text(printed(tool, bundle, 2 * number), text, f"chapter {number}, written and printed by the tool")
            if facts["blocks"]:
                looked += check_finds(tool, bundle, 2 * number, chapter, [found["offset"] for found in read["blocks"]],
                                      number, number in (1, 4))

            # The tool reads what this script writes.
            segment, said = write_segment(chapter, number)
            data = commit(bundle.read_bytes(), 2 * number + 1, segment, said)
            bundle.write_bytes(data)
            mine = read_segment(data, record_of(data, 2 * number + 1))
            same_text(to_text(mine), text, f"chapter {number} as this wrote it, read here")
            expect(mine["kept"] == wanted, f"chapter {number}'s page of characters, as this script wrote and read it, "
                   "is wrong")
            expect(mine["tables"] == tables, f"chapter {number}'s tables, as this script wrote and read them, are "
                   "wrong")
            same_text(printed(tool, bundle, 2 * number + 1), text, f"chapter {number} as this wrote it")
            if facts["blocks"]:
                looked += check_finds(tool, bundle, 2 * number + 1, chapter,
                                      [found["offset"] for found in mine["blocks"]], number + 100, number == 1)
            info = run(tool, "info", bundle).stdout.decode()
            line = (f"chapter {2 * number + 1}: {'whole' if said['state'] == 1 else 'cut short'}, {said['blocks']} "
                    f"blocks, {said['characters']} characters, {said['left_out']} left out, {len(segment)} bytes at ")
            expect(line in info, f"bn-bundle info has no line beginning {line!r}")

        # The tool writes a chapter that it printed back as the same chapter.
        again = work / "again.txt"
        again.write_bytes(run(tool, "chapter", bundle, 7).stdout)
        ran = run(tool, "write-chapter", bundle, 11, again)
        expect(ran.returncode == 0, "bn-bundle write-chapter of a chapter that it printed exited with "
               f"{ran.returncode}")
        same_text(printed(tool, bundle, 11), to_text(chapters[3]), "a chapter written from what was printed")

        # The chapters written first are unchanged after ten more chapters.
        data = bundle.read_bytes()
        same_text(to_text(read_segment(data, record_of(data, 0))), to_text(chapters[0]), "the first chapter, at the end")

        # The tool reports a segment with a byte changed as damaged, wherever the byte is.
        record = record_of(data, 3)
        heads = {place - back for place in read_segment(data, record)["pages"] for back in (1, 2, 3, 4)}
        changed = 0
        for at in list(range(0, record["directory_offset"], 2999)) + [record["directory_offset"] + 9,
                                                                     record["segment_bytes"] - 1]:
            if at in heads:
                continue  # No checksum covers the four bytes before a page.
            spoiled = bytearray(data)
            spoiled[record["segment_offset"] + at] ^= 0x10
            (work / "spoiled.bundle").write_bytes(spoiled)
            ran = run(tool, "chapter", work / "spoiled.bundle", 3)
            expect(ran.returncode == 1 and b"damaged" in ran.stderr,
                   f"byte {at} of a segment changed: bn-bundle chapter exited with {ran.returncode}, {ran.stderr!r}")
            changed += 1

        # The tool reports each request that it cannot carry out.
        ran = run(tool, "chapter", bundle, 10)
        expect(ran.returncode == 1 and b"not imported" in ran.stderr, "a chapter that has not been imported: "
               f"{ran.stderr!r}")
        ran = run(tool, "chapter", bundle, documents)
        expect(ran.returncode == 1 and b"no chapter" in ran.stderr, "a chapter that the book does not have: "
               f"{ran.stderr!r}")
        (work / "bad.txt").write_bytes(b"chapter whole 0 0\nblock paragraph 0 0\ntext fine\nsomething else\nend\n")
        ran = run(tool, "write-chapter", bundle, 10, work / "bad.txt")
        expect(ran.returncode == 1 and b"bad.txt:4: not a line of a chapter" in ran.stderr,
               f"text that is not a chapter: {ran.returncode} {ran.stderr!r}")
        (work / "bad.txt").write_bytes(b"chapter whole 0 0\ntext outside a block\n")
        ran = run(tool, "write-chapter", bundle, 10, work / "bad.txt")
        expect(ran.returncode == 1 and b"bad.txt:2: misused" in ran.stderr, f"text outside a block: {ran.stderr!r}")
        expect(record_of(bundle.read_bytes(), 10)["state"] == 0, "bn-bundle committed a chapter that it could not "
               "write")
        # A block whose place in the source is not known begins where the block before it began.
        (work / "unplaced.txt").write_bytes(b"chapter whole 0 900\nblock paragraph 0 500\ntext a\nend\n"
                                            b"block paragraph 0 -\ntext b\nend\n")
        ran = run(tool, "write-chapter", bundle, 10, work / "unplaced.txt")
        expect(ran.returncode == 0, f"a block with no place in the source: {ran.returncode} {ran.stderr!r}")
        expect(printed(tool, bundle, 10).count(b"block paragraph 0 500\n") == 2,
               f"bn-bundle prints a block with no place in the source as {printed(tool, bundle, 10)!r}")
        ran = run(tool, "find", bundle, 0, "nothing", 3)
        expect(ran.returncode == 2, f"bn-bundle find with an unknown kind of place exited with {ran.returncode}")

        # A character from each of 125 rows, five more than a page of characters has room for, written by the tool
        # and by this script.
        crowded = {"state": "whole", "reason": 0, "source_bytes": 10, "languages": [], "sizes": {},
                   "things": [("block", 1, 0, 0, {}),
                              ("text", "".join(chr((row << 8) + 0x41) for row in range(1, 126)).encode()),
                              ("end",)]}
        facts = facts_of(crowded)
        expect(len(facts["kept"]) == MOST_ROWS and not facts["whole"], "the script computes the wrong rows for the "
               "crowded chapter")
        (work / "crowded.txt").write_bytes(to_text(crowded))
        ran = run(tool, "write-chapter", bundle, 10, work / "crowded.txt")
        expect(ran.returncode == 0, f"bn-bundle write-chapter of the crowded chapter exited with {ran.returncode}")
        data = bundle.read_bytes()
        expect(record_of(data, 10)["left_out"] == 1, "bn-bundle does not leave out the crowded chapter's rows beyond "
               "the limit")
        check_characters(tool, bundle, 10, facts, read_segment(data, record_of(data, 10)), "the crowded chapter")
        segment, said = write_segment(crowded, 7)
        bundle.write_bytes(commit(bundle.read_bytes(), 10, segment, said))
        data = bundle.read_bytes()
        check_characters(tool, bundle, 10, facts, read_segment(data, record_of(data, 10)),
                         "the crowded chapter as this wrote it")
    except Failure as failure:
        print(f"FAILED: {failure}", file=sys.stderr)
        return 1
    shutil.rmtree(work, ignore_errors=True)
    print(f"bn-bundle and Python agree on {2 * len(chapters)} chapters of {blocks} blocks, each written by one and "
          f"read by the other; on {looked} places searched for in them; and that {changed} segments with a byte "
          "changed are damaged.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
