#!/usr/bin/env bash
# Checks that every C and C++ source file is formatted the way clang-format would
# format it (.clang-format at the repository root).
#
#   tools/check-format.sh         report files that differ, exit 1 if any
#   tools/check-format.sh --fix   rewrite them in place
#
# clang-format's output changes between major versions, so tools/llvm-version
# pins the major version. Set CLANG_FORMAT to use a specific binary.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd -P)"
major="$(tr -d '[:space:]' < "$root/tools/llvm-version")"

major_of() {
  "$1" --version 2>/dev/null | sed -n 's/.*version \([0-9][0-9]*\)\..*/\1/p' | head -n 1
}

clang_format=""
found=""
for candidate in "${CLANG_FORMAT:-}" "clang-format-$major" "/opt/homebrew/opt/llvm@$major/bin/clang-format" \
  "/opt/homebrew/opt/llvm/bin/clang-format" "/usr/local/opt/llvm@$major/bin/clang-format" clang-format; do
  [ -n "$candidate" ] || continue
  command -v "$candidate" >/dev/null 2>&1 || continue
  version="$(major_of "$candidate")"
  if [ "$version" = "$major" ]; then
    clang_format="$candidate"
    break
  fi
  found="$found $candidate($version)"
done

if [ -z "$clang_format" ]; then
  echo "error: clang-format $major is required (tools/llvm-version).${found:+ Found:$found.}" >&2
  exit 1
fi

cd "$root"
# The list goes through a file, so that the script sees git fail: a command
# inside <( ) can fail without the script noticing.
listing="$(mktemp)"
trap 'rm -f "$listing"' EXIT
if ! git ls-files -z --cached --others --exclude-standard -- '*.h' '*.c' '*.cpp' > "$listing"; then
  echo "error: git could not list the repository's files, so nothing was checked." >&2
  exit 1
fi
files=()
while IFS= read -r -d '' file; do
  [ -f "$file" ] && files+=("$file")
done < "$listing"

if [ "${#files[@]}" -eq 0 ]; then
  echo "error: git lists no C++ sources in $root, so nothing was checked." >&2
  exit 1
fi

if [ "${1:-}" = "--fix" ]; then
  "$clang_format" -i "${files[@]}"
  echo "Formatted ${#files[@]} files."
else
  "$clang_format" --dry-run --Werror "${files[@]}"
  echo "${#files[@]} files are formatted correctly."
fi
