# zlib (https://zlib.net), for Windows, which does not include it.
#
# The tests compare the inflater with zlib and make their ZIP files with it,
# and bn-font uses it to report the compressed size of a fonts image's glyph
# bitmaps. Builds on macOS and Linux never add this directory, because they use
# the system's zlib (on Ubuntu, the package zlib1g-dev). Neither the firmware
# nor the desktop application uses zlib.
#
# zlib is not in this repository. At configure time, the build downloads the
# release named below and checks it against its SHA-256
# (cmake/BnDownload.cmake). It then compiles zlib's sources into a static
# library, without zlib's own build.
#
# To use another release, change the version and the hash together. The hash
# is the SHA-256 of the .tar.gz on zlib's releases page on GitHub.
include(BnDownload)
include(FetchContent)
set(bn_zlib_version 1.4)
set(bn_zlib_hash 02dd159783677a749c04adbdd02b55b8a2bcc7e054f51b76b549199a916ad584)
bn_download("https://github.com/madler/zlib/releases/download/v${bn_zlib_version}/zlib-${bn_zlib_version}.tar.gz"
            ${bn_zlib_hash} bn_zlib_archive)
FetchContent_Declare(
  zlib
  URL "${bn_zlib_archive}"
  URL_HASH SHA256=${bn_zlib_hash}
  # A directory that does not exist stops FetchContent from running zlib's
  # own build.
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
# SYSTEM suppresses warnings about zlib's header in the targets that include
# it.
target_include_directories(bn_zlib SYSTEM PUBLIC "${zlib_SOURCE_DIR}")
# Third-party code: this build reports no warnings and runs no clang-tidy.
target_compile_options(bn_zlib PRIVATE -w)
set_target_properties(bn_zlib PROPERTIES C_CLANG_TIDY "")
# The tests and bn-font link zlib by the name that CMake's FindZLIB gives the
# system's copy.
add_library(ZLIB::ZLIB ALIAS bn_zlib)
