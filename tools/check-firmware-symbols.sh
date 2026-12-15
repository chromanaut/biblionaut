#!/usr/bin/env bash
# Checks that the portable parts (core, epub, draw, layout), as built for the
# firmware, do not call into the C++ library's exception machinery.
#
# The firmware is built without exceptions, so a library function that
# "throws" (`.at()`, `string_view::substr()`, calling a `std::function`,
# growing a `std::vector` or `std::string`) ends in an abort: the device
# crashes and restarts. The portable parts parse files that the user
# supplied, so they must report every failure to their caller instead. After
# a firmware build, this script looks in their static libraries for the
# undefined symbols that such a call leaves.
#
# This script does not check the rest of the firmware (reader, checks, hw,
# the entry point). A throw there is still a crash, but that code may use the
# constructs above.
#
#   tools/idf build && tools/check-firmware-symbols.sh
#   tools/idf --board t5 build && tools/check-firmware-symbols.sh app/firmware/build-t5
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd -P)"
build="${1:-$root/app/firmware/build}"

# The nm for the build's processor, which the build's CMake cache names.
nm="$(sed -n 's/^CMAKE_NM:FILEPATH=//p' "$build/CMakeCache.txt" 2>/dev/null | head -n 1)"
if [ -z "$nm" ] || [ ! -x "$nm" ]; then
  echo "error: $build/CMakeCache.txt names no nm program that exists. Run tools/setup-idf.sh, then tools/idf build." >&2
  exit 1
fi

# A part with no sources yet has no library; that is fine.
libraries=()
for part in core epub draw layout; do
  while IFS= read -r library; do
    libraries+=("$library")
  done < <(find "$build/bn/$part" -name '*.a' 2>/dev/null | sort)
done

if [ "${#libraries[@]}" -eq 0 ]; then
  echo "error: no portable-part libraries under $build/bn. Run tools/idf build first." >&2
  exit 1
fi

# std::__throw_*, the throw and catch entry points, and the unwinder.
pattern='std::__throw_|__cxa_throw|__cxa_rethrow|__cxa_allocate_exception|__cxa_begin_catch|__cxa_bad_|_Unwind_'

# The symbols go through a file, so that the script sees nm fail: in a
# pipeline that ends in `|| true`, a failed nm reads as "nothing found".
symbols="$(mktemp)"
trap 'rm -f "$symbols"' EXIT
if ! "$nm" -C -A --undefined-only "${libraries[@]}" > "$symbols"; then
  echo "error: $nm could not read the libraries under $build/bn, so nothing was checked." >&2
  exit 1
fi
found="$(grep -E "$pattern" "$symbols" || true)"
if [ -n "$found" ]; then
  echo "error: a portable part calls something that can throw:" >&2
  echo "$found" | sed "s|$build/||" >&2
  echo >&2
  echo "Each line is library:object: symbol. Find the call in that source file that can" >&2
  echo "throw (for example .at() or substr()) and use a form that cannot." >&2
  exit 1
fi

echo "The portable parts make no calls into exception support (libraries checked: ${#libraries[@]})."
