# zlib (https://zlib.net), for Windows, which does not provide it.
#
# The tests check the inflater against zlib and make their ZIP files with
# it, and bn-font uses it to report how much space a fonts image would take
# compressed. macOS has zlib, and Linux has it as a package (zlib1g-dev on
# Ubuntu): a build there uses that, and never adds this directory. Neither
# the firmware nor the desktop application uses zlib.
#
# None of zlib is in this repository. When the build is configured, it
# downloads the release named below (cmake/BnDownload.cmake), checks it
# against the hash, and compiles the library's files into a static library,
# without using zlib's own build.
#
# To move to another release: change the version and the hash together.
# The hash is the SHA-256 of the .tar.gz on zlib's releases page on GitHub.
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
  # This build does not use zlib's own build. Naming a directory that does
  # not exist keeps FetchContent from running it.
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
# Targets that use the library include its header as a system header, so
# that the compiler reports no warnings from it.
target_include_directories(bn_zlib SYSTEM PUBLIC "${zlib_SOURCE_DIR}")
# It is not our code to tidy: its warnings are its maintainers' business.
target_compile_options(bn_zlib PRIVATE -w)
set_target_properties(bn_zlib PROPERTIES C_CLANG_TIDY "")
# The name CMake's FindZLIB gives the system's zlib, which is what the
# tests and bn-font link.
add_library(ZLIB::ZLIB ALIAS bn_zlib)
