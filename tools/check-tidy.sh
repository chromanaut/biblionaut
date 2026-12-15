#!/usr/bin/env bash
# Runs clang-tidy over the host build: the build runs clang-tidy on every
# source file of the project as it compiles it, and any finding is an error
# (.clang-tidy lists the checks). It then reports the includes that a header
# does not use (tools/check-header-includes.py), which the build's run does
# not examine. CI runs this.
#
#   tools/check-tidy.sh                 # configure and build the `tidy` preset
#   tools/check-tidy.sh -DNAME=VALUE    # arguments go to the configure step
#
# It needs the clang-tidy of the LLVM version that tools/llvm-version names.
# The preset finds it where Homebrew installs it; elsewhere, give its path:
# -DBN_CLANG_TIDY_EXE=/path/to/clang-tidy.
#
# It uses every processor for minutes, so it waits for its turn among the
# heavy checks on the machine (tools/queued explains how).
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd -P)"

if [[ ":${BN_QUEUE_HELD:-}:" != *":heavy:"* ]]; then
  exec "$root/tools/queued" "$0" "$@"
fi

cd "$root"
cmake --preset tidy "$@"
cmake --build --preset tidy
tools/check-header-includes.py build/tidy
