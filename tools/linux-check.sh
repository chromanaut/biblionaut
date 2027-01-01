#!/usr/bin/env bash
# Makes CI's two Linux host builds on this computer, in Docker, with GCC 15:
# the debug build with the address and undefined-behavior sanitizers, and then
# the optimized build without sanitizers. The builds compile the tests too, and
# fail on code that clang and libc++ accept but GCC or libstdc++ rejects.
#
# With --tests, or with arguments for ctest, the script also runs the tests of
# each build, one per core, as CI's Linux jobs do on every pull request. The
# tests can find a fault that only GCC's sanitizers or the Linux C library
# catch, such as a null pointer that code passes to memset.
#
#   tools/linux-check.sh                 # make both builds
#   tools/linux-check.sh --tests         # and run every test in each
#   tools/linux-check.sh -R TestPattern  # arguments go to ctest
#
# The run fails if a pattern matches no test.
#
# The script mounts the source tree read-only, and keeps the two builds in
# Docker volumes, so only the first run builds everything. It names the volumes
# after the checkout's directory, such as biblionaut-linux-build and
# biblionaut-linux-build-release for a checkout in `biblionaut`, and prints
# their names. Remove a volume for a clean build, and remove both before you
# delete the checkout.
#
# A build is valid only for the checkout that it came from. Ninja rebuilds only
# the files that are older than their sources. If another checkout's build is
# newer than this checkout's sources, Ninja would rebuild nothing, and the
# script would test the other checkout's code. So each checkout has its own
# volumes. Each volume also records its checkout, and the script empties it
# before it uses the volume for another one.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd -P)"
image="biblionaut-linux-check"
# Docker accepts letters, digits, "_", ".", and "-" in the name of a volume, and
# the first character must be a letter or a digit.
checkout="$(basename "$root")"
checkout="${checkout//[^a-zA-Z0-9_.-]/-}"
[[ "$checkout" =~ ^[a-zA-Z0-9] ]] || checkout="checkout$checkout"
volume="$checkout-linux-build"

if ! docker info >/dev/null 2>&1; then
  echo "error: Docker is not running." >&2
  exit 1
fi

# Wait for a turn among the machine's heavy checks (docs/checks.md). The script
# starts again when it gets one, and then skips this step.
if [[ ":${BN_QUEUE_HELD:-}:" != *":heavy:"* ]]; then
  exec "$root/tools/queued" "$0" "$@"
fi

tests=0
if [[ "${1:-}" == "--tests" ]]; then
  tests=1
  shift
fi
if [[ $# -gt 0 ]]; then
  tests=1
fi

# The image has CI's Ubuntu release and compiler. Docker keeps it after the
# first build.
docker build --quiet --tag "$image" - >/dev/null <<'DOCKERFILE'
FROM ubuntu:26.04
RUN apt-get update \
 && apt-get install -y --no-install-recommends ca-certificates cmake git ninja-build g++-15 python3 zip zlib1g-dev \
 && rm -rf /var/lib/apt/lists/*
ENV CC=gcc-15 CXX=g++-15
DOCKERFILE

# The builds keep their downloads in the checkout's downloads folder
# (cmake/BnDownload.cmake), and share them with the host's builds. The container
# can write to no other part of the tree.
downloads="${BN_DOWNLOADS:-$root/.downloads}"
mkdir -p "$downloads"

echo "linux-check: the builds are in the Docker volumes $volume and $volume-release." >&2
exec docker run --rm \
  --volume "$root":/src:ro \
  --volume "$downloads":/src/.downloads \
  --volume "$volume":/build \
  --volume "$volume-release":/build-release \
  --env BN_CHECKOUT="$root" \
  --env BN_TESTS="$tests" \
  --workdir /src \
  "$image" \
  bash -c 'for build in /build /build-release; do
      if [ "$(cat "$build/.checkout" 2>/dev/null)" != "$BN_CHECKOUT" ]; then
        find "$build" -mindepth 1 -delete && printf "%s\n" "$BN_CHECKOUT" > "$build/.checkout" || exit 1
      fi
    done
    tests() {
      [ "$BN_TESTS" = 0 ] || ctest --test-dir "$1" --output-on-failure --no-tests=error --parallel "$(nproc)" "${@:2}"
    }
    cmake --preset host -B /build >/dev/null && cmake --build /build && tests /build "$@" \
    && cmake --preset host-release -B /build-release >/dev/null && cmake --build /build-release && tests /build-release "$@" \
    && if [ "$BN_TESTS" = 0 ]; then
      echo "linux-check: both builds succeeded; the script ran no tests in them (--tests runs them)." >&2
    fi' \
  linux-check "$@"
