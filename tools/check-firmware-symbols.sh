#!/usr/bin/env bash
# Checks that the firmware's build of the portable parts (core, epub, draw,
# and layout), and of the project's own code in third_party that they use, does
# not call the C++ library's exception support.
#
# The firmware is built without exceptions. So where a library function would
# throw (`.at()`, `string_view::substr()`, a call of a `std::function`, growth
# of a `std::vector` or a `std::string`), it aborts, and the device restarts.
# The portable parts read files that the user supplies, so they must report
# every failure to their caller instead. This script looks in their static
# libraries for the undefined symbols that such a function leaves.
#
# For the book viewer's firmware, the script also checks that the final ELF
# contains the three font libraries, and none of the host's font tools. A
# library that the build makes may still be absent from the program.
#
# The check for exceptions does not cover the other parts, hw, or the entry
# point. A throw there is a crash too, but that code may use the functions
# above.
#
# The script fails if a part has no library in the build, because it would
# otherwise check less code than its last line names.
#
#   tools/idf build && tools/check-firmware-symbols.sh
#   tools/idf --board t5 build && tools/check-firmware-symbols.sh app/firmware/build-t5
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd -P)"
build="${1:-$root/app/firmware/build}"

# The nm for the build's processor, from the build's CMake cache.
nm="$(sed -n 's/^CMAKE_NM:FILEPATH=//p' "$build/CMakeCache.txt" 2>/dev/null | head -n 1)"
if [ -z "$nm" ] || [ ! -x "$nm" ]; then
  echo "error: $build/CMakeCache.txt names no nm program that exists. Run tools/setup-idf.sh, then tools/idf build." >&2
  exit 1
fi

# The portable parts, and the folders of third_party that hold the project's
# own code (tools/check-banned.py checks the same folders).
parts=(core epub draw layout third_party/unicode third_party/hyph-en-us)
libraries=()
missing=()
for part in "${parts[@]}"; do
  before="${#libraries[@]}"
  while IFS= read -r library; do
    libraries+=("$library")
  done < <(find "$build/bn/$part" -name '*.a' 2>/dev/null | sort)
  if [ "${#libraries[@]}" -eq "$before" ]; then
    missing+=("$part")
  fi
done

if [ "${#missing[@]}" -gt 0 ]; then
  echo "error: no library under $build/bn for: ${missing[*]}. Nothing was checked." >&2
  echo "Run tools/idf build first. If the build puts a part's library elsewhere, change this script to look there." >&2
  exit 1
fi

# The library's std::__throw_* functions, the entry points of throw and catch,
# and the unwinder.
pattern='std::__throw_|__cxa_throw|__cxa_rethrow|__cxa_allocate_exception|__cxa_begin_catch|__cxa_bad_|_Unwind_'

# The script writes the symbols to a file, so that it stops if nm fails. In a
# pipeline that ends in `|| true`, a failed nm would look like no findings.
symbols="$(mktemp)"
trap 'rm -f "$symbols"' EXIT
if ! "$nm" -C -A --undefined-only "${libraries[@]}" > "$symbols"; then
  echo "error: $nm could not read the libraries under $build/bn, so nothing was checked." >&2
  exit 1
fi
found="$(grep -E "$pattern" "$symbols" || true)"
if [ -n "$found" ]; then
  echo "error: a portable part, or third-party code that one uses, calls something that can throw:" >&2
  echo "$found" | sed "s|$build/||" >&2
  echo >&2
  echo "Each line is library:object: symbol. Find the call in that source file that can" >&2
  echo "throw (for example .at() or substr()) and use a form that cannot." >&2
  exit 1
fi

echo "The portable parts make no calls into exception support (libraries checked: ${#libraries[@]}, for ${parts[*]})."

# The builds with a font trial use only the built-in fonts (docs/fonts.md).
if grep -Eq '^BN_BOOK_VIEWER:BOOL=(ON|TRUE|YES|1)$' "$build/CMakeCache.txt" &&
   ! grep -Eq '^BN_(GLYPH_TRIAL|LIVE_FONTS):BOOL=(ON|TRUE|YES|1)$' "$build/CMakeCache.txt"; then
  "$nm" -C --defined-only "$build/biblionaut.elf" > "$symbols"
  if grep -Fq 'bn::font_tool::' "$symbols"; then
    echo "error: the book viewer in $build links host font tools" >&2
    exit 1
  fi
  for entry in FT_New_Memory_Face hb_shape_full SBAlgorithmCreate; do
    if ! grep -Eq "[[:space:]]$entry$" "$symbols"; then
      echo "error: the book viewer in $build does not link $entry" >&2
      exit 1
    fi
  done
  echo "The book viewer links FreeType, HarfBuzz, and SheenBidi."
fi
