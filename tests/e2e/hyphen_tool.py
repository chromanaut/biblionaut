#!/usr/bin/env python3
"""End-to-end check of bn-hyphen, and through it of the hyphenator and the tables it reads, run by CTest.

The unit tests state what the hyphenator should produce from tables written
for them. Here the test compares bn-hyphen with a second way of breaking the
same words that shares none of its code: the patterns stored in a dictionary
as they were written, and every substring of a word looked up in it.

For each language, generated at random, with letters of one byte and of
several, patterns of every shape, words written out with their breaks, and
sometimes a list of the letters' other forms:

  - `bn-hyphen pack` must make a table of it, recording which language it is
    for, and report how much went in;
  - `bn-hyphen words` must break every word as the second way does: words of
    the language's letters, in capitals and small letters, with other
    characters among them, and longer than the longest word it considers;
  - `bn-hyphen words --count` must count what it broke;
  - `bn-hyphen info` must report the table's language and the rest of what
    it was made with.

It also checks a word whose breaks are known, and that bn-hyphen refuses
what is not a set of patterns, a language's tag longer than a table holds,
what is not a table, and a table of the format's first version.

usage: hyphen_tool.py BN_HYPHEN WORK_DIR
"""

from __future__ import annotations

import random
import shutil
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.dont_write_bytecode = True  # Or Python leaves compiled copies of the tests' scripts beside them.

from support import Failure, expect  # noqa: E402

LONGEST_WORD = 63  # In characters: a longer word gets no places to break.

# Letters a made-up language may have: of one byte, two, three and four.
LETTERS = "abcdefg" + "éñöж" + "λ" + "ḉ" + "𝒶"
# Characters that are never letters of a language.
OTHERS = "0123456789'-—!ŧ€"


class Language:
    """A language as the test passes it to bn-hyphen, and as the second way stores it."""

    def __init__(self, rng: random.Random):
        self.letters = rng.sample(LETTERS, rng.randint(2, 6))
        self.left = rng.randint(1, 3)
        self.right = rng.randint(1, 3)

        # The patterns as they are written, and as letters -> numbers.
        self.pattern_text: list[str] = []
        self.patterns: dict[str, list[int]] = {}
        for _ in range(rng.randint(0, 80)):
            letters = "".join(rng.choice(self.letters) for _ in range(rng.randint(1, 6)))
            if rng.randrange(6) == 0:
                letters = "." + letters
            if rng.randrange(6) == 0:
                letters = letters + "."
            numbers = [rng.randrange(10) if rng.randrange(3) == 0 else 0 for _ in range(len(letters) + 1)]
            if letters.startswith("."):
                numbers[0] = 0  # Nothing is written before the mark for a word's start,
            if letters.endswith("."):
                numbers[-1] = 0  # or after the one for its end.
            written = "".join((str(number) if number else "") + letter for number, letter in zip(numbers, letters))
            written += str(numbers[-1]) if numbers[-1] else ""
            self.pattern_text.append(written)
            # A pattern that appears twice keeps the larger of its numbers at each place.
            before = self.patterns.get(letters, [0] * len(numbers))
            self.patterns[letters] = [max(a, b) for a, b in zip(before, numbers)]

        # Words written out with their breaks: the word -> how many letters come before each break.
        self.exception_text: list[str] = []
        self.exceptions: dict[str, set[int]] = {}
        for _ in range(rng.randrange(6)):
            word = "".join(rng.choice(self.letters) for _ in range(rng.randint(2, 8)))
            if word in self.exceptions:
                continue
            breaks = {before for before in range(1, len(word)) if rng.randrange(3) == 0}
            self.exceptions[word] = breaks
            self.exception_text.append("".join(("-" if i in breaks else "") + letter for i, letter in enumerate(word)))

        # The language's letters are those that its patterns and those words
        # use, and any others that its list of letters names. The characters
        # that represent them are each letter itself and its other forms.
        # With no list, a to z have their capitals as other forms.
        used = sorted({letter for text in list(self.patterns) + list(self.exceptions) for letter in text} - {"."})
        self.unused = [letter for letter in self.letters if letter not in used]
        self.forms = {letter: letter for letter in used}
        self.letter_lines: list[str] | None = None
        if rng.randrange(2) == 0:
            self.letter_lines = []
            for letter in used:
                capital = letter.upper()
                if len(capital) == 1 and capital != letter and rng.randrange(4) != 0:
                    self.forms[capital] = letter
                    self.letter_lines.append(letter + capital)
            # A letter of the language that no pattern has.
            spare = [letter for letter in LETTERS if letter not in self.letters]
            if spare and rng.randrange(2) == 0:
                extra = rng.choice(spare)
                self.forms[extra] = extra
                self.letter_lines.append(extra)
        else:
            for letter in used:
                if "a" <= letter <= "z":
                    self.forms[letter.upper()] = letter

    def places_in(self, stretch: str) -> set[int]:
        """Where a stretch of letters may be broken: how many letters come before each break."""
        if stretch in self.exceptions:
            places = set(self.exceptions[stretch])
        else:
            marked = "." + stretch + "."
            levels = [0] * (len(marked) + 1)
            for start in range(len(marked)):
                for end in range(start + 1, len(marked) + 1):
                    numbers = self.patterns.get(marked[start:end])
                    if numbers:
                        for place, number in enumerate(numbers):
                            levels[start + place] = max(levels[start + place], number)
            places = {before for before in range(1, len(stretch)) if levels[before + 1] % 2 == 1}
        return {before for before in places if before >= self.left and len(stretch) - before >= self.right}

    def broken(self, word: str) -> str:
        """The word with a - at every place it may be broken."""
        if len(word) > LONGEST_WORD:
            return word
        letters = [self.forms.get(character) for character in word]
        breaks: set[int] = set()
        start = 0
        while start < len(word):
            if letters[start] is None:
                start += 1
                continue
            end = start
            while end < len(word) and letters[end] is not None:
                end += 1
            breaks |= {start + before for before in self.places_in("".join(letters[start:end]))}
            start = end
        return "".join(("-" if i in breaks else "") + character for i, character in enumerate(word))

    def words(self, rng: random.Random, count: int) -> list[str]:
        # A language with no patterns has no letters; its words then consist
        # of characters that are not letters.
        shapes = list(self.forms) or list(OTHERS)
        others = list(OTHERS) + self.unused
        found = []
        for _ in range(count):
            kind = rng.randrange(10)
            if kind == 0 and self.exceptions:
                word = rng.choice(sorted(self.exceptions))
                if rng.randrange(2) == 0:
                    word = rng.choice(others) + word + rng.choice(others)
            elif kind == 1:
                # With characters that are not letters among its letters.
                word = "".join(rng.choice(shapes + others) for _ in range(rng.randint(1, 30)))
            elif kind == 2:
                # About as long as the longest word that is considered, and longer.
                word = "".join(rng.choice(shapes) for _ in range(rng.randint(LONGEST_WORD - 2, LONGEST_WORD + 2)))
            else:
                word = "".join(rng.choice(shapes) for _ in range(rng.randint(1, 24)))
            found.append(word)
        return found


def run(tool: str, *arguments: str, given: str | None = None) -> subprocess.CompletedProcess:
    return subprocess.run([tool, *arguments], input=None if given is None else given.encode("utf-8"),
                          capture_output=True, check=False)


def tag_of(name: str) -> str:
    """The tag that a made-up language's table records: a private-use tag, as BCP 47 defines them."""
    return f"x-{name}"


def pack(tool: str, work: Path, name: str, language: Language) -> Path:
    patterns = work / f"{name}.pat.txt"
    lines = [f"% Patterns of {name}, made up."]
    for i, pattern in enumerate(language.pattern_text):
        # Several to a line, and sometimes a comment after a % sign.
        lines.append(pattern + (" % not a pattern" if i % 7 == 3 else ""))
    patterns.write_text("\n".join(lines[:1]) + "\n" + " ".join(lines[1:3]) + "\n" + "\n".join(lines[3:]) + "\n",
                        encoding="utf-8")
    arguments = ["pack", str(patterns), "--language", tag_of(name), "--left", str(language.left), "--right",
                 str(language.right)]
    if language.exception_text:
        exceptions = work / f"{name}.hyp.txt"
        exceptions.write_text("\n".join(language.exception_text) + "\n", encoding="utf-8")
        arguments += ["--exceptions", str(exceptions)]
    if language.letter_lines is not None:
        letters = work / f"{name}.chr.txt"
        letters.write_text("\n".join(language.letter_lines) + "\n", encoding="utf-8")
        arguments += ["--letters", str(letters)]
    table = work / f"{name}.bnhy"
    result = run(tool, *arguments, "--out", str(table))
    expect(result.returncode == 0,
           f"{name}: bn-hyphen pack exited with {result.returncode} and printed {result.stderr!r}")
    said = result.stdout.decode("utf-8").splitlines()
    expect(said[0] == f"patterns {len(language.pattern_text)}, exceptions {len(language.exception_text)}",
           f"{name}: pack prints {said[0]!r}")
    known = len({form for form in language.forms.values()})
    expect(said[1] == f"letters {known}, as {len(language.forms)} characters", f"{name}: pack prints {said[1]!r}")
    expect(said[-1] == f"table {table.stat().st_size} bytes", f"{name}: pack prints {said[-1]!r}")
    return table


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    tool = sys.argv[1]
    work = Path(sys.argv[2])
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)

    languages = 0
    words_in_all = 0
    places_in_all = 0
    try:
        # A word whose breaks are known: the one in the title of the thesis
        # that described the method, with the patterns of TeX's that apply
        # to it.
        known = work / "known.pat.txt"
        known.write_text("hy3ph he2n hena4 hen5at\n1na n2at 1tio 2io o2n\n", encoding="utf-8")
        table = work / "known.bnhy"
        result = run(tool, "pack", str(known), "--out", str(table), "--language", "en")
        expect(result.returncode == 0, f"known: pack exited with {result.returncode} and printed {result.stderr!r}")
        result = run(tool, "words", str(table), given="hyphenation\nHyphenation\nhyphen\n")
        expect(result.stdout.decode("utf-8") == "hy-phen-ation\nHy-phen-ation\nhy-phen\n",
               f"known: bn-hyphen prints {result.stdout!r}")

        for seed in range(150):
            rng = random.Random(seed)
            name = f"language{seed}"
            language = Language(rng)
            table = pack(tool, work, name, language)

            words = language.words(rng, 120) + [""]
            expected = [language.broken(word) for word in words]
            listed = work / f"{name}.words.txt"
            listed.write_text("".join(word + "\n" for word in words), encoding="utf-8")
            # From a file, and for one language in ten, from standard input.
            if seed % 10 == 0:
                result = run(tool, "words", str(table), given="".join(word + "\r\n" for word in words))
            else:
                result = run(tool, "words", str(table), str(listed))
            expect(result.returncode == 0,
                   f"{name}: bn-hyphen words exited with {result.returncode} and printed {result.stderr!r}")
            said = result.stdout.decode("utf-8").split("\n")
            expect(said[-1] == "" and len(said) == len(words) + 1,
                   f"{name}: bn-hyphen words printed {len(said) - 1} lines for {len(words)} words")
            for word, want, got in zip(words, expected, said):
                expect(got == want, f"{name}: {word!r} should be {want!r}, and bn-hyphen prints {got!r}\n"
                                    f"  patterns {language.pattern_text}\n  exceptions {language.exception_text}\n"
                                    f"  letters {language.letter_lines}, left {language.left}, right {language.right}")

            places = sum(len(want) - len(word) for word, want in zip(words, expected))
            broken = sum(1 for word, want in zip(words, expected) if want != word)
            result = run(tool, "words", str(table), str(listed), "--count")
            first = result.stdout.decode("utf-8").splitlines()[0]
            expect(first == f"words {len(words)}, with a place to break {broken}, places {places}",
                   f"{name}: bn-hyphen words --count prints {first!r}")

            result = run(tool, "info", str(table))
            said = result.stdout.decode("utf-8").splitlines()
            expect(result.returncode == 0 and said[0] == f"table {table.stat().st_size} bytes, version 2",
                   f"{name}: bn-hyphen info prints {result.stdout!r}")
            expect(said[1] == f"language {tag_of(name)}", f"{name}: bn-hyphen info prints {said[1]!r}")
            expect(said[2] == f"letters before a break {language.left}, after one {language.right}",
                   f"{name}: bn-hyphen info prints {said[2]!r}")
            expect(said[3] == f"characters that are letters {len(language.forms)}",
                   f"{name}: bn-hyphen info prints {said[3]!r}")

            languages += 1
            words_in_all += len(words)
            places_in_all += places

        # What is not a set of patterns.
        for name, text, complaint in [
            ("two-numbers", "1a\na12b\n", "patterns, line 2: a pattern has two numbers at one place"),
            ("dot-inside", "a.b\n", "patterns, line 1: a pattern has a `.` that is not at either end"),
            ("no-letters", "1a 2\n", "patterns, line 1: a pattern has no letters"),
            ("not-utf8", None, "patterns, line 1: the text is not valid UTF-8"),
        ]:
            path = work / f"{name}.pat.txt"
            path.write_bytes(b"1a \xff\n" if text is None else text.encode("utf-8"))
            result = run(tool, "pack", str(path), "--out", str(work / f"{name}.bnhy"), "--language", "x-not")
            expect(result.returncode == 1 and result.stderr.decode("utf-8").strip() == f"bn-hyphen: {complaint}",
                   f"{name}: bn-hyphen pack exited with {result.returncode} and printed {result.stderr!r}")
            expect(not (work / f"{name}.bnhy").exists(), f"{name}: bn-hyphen pack wrote a table anyway")

        # What is not a table: the patterns themselves, and a table cut short.
        result = run(tool, "words", str(known), given="hyphenation\n")
        expect(result.returncode == 1 and result.stderr.decode("utf-8").strip().endswith(": bad table"),
               f"patterns as a table: words exited with {result.returncode} and printed {result.stderr!r}")
        short = work / "short.bnhy"
        short.write_bytes((work / "known.bnhy").read_bytes()[:-1])
        for command in ("words", "info"):
            result = run(tool, command, str(short), given="hyphenation\n")
            expect(result.returncode == 1 and result.stderr.decode("utf-8").strip().endswith(": bad table"),
                   f"a table cut short: {command} exited with {result.returncode} and printed {result.stderr!r}")
        # A table of the first version, which had no language: the header as
        # it was, and nothing between it and the letters.
        first = bytearray((work / "known.bnhy").read_bytes())
        language_bytes = first[15]
        first[4] = 1
        first[15] = 0
        del first[16:16 + language_bytes]
        older = work / "first-version.bnhy"
        older.write_bytes(bytes(first))
        result = run(tool, "words", str(older), given="hyphenation\n")
        expect(result.returncode == 1 and result.stderr.decode("utf-8").strip().endswith(": unsupported version"),
               f"a table of the first version: words exited with {result.returncode} and printed {result.stderr!r}")
        # A language's tag longer than a table holds.
        result = run(tool, "pack", str(known), "--out", str(work / "long.bnhy"), "--language", "x-" + "a" * 31)
        expect(result.returncode == 1 and result.stderr.decode("utf-8").strip() ==
               "bn-hyphen: the language's tag is 33 bytes long, and a table holds at most 32",
               f"a tag of 33 bytes: pack exited with {result.returncode} and printed {result.stderr!r}")
        expect(not (work / "long.bnhy").exists(), "pack wrote a table with too long a tag anyway")

        # And requests that it does not support.
        expect(run(tool).returncode == 1, "bn-hyphen with no command does not exit with 1")
        expect(run(tool, "pack", str(known), "--language", "en").returncode == 1,
               "pack with no output path does not exit with 1")
        expect(run(tool, "pack", str(known), "--out", str(work / "x.bnhy")).returncode == 1,
               "pack with no language does not exit with 1")
        expect(run(tool, "pack", str(known), "--out", str(work / "x.bnhy"), "--language", "en", "--left",
                   "0").returncode == 1, "pack with no letters before a break does not exit with 1")
        expect(run(tool, "words", str(work / "no-such-table.bnhy")).returncode == 1,
               "words with a missing table does not exit with 1")
    except Failure as failure:
        print(f"FAILED: {failure}", file=sys.stderr)
        return 1
    print(f"{languages} made-up languages, {words_in_all} words, {places_in_all} places to break: bn-hyphen agrees "
          f"with a lookup of every piece of every word in the patterns")
    return 0


if __name__ == "__main__":
    sys.exit(main())
