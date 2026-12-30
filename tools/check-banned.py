#!/usr/bin/env python3
"""Fails if the portable parts use constructs that are not allowed in them.

The portable parts (core, epub, draw, layout) run on a device with about
200 KB of heap and no exceptions. They allocate from fixed-size arenas, not
the general heap, and they reach files only through the interfaces in core.
The compiler cannot enforce that, so this script does. It holds the
project's own code in third_party to the same rules: the tables of
Unicode's data and of the hyphenation patterns, which the parts use on the
device.

  - std::string, std::vector, std::function, std::shared_ptr, the node
    containers (std::map, std::set, std::list, std::deque and the rest),
    std::any, std::regex, std::make_unique, std::to_string and std::format:
    each allocates from the general heap, at sizes that are decided at run
    time.
  - std::stable_sort, std::stable_partition and std::inplace_merge, and
    their std::ranges forms: each allocates a buffer from the general heap.
  - new, delete, std::nothrow, calls of operator new and operator delete,
    malloc and free: the general heap itself. Placement new into memory the
    caller provides is fine, and the script does not flag it: that is a new
    with parentheses and then a type, `new (at) T`. `new (T)` and
    `new (std::align_val_t{64}) T` allocate, and so the script flags them.
    core/src/runtime defines the operators and may call the C library's
    allocator.
  - iostreams and std::print: heap, locales and static initializers; large
    in flash.
  - C stdio streams (fopen, printf, FILE* and friends): file access belongs
    to the storage interface, and the device C library's buffered stream
    output has a bug that corrupts the heap. Formatting into a caller's
    buffer (snprintf) is fine, and the script does not flag it.
  - .value() of std::optional or std::expected, std::visit, and std::get in
    a file that names std::variant: each throws when the object holds
    something else, which without exceptions is an abort, and may leave no
    symbol for tools/check-firmware-symbols.sh to find. Check first, then
    read with * or ->, or with std::get_if.
  - using namespace std: it lets code name any of the above without the
    std:: that this script looks for.

The script ignores comments and string literals, so code may still mention
these names. It does not check the reader application, the device checks,
the hardware layer, the tools or the tests.

Usage: tools/check-banned.py [ROOT]    (ROOT defaults to the repository)
"""

from __future__ import annotations

import re
import string
import sys
from dataclasses import dataclass
from pathlib import Path

# The portable parts, and the folders of third_party that hold the project's
# own code (tools/check-firmware-symbols.sh checks the same folders).
PARTS = ("core", "epub", "draw", "layout", "third_party/unicode", "third_party/hyph-en-us")
SUFFIXES = {".h", ".hpp", ".c", ".cc", ".cpp", ".inl"}
# The folder that defines operator new and operator delete for every build.
RUNTIME = "core/src/runtime/"

HEAP = "allocates from the general heap; use an arena or a fixed-capacity container"
ALLOCATOR = "is the general heap; use an arena, or memory that the caller provides"
ALGORITHM = "the algorithm allocates a buffer from the general heap; use one that needs none, such as std::sort"
STREAMS = "iostreams are not available to the portable parts"
STDIO = "C stdio streams are not available to the portable parts; use the storage interface"
NEW = f"new {ALLOCATOR}"
VALUE = ".value() aborts when there is no value; check for the value, then read it with * or ->"
VARIANT = "aborts when the variant holds something else; check with std::get_if or std::holds_alternative"
USING = "using namespace std hides the names this check looks for; write std:: before each"

CONTAINERS = (
    r"(?:unordered_)?(?:multi)?(?:map|set)|flat_(?:multi)?(?:map|set)|list|forward_list|deque|queue|priority_queue|"
    r"stack"
)


@dataclass(frozen=True)
class Rule:
    pattern: re.Pattern[str]
    message: str
    # Whether the folder that defines the allocation operators may use it.
    runtime: bool = False
    # If set, the rule applies only to a file whose code matches this.
    needs: re.Pattern[str] | None = None
    # If set, the rule ignores the parts of a line that match this.
    ignores: re.Pattern[str] | None = None


RULES: list[Rule] = [
    Rule(re.compile(r"#\s*include\s*<string>"), f"<string>: std::string {HEAP}"),
    Rule(re.compile(r"\bstd::(?:pmr::)?(?:basic_|w|u8|u16|u32)?string\b(?!_view)"), f"std::string {HEAP}"),
    Rule(re.compile(r"#\s*include\s*<vector>"), f"<vector>: std::vector {HEAP}"),
    Rule(re.compile(r"\bstd::(?:pmr::)?vector\b"), f"std::vector {HEAP}"),
    Rule(re.compile(r"\bstd::(?:move_only_|copyable_)?function\b"), f"std::function {HEAP}"),
    Rule(re.compile(r"\bstd::(?:shared_ptr|make_shared|allocate_shared|weak_ptr)\b"), f"std::shared_ptr {HEAP}"),
    Rule(re.compile(r"\bstd::make_unique(?:_for_overwrite)?\b"), f"std::make_unique {HEAP}"),
    Rule(
        re.compile(
            r"#\s*include\s*<(?:(?:unordered_|flat_)?(?:map|set)|list|forward_list|deque|queue|stack|any|regex)>"
        ),
        f"the header's types: each {HEAP}",
    ),
    Rule(re.compile(rf"\bstd::(?:pmr::)?(?:{CONTAINERS})\b"), f"the container {HEAP}"),
    Rule(re.compile(r"\bstd::(?:any|(?:basic_|w)?regex)\b"), f"the type {HEAP}"),
    Rule(
        re.compile(r"\bstd::(?:to_w?string|sto(?:i|l|ul|ll|ull|f|d|ld)|v?format)\b"),
        f"the function makes a std::string, which {HEAP}",
    ),
    Rule(
        re.compile(r"\bstd::(?:ranges::)?(?:stable_sort|stable_partition|inplace_merge)\b"),
        ALGORITHM,
    ),
    # A new that parentheses follow: see allocating_news() below.
    Rule(re.compile(r"(?<![\w<])(?<!operator )new\b(?!\s*[(\[])"), NEW, runtime=True),
    Rule(
        # A call, not a declaration, which names the type that the operator
        # returns. A class's own operator may allocate from an arena.
        re.compile(r"(?<!\w::)\boperator\s+(?:new|delete)\s*(?:\[\s*\]\s*)?\("),
        f"a call of operator new or operator delete {ALLOCATOR}",
        runtime=True,
        ignores=re.compile(r"\bvoid\s*\*?\s*operator\s+(?:new|delete)\b"),
    ),
    Rule(re.compile(r"\bstd::nothrow\b"), f"new (std::nothrow) {ALLOCATOR}", runtime=True),
    Rule(re.compile(r"(?<!operator )(?<!= )(?<!=)\bdelete\b"), f"delete {ALLOCATOR}", runtime=True),
    Rule(
        re.compile(
            r"(?<![\w.>])(?:malloc|calloc|realloc|free|aligned_alloc|posix_memalign|strdup|strndup|"
            r"_aligned_malloc|_aligned_free)\s*\("
        ),
        f"the C library's allocator {ALLOCATOR}",
        runtime=True,
    ),
    Rule(re.compile(r"#\s*include\s*<(?:iostream|fstream|sstream|istream|ostream|iomanip|print|syncstream)>"), STREAMS),
    Rule(re.compile(r"\bstd::(?:print|println|cout|cerr|clog|[io]?stringstream|[io]?fstream)\b"), STREAMS),
    Rule(re.compile(r"\bFILE\s*\*"), STDIO),
    Rule(
        re.compile(
            r"\b(?:fopen|freopen|fdopen|fclose|fread|fwrite|fgetc|fgets|fputc|fputs|getc|putc|getchar|putchar|"
            r"puts|printf|fprintf|vprintf|vfprintf|scanf|fscanf|fflush|fseek|ftell|rewind)\s*\("
        ),
        STDIO,
    ),
    Rule(re.compile(r"(?:\.|->)\s*value\s*\(\s*\)"), VALUE),
    Rule(re.compile(r"\bstd::visit\b"), f"std::visit {VARIANT}"),
    Rule(re.compile(r"\bstd::get\s*<"), f"std::get {VARIANT}", needs=re.compile(r"\bstd::variant\b")),
    Rule(re.compile(r"\busing\s+namespace\s+std\s*;"), USING),
]

NAME = frozenset(string.ascii_letters + string.digits + "_")
DIGITS = frozenset(string.digits)
# Where a raw string begins: its prefix, the quote, the delimiter and the parenthesis.
RAW = re.compile(r'(?:u8|u|U|L)?R"([^ ()\\\t\v\f\n]{0,16})\(')


def strip_comments_and_literals(text: str) -> str:
    """Blanks out comments and string/char literals, keeping line structure.

    An apostrophe inside a number separates its digits and begins no
    character literal, so the function takes each number whole. A raw
    string ends at its own delimiter, whatever quotes and lines it holds.
    """
    out: list[str] = []
    i = 0
    n = len(text)
    while i < n:
        ch = text[i]
        nxt = text[i + 1] if i + 1 < n else ""
        begins_name = i == 0 or text[i - 1] not in NAME
        raw = RAW.match(text, i) if begins_name and ch in "uULR" else None
        if ch == "/" and nxt == "/":
            end = text.find("\n", i)
            i = n if end < 0 else end
        elif ch == "/" and nxt == "*":
            end = text.find("*/", i + 2)
            end = n if end < 0 else end + 2
            out.append("\n" * text.count("\n", i, end))
            i = end
        elif raw:
            closing = ")" + raw.group(1) + '"'
            end = text.find(closing, raw.end())
            end = n if end < 0 else end + len(closing)
            out.append('""' + "\n" * text.count("\n", i, end))
            i = end
        elif ch in DIGITS and begins_name:
            # A number: digits, letters and points, an apostrophe between two
            # of them, and a sign after an exponent's letter.
            end = i + 1
            while end < n:
                at = text[end]
                if at in NAME or at == ".":
                    end += 1
                elif at == "'" and end + 1 < n and text[end + 1] in NAME:
                    end += 2
                elif at in "+-" and text[end - 1] in "eEpP":
                    end += 1
                else:
                    break
            out.append(text[i:end].replace("'", ""))
            i = end
        elif ch in "\"'":
            quote = ch
            out.append(quote)
            i += 1
            while i < n and text[i] != quote and text[i] != "\n":
                i += 2 if text[i] == "\\" else 1
            if i < n and text[i] == quote:
                out.append(quote)
                i += 1
        else:
            out.append(ch)
            i += 1
    return "".join(out)


# A new that parentheses follow, up to and including the first of them.
NEW_WITH_PARENTHESES = re.compile(r"(?<![\w<])(?<!operator )new\s*\(")
# What placement new has after its parentheses: the type of the object.
TYPE = re.compile(r"\s*(?:::\s*)?[A-Za-z_]")


def allocating_news(code: str) -> list[int]:
    """The lines where a new that parentheses follow allocates memory.

    `new (at) T` constructs a T in memory that exists. With nothing named
    after the parentheses, they hold the type, `new (T)`, and the memory is
    new. It is also new where they hold an alignment instead of an address,
    `new (std::align_val_t{64}) T`. The rules find `new (std::nothrow) T` by
    its std::nothrow. The parentheses may hold others, and may end on a
    later line, so this function reads the whole file's code, not a line.
    """
    lines = []
    for begun in NEW_WITH_PARENTHESES.finditer(code):
        depth = 1
        end = begun.end()
        while end < len(code) and depth > 0:
            depth += {"(": 1, ")": -1}.get(code[end], 0)
            end += 1
        held = code[begun.end() : end]
        if "align_val_t" in held or not TYPE.match(code, end):
            lines.append(code.count("\n", 0, begun.start()) + 1)
    return lines


def check_file(path: Path, root: Path) -> list[str]:
    findings: list[tuple[int, str]] = []
    name = path.relative_to(root).as_posix()
    code = strip_comments_and_literals(path.read_text(encoding="utf-8", errors="replace"))
    rules = [
        rule
        for rule in RULES
        if not (rule.runtime and name.startswith(RUNTIME)) and (rule.needs is None or rule.needs.search(code))
    ]
    for number, line in enumerate(code.splitlines(), start=1):
        for rule in rules:
            if rule.pattern.search(rule.ignores.sub("", line) if rule.ignores else line):
                findings.append((number, rule.message))
    if not name.startswith(RUNTIME):
        findings.extend((number, NEW) for number in allocating_news(code))
    return [f"{name}:{number}: {message}" for number, message in sorted(findings, key=lambda finding: finding[0])]


def main() -> int:
    root = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else Path(__file__).resolve().parent.parent
    findings: list[str] = []
    checked = 0
    for part in PARTS:
        sources = [path for path in sorted((root / part).rglob("*")) if path.is_file() and path.suffix in SUFFIXES]
        if not sources:
            # A wrong ROOT, or a part that has moved: nothing was checked, so the check cannot pass.
            print(f"error: no source files in {root / part}", file=sys.stderr)
            return 2
        for path in sources:
            checked += 1
            findings.extend(check_file(path, root))
    for finding in findings:
        print(finding)
    if findings:
        print(f"\n{len(findings)} banned construct(s) in the portable parts.", file=sys.stderr)
        return 1
    print(f"{checked} files checked, no banned constructs.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
