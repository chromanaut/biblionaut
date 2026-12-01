# zlib (https://zlib.net), on Windows, which has none of its own.
#
# The tests check the inflater against zlib and make their ZIP files with
# it, and bn-font says with it what a fonts image would take compressed.
# macOS has zlib, and Linux has it as a package (zlib1g-dev on Ubuntu):
# a build there uses that, and never comes here. Nothing of the firmware,
# nor of the desktop application, uses zlib.
#
# None of zlib is in this repository. The release named below is
# downloaded when the build is configured (cmake/BnDownload.cmake) and
# checked against the hash, and the library's files are compiled into a
# static library; zlib's own build is not used.
#
# To move to another release: change the version and the hash together.
# The hash is the SHA-256 of the .tar.gz on zlib's releases page on GitHub.
include(BnDownload)
include(FetchContent)
set(bn_zlib_version 1.3.2)
set(bn_zlib_hash bb329a0a2cd0274d05519d61c667c062e06990d72e125ee2dfa8de64f0119d16)
bn_download("https://github.com/madler/zlib/releases/download/v${bn_zlib_version}/zlib-${bn_zlib_version}.tar.gz"
            ${bn_zlib_hash} bn_zlib_archive)
FetchContent_Declare(
  zlib
  URL "${bn_zlib_archive}"
  URL_HASH SHA256=${bn_zlib_hash}
  # zlib's own build is not used. Naming a directory that is not there
  # keeps FetchContent from running it.
  SOURCE_SUBDIR not-built-by-its-own-cmake)
FetchContent_MakeAvailable(zlib)

add_library(bn_zlib STATIC
  "${zlib_SOURCE_DIR}/adler32.c"
  "${zlib_SOURCE_DIR}/compress.c"
  "${zlib_SOURCE_DIR}/crc32.c"
  "${zlib_SOURCE_DIR}/deflate.c"
  "${zlib_SOURCE_DIR}/infback.c"
  "${zlib_SOURCE_DIR}/inffast.c"
  "${zlib_SOURCE_DIR}/inflate.c"
  "${zlib_SOURCE_DIR}/inftrees.c"
  "${zlib_SOURCE_DIR}/trees.c"
  "${zlib_SOURCE_DIR}/uncompr.c"
  "${zlib_SOURCE_DIR}/zutil.c")
# Those who use the library see its header as a system's, so that their
# own warnings stop at the door.
target_include_directories(bn_zlib SYSTEM PUBLIC "${zlib_SOURCE_DIR}")
# It is not our code to tidy: its warnings are its maintainers' business.
target_compile_options(bn_zlib PRIVATE -w)
set_target_properties(bn_zlib PROPERTIES C_CLANG_TIDY "")
# The name CMake's FindZLIB gives the system's zlib, which is what the
# tests and bn-font link.
add_library(ZLIB::ZLIB ALIAS bn_zlib)
