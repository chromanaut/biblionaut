#!/usr/bin/env bash
# Makes CI's two Linux host builds on this machine, in Docker, with GCC 15:
# the debug build with the address and undefined-behavior sanitizers, then
# the optimized build without sanitizers. The builds compile the tests too,
# and they fail on code that GCC and libstdc++ reject but clang and libc++
# accept.
#
# With --tests, or with arguments for ctest, the script runs each build's
# tests after that build, one per core, as CI's Linux jobs run them on every
# pull request. The tests find what only GCC's sanitizers or the Linux C
# library catch, such as a null pointer passed to memset, and a finding
# fails the test.
#
#   tools/linux-check.sh                 # make both builds
#   tools/linux-check.sh --tests         # and run every test in each
#   tools/linux-check.sh -R TestPattern  # arguments go to ctest
#
# A pattern that matches no test fails the run, as it does with a test preset.
#
# The script mounts the source tree read-only. The builds live in two Docker
# volumes, so only the first run builds everything. The volumes are named
# after the checkout's directory: biblionaut-linux-build and
# biblionaut-linux-build-release for a checkout in `biblionaut`. Each run
# prints their names. Remove one for a clean build, and remove both when the
# checkout is no longer needed.
#
# Each checkout has its own volumes because a build is valid only for the
# tree it was built from. Ninja rebuilds what is older than its source. A
# file that one checkout last changed a week ago is older than what another
# checkout built yesterday, so given that build, Ninja would rebuild
# nothing, and the tests would be the other checkout's. So each volume also
# records which checkout it was built from, and the script empties it before
# it uses the volume for any other checkout.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd -P)"
image="biblionaut-linux-check"
# Docker accepts letters, digits, "_", "." and "-" in a volume's name, and
# requires a letter or a digit first.
checkout="$(basename "$root")"
checkout="${checkout//[^a-zA-Z0-9_.-]/-}"
[[ "$checkout" =~ ^[a-zA-Z0-9] ]] || checkout="checkout$checkout"
volume="$checkout-linux-build"

if ! docker info >/dev/null 2>&1; then
  echo "error: Docker is not running." >&2
  exit 1
fi

# One heavy check runs at a time on a machine: this script waits for its
# turn (tools/queued explains how), and continues from here when it gets it.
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

# The image is CI's Ubuntu release with the same compiler. Docker keeps it
# after the first build.
docker build --quiet --tag "$image" - >/dev/null <<'DOCKERFILE'
FROM ubuntu:26.04
RUN apt-get update \
 && apt-get install -y --no-install-recommends ca-certificates cmake git ninja-build g++-15 python3 zip zlib1g-dev \
 && rm -rf /var/lib/apt/lists/*
ENV CC=gcc-15 CXX=g++-15
DOCKERFILE

# The builds keep what they download in the checkout's downloads folder
# (cmake/BnDownload.cmake), the only part of the tree that the container
# writes to. The Mac's builds and these builds share its contents, and a
# checkout that has had no build yet gets them from these builds.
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
