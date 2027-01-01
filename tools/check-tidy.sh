#!/usr/bin/env bash
# Runs clang-tidy over the host build. The build runs clang-tidy on every
# source file of the project as it compiles the file, and any finding is an
# error (.clang-tidy lists the checks). The script then reports the unused
# includes of headers (tools/check-header-includes.py), which the build does not
# examine.
#
#   tools/check-tidy.sh                 # configure and build the `tidy` preset
#   tools/check-tidy.sh -DNAME=VALUE    # arguments go to the configure step
#
# It needs the clang-tidy of the LLVM version that tools/llvm-version names.
# The preset looks where Homebrew installs it. If yours is elsewhere, give its
# path: -DBN_CLANG_TIDY_EXE=/path/to/clang-tidy.
#
# The script uses every processor for minutes, so it waits for a turn among the
# machine's heavy checks (docs/checks.md, The queue for heavy checks).
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd -P)"

if [[ ":${BN_QUEUE_HELD:-}:" != *":heavy:"* ]]; then
  exec "$root/tools/queued" "$0" "$@"
fi

cd "$root"
cmake --preset tidy "$@"
cmake --build --preset tidy
tools/check-header-includes.py build/tidy
