#!/usr/bin/env bash
# Installs what this repository needs on Ubuntu 26.04, the release of CI's Linux
# builds, either in WSL on Windows (docs/building.md, On Windows) or on a
# computer that runs Ubuntu. Everything comes from Ubuntu's packages except LLVM
# and ESP-IDF. LLVM comes from its own packages (apt.llvm.org), as in CI, because
# tools/llvm-version pins its major version. Run tools/setup-idf.sh afterward to
# install ESP-IDF in .esp/.
#
#   tools/setup-ubuntu.sh       # asks once for the password that sudo needs
#
# It installs, for
#   the host build    CMake, Ninja, GCC 15, Python 3, zip, and zlib
#   the window        the packages that SDL builds its X11 and Wayland
#                     drivers from (docs/panel-and-buttons.md and CI list
#                     the same packages)
#   the checks        LLVM's clang, clang-format, clang-tidy, and fuzzing
#                     engine, of the pinned version
#   the firmware      the packages that tools/setup-idf.sh needs, and LLVM's
#                     assembler, for the program of the Eegoread A4's touch
#                     controller (docs/eegoreada4.md)
#
# It sets CC and CXX in ~/.bashrc so that CMake finds GCC 15, because the
# package g++-15 installs no g++ or c++ command. It adds you to the group
# dialout, which has access to a device's serial port. You can run it again
# safely.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd -P)"
llvm="$(tr -d '[:space:]' < "$root/tools/llvm-version")"

# shellcheck source=/dev/null
. /etc/os-release
if [ "${ID:-}" != ubuntu ] || [ "${VERSION_ID:-}" != 26.04 ]; then
  echo "warning: this system is ${PRETTY_NAME:-not Ubuntu}, and this script installs Ubuntu 26.04's packages." >&2
fi
codename="${VERSION_CODENAME:-resolute}"

sudo apt-get update
sudo apt-get install -y \
  git cmake ninja-build g++-15 python3 zip zlib1g-dev \
  pkg-config libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev libxss-dev libxtst-dev \
  libxkbcommon-dev libwayland-dev wayland-protocols libegl-dev \
  wget patch flex bison gperf python3-pip python3-venv ccache libffi-dev libssl-dev dfu-util libusb-1.0-0

# LLVM's own packages, because Ubuntu does not have the pinned version.
list=/etc/apt/sources.list.d/llvm-toolchain.list
source="deb http://apt.llvm.org/$codename/ llvm-toolchain-$codename-$llvm main"
if [ ! -f "$list" ] || ! grep -qxF "$source" "$list"; then
  sudo wget -qO /etc/apt/trusted.gpg.d/apt.llvm.org.asc https://apt.llvm.org/llvm-snapshot.gpg.key
  echo "$source" | sudo tee "$list" >/dev/null
  sudo apt-get update
fi
sudo apt-get install -y "clang-$llvm" "clang-format-$llvm" "clang-tidy-$llvm" "libclang-rt-$llvm-dev" "llvm-$llvm"

line='export CC=gcc-15 CXX=g++-15'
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
