#!/usr/bin/env python3
"""Tests tools/check-banned.py on folders of sources that this script writes.
CTest runs it.

tools/check-banned.py rejects constructs that the portable parts must not use.
BANNED lists lines of source, each with the message that the tool must report
for it. Some of its lines must pass although they resemble a banned construct,
such as placement new. The script also checks which folders the tool reads, and
that the tool fails if a part has no source files.

  check_banned.py TOOLS_FOLDER WORK_FOLDER
"""

from __future__ import annotations

import shutil
import subprocess
import sys
from pathlib import Path

PARTS = ("core", "epub", "draw", "layout", "third_party/unicode", "third_party/hyph-en-us")

# The lines of a source file, each with a part of the message that the tool must
# report for it, or None if the line must pass. A digit separator, a character
# literal with a quote, or a raw string must not hide the code after it.
BANNED: list[tuple[str, str | None]] = [
    ("#include <string>", "<string>"),
    ("#include <string_view>", None),
    ("#include <map>", "header"),
    ("#include <unordered_set>", "header"),
    ("#include <print>", "iostreams"),
    ("#include <new>", None),
    ("std::string name;", "std::string"),
    ("std::string_view view;", None),
    ("std::pmr::vector<int> some;", "std::vector"),
    ("constexpr int kMost = 32'768; std::vector<int> v;", "std::vector"),
    ('Make(1\'000, std::string("a"));', "std::string"),
    ("const long far = 0x7FFF'FFFF + 1'000'000; std::function<void()> f;", "std::function"),
    ("const double small = 1.5e-3; char c = '\\''; std::shared_ptr<int> p;", "std::shared_ptr"),
    ("const char quote = '\"'; std::map<int, int> m;", "container"),
    ('const char* raw = R"x(a " quote and )" more)x"; std::deque<int> d;', "container"),
    ('const char* lines = R"(std::vector<int> v;', None),
    ("new int; malloc(4);", None),
    (')"; std::list<int> l;', "container"),
    ("std::unordered_map<int, int> u;", "container"),
    ("auto one = std::make_unique<int>(1);", "std::make_unique"),
    ("auto text = std::to_string(12);", "std::string"),
    ("int number = std::stoi(word);", "std::string"),
    ('auto made = std::format("{}", 1);', "std::string"),
    ("std::any anything;", "the type"),
    ("int* fresh = new int(3);", "new"),
    ("auto* thing = new (std::nothrow) Thing;", "std::nothrow"),
    ("auto* placed = ::new (memory) Thing;", None),
    ("batch = ::new (std::align(alignof(Batch), sizeof(Batch), at, room)) Batch();", None),
    ("auto* elsewhere = ::new (memory) ::other::Thing;", None),
    ("auto* counts = ::new(static_cast<void*>(at)) std::int16_t[count];", None),
    ("::new (static_cast<void*>(spine + count))", None),
    ("    SpineItem{.record = 1};", None),
    ("int* number = new (int);", "new"),
    ("int* three = new (int)(3);", "new"),
    ("Make(new (int[4]), ::new (memory) Thing);", "new"),
    ("auto* wide = new (std::align_val_t{64}) int;", "new"),
    ("auto* wider = ::new (std::align_val_t{alignof(Thing)})", "new"),
    ("    Thing(1);", None),
    ("void* some = ::operator new(16);", "operator new"),
    ("return operator new[](16, std::align_val_t{64});", "operator new"),
    ("::operator delete(some);", "operator delete"),
    ("else operator delete[] (some);", "operator delete"),
    ("void* operator new(std::size_t size, Tag tag) { return ::operator new(size); }", "operator new"),
    ("void* own = Thing::operator new(16, arena); Thing::operator delete(own, arena);", None),
    ("std::stable_sort(first, last);", "the algorithm"),
    ("std::ranges::stable_sort(all);", "the algorithm"),
    ("const auto middle = std::stable_partition(first, last, IsSmall);", "the algorithm"),
    ("std::ranges::stable_partition(all, IsSmall); std::sort(first, last);", "the algorithm"),
    ("std::inplace_merge(first, middle, last);", "the algorithm"),
    ("std::ranges::inplace_merge(all, middle);", "the algorithm"),
    ("std::ranges::sort(all); std::partition(first, last, IsSmall); std::merge(a, b, c, d, e);", None),
    ("delete fresh;", "delete"),
    ("if (done) delete[] many;", "delete"),
    ("Thing(const Thing&) = delete;", None),
    ("void* bytes = std::malloc(16);", "allocator"),
    ("free(bytes);", "allocator"),
    ("heap.free(bytes); heap->free(bytes); arena.Free(bytes);", None),
    ('std::println("x");', "iostreams"),
    ("std::cout << 1;", "iostreams"),
    ('printf("%d", 1);', "stdio"),
    ('std::snprintf(out, size, "%d", 1);', None),
    ("FILE* file = nullptr;", "stdio"),
    ("return maybe.value();", ".value()"),
    ("return maybe -> value ( );", ".value()"),
    ("return maybe.value_or(0);", None),
    ("using namespace std;", "using namespace std"),
    ("using namespace std::literals;", None),
    ("bool any = std::any_of(a, b, c); std::set_union(a, b, c, d, e);", None),
    ("// std::string in a comment", None),
    ("/* std::vector<int> in a block", None),
    ("   comment, and new int; */ int after = 0;", None),
    ('const char* text = "std::string, new int, printf(\\"x\\")";', None),
]

# The tool rejects std::visit, and rejects std::get in a file that names
# std::variant, because both can abort. It accepts std::get_if.
VARIANT = """\
#include <variant>
std::variant<int, char> either;
int first = std::get<int>(either);
int second = std::visit(Reader{}, either);
const int* third = std::get_if<int>(&either);
"""

# The tool must accept every line here. Its std::get reads a pair, and the file
# names no variant.
ALLOWED = """\
#include <new>
#include <utility>
constexpr int kMost = 100'000'000;
int First(const std::pair<int, int>& pair) { return std::get<0>(pair); }
struct Fixed {
  Fixed(const Fixed&) = delete;
  Fixed& operator=(const Fixed&) = delete;
};
void* operator new(std::size_t size, Tag tag) noexcept;
void* operator new[](std::size_t size, Tag tag) noexcept;
void operator delete(void* piece, Tag tag) noexcept;
void Fixed::operator delete(void* piece, std::size_t size) {}
template <typename T>
T* Make(void* at) {
  return ::new (at) T;
}
"""

# Only the folder that defines the allocation operators may call the C library's
# allocator.
RUNTIME = """\
#include <cstdlib>
#include <new>
void* operator new(std::size_t size) { return std::malloc(size); }
void* operator new(std::size_t size, const std::nothrow_t&) noexcept { return std::malloc(size); }
void operator delete(void* piece) noexcept { std::free(piece); }
void operator delete(void* piece, std::size_t) noexcept { ::operator delete(piece); }
int* first = new (int);
"""


def run(tool: Path, root: Path) -> subprocess.CompletedProcess[str]:
    return subprocess.run([sys.executable, str(tool), str(root)], capture_output=True, text=True, check=False)


def write(root: Path, name: str, text: str) -> None:
    path = root / name
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")


def clean_tree(root: Path) -> None:
    """Writes a tree in which every part has a source file, and no file has a
    banned construct.
    """
    shutil.rmtree(root, ignore_errors=True)
    for part in PARTS:
        write(root, f"{part}/src/allowed.cpp", ALLOWED)
    write(root, "core/src/runtime/new_delete.cpp", RUNTIME)


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    tool = Path(sys.argv[1]) / "check-banned.py"
    work = Path(sys.argv[2])
    failures: list[str] = []

    clean = work / "clean"
    clean_tree(clean)
    checked = run(tool, clean)
    if checked.returncode != 0 or "7 files checked, no banned constructs." not in checked.stdout:
        failures.append(f"a tree with nothing banned failed: {checked.returncode} {checked.stdout}{checked.stderr}")

    banned = work / "banned"
    clean_tree(banned)
    write(banned, "epub/src/banned.cpp", "".join(line + "\n" for line, _ in BANNED))
    checked = run(tool, banned)
    if checked.returncode != 1:
        failures.append(f"a file of banned constructs ended with {checked.returncode}: {checked.stderr}")
    in_order = [int(finding.split(":")[1]) for finding in checked.stdout.splitlines() if finding.count(":") >= 2]
    if in_order != sorted(in_order):
        failures.append(f"a file's findings should be in the order of its lines, and are at lines {in_order}")
    found: dict[int, list[str]] = {}
    for finding in checked.stdout.splitlines():
        name, _, rest = finding.partition(":")
        number, _, message = rest.partition(":")
        if name != "epub/src/banned.cpp" or not number.isdigit():
            failures.append(f"an unexpected line of output: {finding}")
            continue
        found.setdefault(int(number), []).append(message)
    for number, (line, expected) in enumerate(BANNED, start=1):
        messages = found.get(number, [])
        if expected is None and messages:
            failures.append(f"line {number} ({line}) passes, and the tool reported: {messages}")
        elif expected is not None and not any(expected in message for message in messages):
            failures.append(f"line {number} ({line}) should be reported with '{expected}', and was: {messages}")

    variant = work / "variant"
    clean_tree(variant)
    write(variant, "draw/include/draw/either.h", VARIANT)
    checked = run(tool, variant)
    lines = sorted(finding.split(":")[1] for finding in checked.stdout.splitlines() if finding.count(":") >= 2)
    if checked.returncode != 1 or lines != ["3", "4"]:
        failures.append(f"std::get and std::visit on a variant: {checked.returncode} {checked.stdout}")

    # The tool must reject the runtime folder's code in any other folder, and
    # must reject other banned constructs in the runtime folder.
    elsewhere = work / "elsewhere"
    clean_tree(elsewhere)
    write(elsewhere, "core/src/other/new_delete.cpp", RUNTIME)
    checked = run(tool, elsewhere)
    if checked.returncode != 1 or checked.stdout.count("core/src/other/new_delete.cpp:") != 5:
        failures.append(f"the allocator outside the runtime folder: {checked.returncode} {checked.stdout}")
    runtime = work / "runtime"
    clean_tree(runtime)
    write(runtime, "core/src/runtime/new_delete.cpp", RUNTIME + "std::vector<int> kept;\n")
    checked = run(tool, runtime)
    if checked.returncode != 1 or "core/src/runtime/new_delete.cpp:8: std::vector" not in checked.stdout:
        failures.append(f"a vector in the runtime folder: {checked.returncode} {checked.stdout}")

    # The tool reads the project's own code in third_party, and ignores other
    # code there.
    third_party = work / "third-party"
    clean_tree(third_party)
    write(third_party, "third_party/unicode/case.cpp", "std::vector<int> kept;\n")
    write(third_party, "third_party/hyph-en-us/include/hyphenation/built_in.h", "\nstd::string name;\n")
    write(third_party, "third_party/expat/expat_config.h", "void* bytes = malloc(16);\n")
    checked = run(tool, third_party)
    found_there = sorted(finding.split(": ")[0] for finding in checked.stdout.splitlines())
    if checked.returncode != 1 or found_there != ["third_party/hyph-en-us/include/hyphenation/built_in.h:2",
                                                  "third_party/unicode/case.cpp:1"]:
        failures.append(f"banned constructs in third_party: {checked.returncode} {checked.stdout}")

    # The tool must fail if a part has no sources, because it checked less than
    # it reports.
    for part in PARTS:
        missing = work / "missing"
        clean_tree(missing)
        shutil.rmtree(missing / part)
        checked = run(tool, missing)
        if checked.returncode == 0 or part not in checked.stderr.replace("\\", "/"):
            failures.append(f"a tree with no {part}: {checked.returncode} {checked.stdout}{checked.stderr}")
    checked = run(tool, work / "no-such-folder")
    if checked.returncode == 0:
        failures.append(f"a folder that does not exist passed: {checked.stdout}")

    for failure in failures:
        print(f"FAIL: {failure}")
    if failures:
        return 1
    print("check-banned: every case passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
