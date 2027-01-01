#!/usr/bin/env bash
# Count tracked source, tests, tools and build configuration in this checkout.
# Pass cloc options through, for example: tools/cloc.sh --by-file
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."

# Git leaves out local builds, downloads and other worktrees. Exclude tracked
# fixtures too. Filter plain text by language so CMakeLists.txt still counts.
git -c core.quotePath=false ls-files -- . ':!corpus' ':!tests/drawn-pages' ':!tests/fuzz/inputs' |
  cloc --list-file=- --skip-uniqueness --exclude-lang=Text,Markdown,SVG,diff "$@"
