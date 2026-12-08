# SDL (https://libsdl.org), for the desktop application's window
# (hw/desktop/panel_window.h). Only a build configured with
# BN_DESKTOP_WINDOW adds this directory, and none of SDL is in the firmware.
#
# None of SDL is in this repository. When the build is configured, it
# downloads the release named below (cmake/BnDownload.cmake), checks it
# against the hash, and builds it with SDL's own CMake files: the library
# alone, static, with only the parts that a window needs, which are video,
# drawing and the events that come with them.
#
# To move to another release: change the version and the hash together.
# The hash is the SHA-256 of the .tar.gz on SDL's releases page.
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
  # Targets that use it include its headers as system headers, so that the
  # compiler reports no warnings from them.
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

# This builds SDL as its maintainers build it, not as Biblionaut builds its
# own code: without the sanitizers, which would end the program at anything
# they found in SDL, and without clang-tidy, whose findings in SDL are its
# maintainers' business.
set_property(DIRECTORY PROPERTY COMPILE_OPTIONS "")
set_property(DIRECTORY PROPERTY LINK_OPTIONS "")
set(CMAKE_C_CLANG_TIDY "")
set(CMAKE_CXX_CLANG_TIDY "")
set(CMAKE_OBJC_CLANG_TIDY "")
FetchContent_MakeAvailable(sdl)
