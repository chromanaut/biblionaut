# SDL (https://libsdl.org), for the desktop application's window
# (hw/include/hw/desktop.h). Only a build with BN_DESKTOP_WINDOW adds this
# directory. The firmware contains no part of SDL.
#
# SDL is not in this repository. At configure time, the build downloads the
# release named below and checks it against its SHA-256
# (cmake/BnDownload.cmake). SDL's own CMake files then build a static library
# with only the parts that a window needs: video, drawing, and events.
#
# To use another release, change the version and the hash together. The hash
# is the SHA-256 of the .tar.gz on SDL's releases page.
include(BnDownload)
include(FetchContent)
set(bn_sdl_version 3.4.22)
set(bn_sdl_hash 60311d7eb782ba4db8dcf29c01c25e04071973a464a31dd96016dcdbe3ec9427)
bn_download("https://github.com/libsdl-org/SDL/releases/download/release-${bn_sdl_version}/SDL3-${bn_sdl_version}.tar.gz"
            ${bn_sdl_hash} bn_sdl_archive)
FetchContent_Declare(
  sdl
  URL "${bn_sdl_archive}"
  URL_HASH SHA256=${bn_sdl_hash}
  # Suppresses warnings about its headers in the targets that include them.
  SYSTEM)

set(SDL_SHARED OFF)
set(SDL_STATIC ON)
set(SDL_TEST_LIBRARY OFF)
set(SDL_TESTS OFF)
set(SDL_EXAMPLES OFF)
set(SDL_INSTALL OFF)
set(SDL_VULKAN OFF)
foreach(subsystem AUDIO GPU CAMERA JOYSTICK HAPTIC HIDAPI POWER SENSOR DIALOG TRAY)
  set(SDL_${subsystem}_DEFAULT OFF)
endforeach()

# Builds SDL without Biblionaut's own options: without the sanitizers, which
# would stop the program at a finding in SDL, and without clang-tidy.
set_property(DIRECTORY PROPERTY COMPILE_OPTIONS "")
set_property(DIRECTORY PROPERTY LINK_OPTIONS "")
set(CMAKE_C_CLANG_TIDY "")
set(CMAKE_CXX_CLANG_TIDY "")
set(CMAKE_OBJC_CLANG_TIDY "")
FetchContent_MakeAvailable(sdl)
