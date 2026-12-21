#!/usr/bin/env bash
# Installs what this repository needs on Ubuntu 24.04, the release that CI
# runs on, either in WSL on Windows (docs/building.md, On Windows) or on a
# computer that runs Ubuntu itself. Everything comes from Ubuntu's packages
# except two things. LLVM comes from LLVM's own packages (apt.llvm.org), as
# in CI, because tools/llvm-version pins its major version. ESP-IDF comes
# afterwards from tools/setup-idf.sh, which installs it in .esp/.
#
#   tools/setup-ubuntu.sh       # asks once for the password sudo needs
#
# It installs, for
#   the host build    CMake, Ninja, GCC 14, Python 3, zip and zlib
#   the window        the packages that SDL builds its X11 and Wayland
#                     drivers from (docs/panel-and-buttons.md and CI list
#                     the same packages)
#   the checks        LLVM's clang, clang-format and clang-tidy, and the
#                     fuzzing engine, of the pinned version
#   the firmware      what ESP-IDF needs before tools/setup-idf.sh
# and sets CC and CXX in ~/.bashrc so that CMake finds GCC 14: Ubuntu's
# default compiler is GCC 13, and Ubuntu has no g++ or c++ command until a
# package installs one. It adds the user who runs it to the group dialout,
# which has access to a device's serial port. Running it again installs
# nothing twice.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd -P)"
llvm="$(tr -d '[:space:]' < "$root/tools/llvm-version")"

# shellcheck source=/dev/null
. /etc/os-release
if [ "${ID:-}" != ubuntu ] || [ "${VERSION_ID:-}" != 24.04 ]; then
  echo "warning: this system is ${PRETTY_NAME:-not Ubuntu}, and this script installs Ubuntu 24.04's packages." >&2
fi
codename="${VERSION_CODENAME:-noble}"

sudo apt-get update
sudo apt-get install -y \
  git cmake ninja-build g++-14 python3 zip zlib1g-dev \
  pkg-config libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev libxss-dev libxtst-dev \
  libxkbcommon-dev libwayland-dev wayland-protocols libegl-dev \
  wget patch flex bison gperf python3-pip python3-venv ccache libffi-dev libssl-dev dfu-util libusb-1.0-0

# LLVM's own packages of the pinned version, which Ubuntu's do not have.
list=/etc/apt/sources.list.d/llvm-toolchain.list
source="deb http://apt.llvm.org/$codename/ llvm-toolchain-$codename-$llvm main"
if [ ! -f "$list" ] || ! grep -qxF "$source" "$list"; then
  sudo wget -qO /etc/apt/trusted.gpg.d/apt.llvm.org.asc https://apt.llvm.org/llvm-snapshot.gpg.key
  echo "$source" | sudo tee "$list" >/dev/null
  sudo apt-get update
fi
sudo apt-get install -y "clang-$llvm" "clang-format-$llvm" "clang-tidy-$llvm" "libclang-rt-$llvm-dev"

line='export CC=gcc-14 CXX=g++-14'
if ! grep -qxF "$line" "$HOME/.bashrc" 2>/dev/null; then
  echo "$line" >> "$HOME/.bashrc"
fi

# Access to a device's serial port, to flash the device and read its output.
user="$(id -un)"
dialout=""
if ! id -nG "$user" | tr ' ' '\n' | grep -qxF dialout; then
  sudo usermod -aG dialout "$user"
  dialout="Added $user to the group dialout, which has access to a device's serial port. The change takes effect at the next login (in WSL, after wsl --shutdown)."
fi

cat <<EOF

Installed. Terminals opened from now on set CC and CXX (in this one, run: source ~/.bashrc).${dialout:+
$dialout}
The host build, and its tests:  cmake --preset host && cmake --build --preset host && ctest --preset host
The firmware, once:             tools/setup-idf.sh   (a few gigabytes, into .esp/)
EOF
