#!/usr/bin/env bash
# Installs the pinned ESP-IDF version, with the compiler and the Python
# environment that it needs, in .esp/ in this repository. The script writes
# nothing outside the repository. To remove everything, delete .esp/.
#
# The pin is a release and the commit of the release's tag. Anyone who controls
# ESP-IDF's repository can move a tag to another commit. So the script checks
# the commit of its clone before it fetches the submodules or runs anything from
# the clone, and it installs nothing from another commit.
#
# To change the ESP-IDF version, change IDF_VERSION and IDF_COMMIT together,
# delete .esp/esp-idf, and run this script again. This command prints the commit
# of a release's tag:
#   git ls-remote https://github.com/espressif/esp-idf.git 'refs/tags/v6.1.1^{}'
set -euo pipefail

IDF_VERSION="v6.1.1"
IDF_COMMIT="051e4c4eb20346e043cdd47bc388fde75ff8af63"

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd -P)"
idf_dir="$root/.esp/esp-idf"
export IDF_TOOLS_PATH="$root/.esp/tools"

if [ -d "$idf_dir/.git" ]; then
  found="$(git -C "$idf_dir" rev-parse HEAD 2>/dev/null || echo unknown)"
  if [ "$found" != "$IDF_COMMIT" ]; then
    echo "error: $idf_dir is at commit $found, but this repository requires ESP-IDF $IDF_VERSION, commit $IDF_COMMIT." >&2
    echo "Delete .esp/esp-idf and run this script again." >&2
    exit 1
  fi
  echo "ESP-IDF $IDF_VERSION is already cloned."
else
  # Clone into another folder, and move the clone into place only when it is
  # complete and has the pinned commit, so that tools/idf never finds a wrong or
  # partial clone.
  arriving="$idf_dir.arriving"
  mkdir -p "$root/.esp"
  rm -rf "$arriving"
  git clone -b "$IDF_VERSION" --depth 1 https://github.com/espressif/esp-idf.git "$arriving"
  found="$(git -C "$arriving" rev-parse HEAD)"
  if [ "$found" != "$IDF_COMMIT" ]; then
    rm -rf "$arriving"
    echo "error: ESP-IDF's tag $IDF_VERSION names commit $found, not $IDF_COMMIT, the commit this repository pins." >&2
    echo "The tag has moved since the pin was made. Nothing was installed." >&2
    echo "Change IDF_COMMIT in tools/setup-idf.sh only after reviewing what changed between the two commits." >&2
    exit 1
  fi
  git -C "$arriving" submodule update --init --recursive --depth 1
  mv "$arriving" "$idf_dir"
fi

"$idf_dir/install.sh" esp32c3,esp32s3,esp32s31

echo
echo "Done. Build the firmware with: tools/idf build"
