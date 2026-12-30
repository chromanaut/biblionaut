#!/usr/bin/env bash
# Runs INSIDE the firmware image, with a clean checkout mounted read-only
# at /checkout. Build in the container, leaving the host's checkout alone.
# Each case corresponds to the no-switch build for that board in ci.yml.
set -euo pipefail

case "${1:-}" in
  x4) board=(); build=app/firmware/build; tidy=() ;;
  eegoreada4) board=(--board "$1"); build="app/firmware/build-$1"; tidy=(--device-only) ;;
  metalio4plus) board=(--board "$1"); build="app/firmware/build-$1"; tidy=() ;;
  *) echo "usage: $0 x4|eegoreada4|metalio4plus" >&2; exit 2 ;;
esac

# An older image must not silently build against a different SDK or LLVM.
for pin in setup-idf.sh llvm-version; do
  cmp "/checkout/tools/$pin" "/opt/biblionaut/tools/$pin"
done
if [[ -e /checkout/.esp || -L /checkout/.esp || -e /checkout/app/firmware/sdkconfig || -e /checkout/$build ]]; then
  echo "Use a fresh checkout without a local SDK, sdkconfig or existing firmware build." >&2
  exit 1
fi
mkdir /work
cd /work
cp -R /checkout/. .
ln -sT /opt/biblionaut/.esp .esp

tools/idf "${board[@]}" build
tools/check-fatfs.py "$build"
tools/check-firmware-symbols.sh "$build"
tools/check-firmware-tidy.py "$build" "${tidy[@]}"
tools/idf "${board[@]}" size
tools/check-firmware-size.py --require-limits "$build"
tools/measure-size.py --build "$build" layout::ChapterPager layout/src/chapter_pager.cpp
